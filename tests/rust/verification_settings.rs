use super::{jobs::NativeJobs, run_verification};
use serde_json::{json, Value};
use std::future::Future;
use std::sync::{mpsc, Arc};
use std::task::{Context, Waker};
use std::time::Duration;
use windows_sys::Win32::Foundation::{ERROR_ACCESS_DENIED, ERROR_BUSY};

// Exercise the production scheduler and replace only the final C++ call.
#[test]
fn verification_writes_hold_close_after_the_renderer_and_caller_leave() {
    let runtime = tokio::runtime::Builder::new_current_thread()
        .max_blocking_threads(1)
        .build()
        .unwrap();
    runtime.block_on(async {
        let jobs = Arc::new(NativeJobs::new(Some(vec![42])));
        assert!(jobs.listener_ready());
        let (started, running) = tokio::sync::oneshot::channel();
        let (release, wait) = mpsc::channel();
        let active = Arc::clone(&jobs);
        let caller = tokio::spawn(async move {
            run_verification(&active, json!({"action":"save"}), move |request, paths| {
                assert_eq!(request["action"], "save");
                assert_eq!(paths, Some([42u8].as_slice()));
                started.send(()).unwrap();
                wait.recv_timeout(Duration::from_secs(10)).unwrap();
                Ok(Value::Null)
            })
            .await
        });
        running.await.unwrap();
        jobs.renderer_exited();
        caller.abort();
        assert!(caller.await.unwrap_err().is_cancelled());
        assert!(!jobs.allow_native_close());
        assert!(!jobs.try_close());

        // A cancelled waiter must drop its work before reaching the blocking pool.
        for action in ["read", "clear"] {
            let (unexpected, observer) = mpsc::channel();
            let mut queued = Box::pin(run_verification(
                &jobs,
                json!({"action":action}),
                move |_, _| {
                    unexpected.send(()).unwrap();
                    Ok(Value::Null)
                },
            ));
            assert!(queued
                .as_mut()
                .poll(&mut Context::from_waker(Waker::noop()))
                .is_pending());
            drop(queued);
            assert_eq!(observer.try_recv(), Err(mpsc::TryRecvError::Disconnected));
        }
        release.send(()).unwrap();
        run_verification(&jobs, json!({"action":"clear"}), |_, _| Ok(Value::Null))
            .await
            .unwrap();
        assert!(jobs.allow_native_close());
        for action in ["read", "save", "clear", "unknown"] {
            let error = run_verification(&jobs, json!({"action":action}), |_, _| {
                panic!("local work started after close")
            })
            .await
            .unwrap_err();
            assert_eq!(error.native_error, ERROR_BUSY);
        }
    });
}

#[test]
fn one_pending_probe_allows_local_changes_and_close() {
    let runtime = tokio::runtime::Builder::new_current_thread()
        .build()
        .unwrap();
    runtime.block_on(async {
        let jobs = Arc::new(NativeJobs::new(None));
        let (started, running) = tokio::sync::oneshot::channel();
        let (release, wait) = mpsc::channel();
        let active = Arc::clone(&jobs);
        let probe = tokio::spawn(async move {
            run_verification(&active, json!({"action":"test"}), move |_, _| {
                started.send(()).unwrap();
                wait.recv_timeout(Duration::from_secs(10)).unwrap();
                Ok(Value::Null)
            })
            .await
        });
        running.await.unwrap();
        let busy = run_verification(&jobs, json!({"action":"test"}), |_, _| Ok(Value::Null))
            .await
            .unwrap_err();
        assert_eq!(busy.native_error, ERROR_ACCESS_DENIED);
        for action in ["read", "save", "clear"] {
            let result = run_verification(&jobs, json!({"action":action}), |request, _| {
                Ok(request["action"].clone())
            })
            .await
            .unwrap();
            assert_eq!(result, action);
        }
        assert!(jobs.try_close());
        release.send(()).unwrap();
        probe.await.unwrap().unwrap();
    });
}

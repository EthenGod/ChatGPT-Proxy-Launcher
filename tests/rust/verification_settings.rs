use super::run_verification;
use crate::{jobs::NativeJobs, CloseRequest};
use serde_json::{json, Value};
use std::future::Future;
use std::sync::{mpsc, Arc};
use std::task::{Context, Waker};
use std::time::Duration;
use windows_sys::Win32::Foundation::{ERROR_ACCESS_DENIED, ERROR_BUSY};

#[test]
fn native_and_web_hosts_pass_the_same_limited_link_fields() {
    use super::{LinkRequest, SourceCandidate, SourceProof};
    let candidate = "b".repeat(64);
    let proof = "c".repeat(64);
    let row = json!({"id":"org.example.tool","candidate":candidate});
    let selected: SourceCandidate = serde_json::from_value(row.clone()).unwrap();
    assert_eq!(serde_json::to_value(selected).unwrap(), row);
    let mut invalid = row;
    invalid["verified"] = true.into();
    assert!(serde_json::from_value::<SourceCandidate>(invalid).is_err());
    let mut request = LinkRequest {
        id: "org.example.tool".into(),
        field: "projectUrl".into(),
        url: "https://example.org/".into(),
        require_verified: true,
        proof: None,
    };
    let mut wire = json!({"id":"org.example.tool", "field":"projectUrl",
        "url":"https://example.org/", "requireVerified":true});
    assert_eq!(serde_json::to_value(&request).unwrap(), wire);
    request.proof = Some(SourceProof {
        candidate: candidate.clone(),
        source_proof: proof.clone(),
    });
    wire["candidate"] = candidate.into();
    wire["sourceProof"] = proof.into();
    assert_eq!(serde_json::to_value(&request).unwrap(), wire);
    assert!(serde_json::from_value::<SourceProof>(wire).is_err());
}

// Exercise the production scheduler and replace only the final C++ call.
#[test]
fn verification_writes_hold_close_after_the_renderer_and_caller_leave() {
    let runtime = tokio::runtime::Builder::new_current_thread()
        .max_blocking_threads(1)
        .build()
        .unwrap();
    runtime.block_on(async {
        let jobs = Arc::new(NativeJobs::new(Some(vec![42]), runtime.handle()));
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
        let CloseRequest::AfterWork(retry) = jobs.native_close() else {
            panic!("a running save must defer the close")
        };
        assert!(matches!(jobs.native_close(), CloseRequest::AlreadyPending));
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
        retry.await.expect("close notification after write");
        assert!(matches!(jobs.native_close(), CloseRequest::Allow));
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
fn only_a_single_candidate_with_a_valid_token_can_use_the_review_lane() {
    use super::valid_source_query;
    assert!(!valid_source_query(0, None));
    assert!(valid_source_query(1, None));
    assert!(valid_source_query(128, None));
    assert!(!valid_source_query(129, None));
    let token = "07af".repeat(16);
    assert!(valid_source_query(1, Some(&token)));
    assert!(!valid_source_query(2, Some(&token)));
    for invalid in [
        "",
        &token[..63],
        &token.to_ascii_uppercase(),
        &"z".repeat(64),
    ] {
        assert!(!valid_source_query(1, Some(invalid)));
    }
}

#[test]
fn duplicates_are_rejected_before_entering_a_busy_blocking_pool() {
    use super::{denied, network};
    static LANE: tokio::sync::Mutex<()> = tokio::sync::Mutex::const_new(());
    let runtime = tokio::runtime::Builder::new_current_thread()
        .max_blocking_threads(1)
        .build()
        .unwrap();
    let jobs = Arc::new(NativeJobs::new(None, runtime.handle()));
    let (started, active) = mpsc::channel();
    let (release, wait) = mpsc::channel();
    let mut cx = Context::from_waker(Waker::noop());
    let mut first = Box::pin(network(&jobs, &LANE, denied, move || {
        started.send(()).unwrap();
        wait.recv_timeout(Duration::from_secs(10)).unwrap();
        Ok(Value::Null)
    }));
    assert!(first.as_mut().poll(&mut cx).is_pending());
    active.recv_timeout(Duration::from_secs(10)).unwrap();
    // A closed page cannot release the already-running request's permit.
    drop(first);
    for _ in 0..128 {
        let next = network(&jobs, &LANE, denied, || panic!("duplicate network work"));
        let result = std::pin::pin!(next).poll(&mut cx);
        assert!(
            matches!(result, std::task::Poll::Ready(Err(e)) if e.native_error == ERROR_ACCESS_DENIED)
        );
    }
    assert!(jobs.try_close());
    release.send(()).unwrap();
    runtime.block_on(async {
        drop(LANE.lock().await);
    });
}

#[test]
fn closing_rejects_new_network_work_and_skips_queued_calls() {
    use super::{denied, network};
    static LANE: tokio::sync::Mutex<()> = tokio::sync::Mutex::const_new(());
    let runtime = tokio::runtime::Builder::new_current_thread()
        .max_blocking_threads(1)
        .build()
        .unwrap();
    let jobs = Arc::new(NativeJobs::new(None, runtime.handle()));
    let (started, active) = mpsc::channel();
    let (release, wait) = mpsc::channel();
    let worker = runtime.spawn_blocking(move || {
        started.send(()).unwrap();
        wait.recv_timeout(Duration::from_secs(10)).unwrap();
    });
    active.recv_timeout(Duration::from_secs(10)).unwrap();
    let mut queued = Box::pin(network(&jobs, &LANE, denied, || panic!("late request")));
    let mut cx = Context::from_waker(Waker::noop());
    assert!(queued.as_mut().poll(&mut cx).is_pending());
    assert!(jobs.try_close());
    let next = network(&jobs, &LANE, denied, || panic!("closed request"));
    assert!(matches!(
        std::pin::pin!(next).poll(&mut cx),
        std::task::Poll::Ready(Err(e)) if e.native_error == ERROR_BUSY
    ));
    release.send(()).unwrap();
    runtime.block_on(worker).unwrap();
    assert_eq!(
        runtime.block_on(queued).unwrap_err().native_error,
        ERROR_BUSY
    );
    assert!(LANE.try_lock().is_ok());
    jobs.reopen();
    let retry = network(&jobs, &LANE, denied, || Ok(Value::Null));
    assert!(runtime.block_on(retry).unwrap().is_null());
}

#[test]
fn one_pending_probe_allows_local_changes_and_close() {
    let runtime = tokio::runtime::Builder::new_current_thread()
        .build()
        .unwrap();
    runtime.block_on(async {
        let jobs = Arc::new(NativeJobs::new(None, runtime.handle()));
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

use crate::{entry as bootstrap, jobs, model, CloseRequest};

#[test]
fn optional_display_information_survives_the_program_bridge() {
    let row = serde_json::json!({
        "id":"org.example.tool", "name":"Tool", "path":"tool.exe", "arguments":"", "status":"adapted",
        "revision":format!("reg:{}", "a".repeat(64)),
        "verification":format!("https://github.com/EthenGod/ChatGPT-Launcher-Verified-Programs/blob/{}/catalog.json", "b".repeat(40)),
        "display":{"displayName":"Tool Plus", "description":"Details", "version":"1.0.0",
                   "translations":{"zh-CN":{"displayName":"工具"}}, "developer":"Example",
                   "projectUrl":"https://example.org/", "issuesUrl":"https://example.org/issues",
                   "icon":"builtin:network"}
    });
    let item: model::ListedProgram = serde_json::from_value(row.clone()).unwrap();
    assert_eq!(serde_json::to_value(item).unwrap(), row);
}

#[test]
fn unmet_dependencies_reach_the_page_with_the_native_status() {
    let value = serde_json::json!({
        "entries": [{"id": "fixture", "name": "Fixture", "path": "fixture.exe",
                     "arguments": "", "status": "dependency-blocked"}],
        "incomplete": false
    });
    let list: model::ProgramList = serde_json::from_value(value.clone()).unwrap();
    assert_eq!(serde_json::to_value(list).unwrap(), value);
}

#[test]
fn only_one_close_can_be_admitted_and_failure_reopens_the_queue() {
    use std::sync::{Arc, Barrier};

    let runtime = tokio::runtime::Builder::new_current_thread()
        .build()
        .unwrap();
    let jobs = Arc::new(jobs::NativeJobs::new(None, runtime.handle()));
    let start = Arc::new(Barrier::new(2));
    let attempts = [0, 1].map(|_| {
        let (jobs, start) = (Arc::clone(&jobs), Arc::clone(&start));
        std::thread::spawn(move || {
            start.wait();
            jobs.try_close()
        })
    });
    let [first, second] = attempts.map(|thread| thread.join().unwrap());
    assert_ne!(first, second);
    assert!(matches!(jobs.native_close(), CloseRequest::Allow));
    runtime.block_on(async {
        let error = jobs.run(|_| Ok(())).await.unwrap_err();
        assert_eq!(
            error.native_error,
            windows_sys::Win32::Foundation::ERROR_BUSY
        );
        jobs.reopen();
        jobs.run(|_| Ok(())).await.unwrap();
        assert!(jobs.try_close());
    });
}

#[test]
fn native_close_is_available_until_the_page_installs_its_listener() {
    let runtime = tokio::runtime::Builder::new_current_thread()
        .build()
        .unwrap();
    let unread = jobs::NativeJobs::new(None, runtime.handle());
    assert!(matches!(unread.native_close(), CloseRequest::Allow));
    let ready = jobs::NativeJobs::new(None, runtime.handle());
    assert!(ready.listener_ready());
    assert!(matches!(ready.native_close(), CloseRequest::AskPage));
    ready.page_started();
    assert!(matches!(ready.native_close(), CloseRequest::Allow));
    let ready = jobs::NativeJobs::new(None, runtime.handle());
    assert!(ready.listener_ready());
    assert!(ready.try_close());
    assert!(matches!(ready.native_close(), CloseRequest::Allow));
}

#[test]
fn renderer_exit_releases_close_until_a_new_page_is_ready() {
    let runtime = tokio::runtime::Builder::new_current_thread()
        .build()
        .unwrap();
    let jobs = jobs::NativeJobs::new(None, runtime.handle());
    assert!(jobs.listener_ready());
    jobs.renderer_exited();
    assert!(
        !jobs.listener_ready(),
        "a delayed handshake cannot revive the old page"
    );
    jobs.page_started();
    assert!(jobs.listener_ready());
    assert!(matches!(jobs.native_close(), CloseRequest::AskPage));
    jobs.renderer_exited();
    assert!(matches!(jobs.native_close(), CloseRequest::Allow));
}

#[test]
fn cancelled_waiters_leave_but_running_work_still_blocks_close() {
    use std::future::Future;
    use std::sync::{mpsc, Arc};
    use std::task::{Context, Waker};
    use std::time::Duration;

    let runtime = tokio::runtime::Builder::new_current_thread()
        .build()
        .unwrap();
    runtime.block_on(async {
        let jobs = Arc::new(jobs::NativeJobs::new(Some(vec![42]), runtime.handle()));
        let (started, running) = tokio::sync::oneshot::channel();
        let (release, wait) = mpsc::channel();
        let active = Arc::clone(&jobs);
        let caller = tokio::spawn(async move {
            active
                .run(move |paths| {
                    assert_eq!(paths, Some([42u8].as_slice()));
                    started.send(()).unwrap();
                    wait.recv_timeout(Duration::from_secs(10)).unwrap();
                    Ok(())
                })
                .await
        });
        running.await.unwrap();
        assert!(jobs.listener_ready());
        jobs.renderer_exited();
        let CloseRequest::AfterWork(retry) = jobs.native_close() else {
            panic!("a lost page cannot interrupt a native write")
        };
        assert!(matches!(jobs.native_close(), CloseRequest::AlreadyPending));
        jobs.page_started();
        assert!(retry.await.is_err(), "a new page cancels a stale close");
        assert!(jobs.listener_ready());
        caller.abort();
        assert!(caller.await.unwrap_err().is_cancelled());
        assert!(!jobs.try_close());

        let (unexpected, observer) = mpsc::channel();
        let mut cancelled = Box::pin(jobs.run(move |_| {
            unexpected.send(()).unwrap();
            Ok(())
        }));
        assert!(cancelled
            .as_mut()
            .poll(&mut Context::from_waker(Waker::noop()))
            .is_pending());
        drop(cancelled);
        assert_eq!(observer.try_recv(), Err(mpsc::TryRecvError::Disconnected));

        let mut next = Box::pin(jobs.run(|_| Ok(42)));
        assert!(next
            .as_mut()
            .poll(&mut Context::from_waker(Waker::noop()))
            .is_pending());
        release.send(()).unwrap();
        assert_eq!(next.await.unwrap(), 42);
        assert!(jobs.try_close());
    });
}

#[test]
fn failed_worker_releases_both_guards_and_keeps_commit_unknown() {
    let runtime = tokio::runtime::Builder::new_current_thread()
        .build()
        .unwrap();
    let jobs = std::sync::Arc::new(jobs::NativeJobs::new(None, runtime.handle()));
    runtime.block_on(async {
        let error = jobs
            .run::<(), _>(|_| panic!("test worker"))
            .await
            .unwrap_err();
        assert_eq!(error.commit, "unknown");
        jobs.run(|_| Ok(())).await.unwrap();
        assert!(jobs.try_close());
    });
}

#[test]
fn native_action_ids_match_the_cpp_contract() {
    use model::Action;
    let header = include_str!("../../src/SetupBridge.h");
    let (_, declaration) = header.split_once("enum SetupBridgeAction").unwrap();
    let (_, body) = declaration.split_once('{').unwrap();
    let (body, _) = body.split_once('}').unwrap();
    let ids: std::collections::BTreeMap<_, _> = body
        .split(',')
        .map(|field| {
            let (name, value) = field.split_once('=').unwrap();
            (name.trim(), value.trim().parse::<u32>().unwrap())
        })
        .collect();
    let actions = [
        ("SETUP_VALIDATE", Action::Validate),
        ("SETUP_DETECT", Action::Detect),
        ("SETUP_SAVE", Action::Save),
        ("SETUP_DIRECTORY", Action::Directory),
        ("SETUP_ADD_PROGRAM", Action::AddProgram),
        ("SETUP_OPEN_LOCATION", Action::OpenLocation),
        ("SETUP_PREFERENCES", Action::Preferences),
        ("SETUP_LIST_PROGRAMS", Action::ListPrograms),
        ("SETUP_CHATROUTE", Action::ChatRoute),
        ("SETUP_OPEN_PROGRAM_LINK", Action::OpenProgramLink),
        ("SETUP_SET_PROGRAM_ENABLED", Action::SetProgramEnabled),
        ("SETUP_PROGRAM_SETTINGS", Action::ProgramSettings),
        ("SETUP_SETTING_FILE", Action::SettingFile),
        ("SETUP_QUERY_UPDATE", Action::QueryUpdate),
        ("SETUP_LOCAL_UPDATE", Action::LocalUpdate),
        ("SETUP_VERIFICATION", Action::Verification),
        ("SETUP_FEEDBACK", Action::Feedback),
    ];
    assert_eq!(ids.len(), actions.len());
    for (name, action) in actions {
        assert_eq!(ids[name], action as u32, "{name}");
    }
}

#[test]
fn wire_limit_counts_utf8_bytes_and_json_escapes() {
    use crate::bridge::encode;
    use windows_sys::Win32::Foundation::ERROR_INVALID_PARAMETER;
    let mut value = "\n".repeat(32767);
    assert_eq!(encode(&value).unwrap().len(), 65536);
    value.push('x');
    assert_eq!(
        encode(&value).unwrap_err().native_error,
        ERROR_INVALID_PARAMETER
    );
    assert_eq!(
        encode(&"汉".repeat(22000)).unwrap_err().native_error,
        ERROR_INVALID_PARAMETER
    );
    let sample: model::Snapshot =
        serde_json::from_str(include_str!("../fixtures/setup-snapshot.json")).unwrap();
    assert_eq!(
        encode(&sample.options).unwrap(),
        serde_json::to_vec(&sample.options).unwrap()
    );
}

// A native event loop may poll futures without entering Tokio. Exercise the
// actual Windows validator and owned responses without opening a real window.
#[cfg(not(feature = "test-harness"))]
#[test]
fn external_event_loop_can_validate_and_close_without_a_browser() {
    use std::future::Future;
    use std::sync::Arc;
    use std::task::{Context, Poll, Wake, Waker};
    use std::thread;
    use std::time::{Duration, Instant};
    struct Signal(thread::Thread);
    impl Wake for Signal {
        fn wake(self: Arc<Self>) {
            self.0.unpark();
        }
    }
    fn run<T>(task: impl Future<Output = T>) -> T {
        let waker = Waker::from(Arc::new(Signal(thread::current())));
        let mut cx = Context::from_waker(&waker);
        let mut task = std::pin::pin!(task);
        let deadline = Instant::now() + Duration::from_secs(10);
        loop {
            if let Poll::Ready(result) = task.as_mut().poll(&mut cx) {
                break result;
            }
            let remaining = deadline.saturating_duration_since(Instant::now());
            assert!(!remaining.is_zero(), "host callback stalled");
            thread::park_timeout(remaining);
        }
    }
    assert!(tokio::runtime::Handle::try_current().is_err());
    let runtime = tokio::runtime::Builder::new_current_thread()
        .build()
        .unwrap();
    let state = Arc::new(jobs::NativeJobs::new(None, runtime.handle()));
    let sample: model::Snapshot =
        serde_json::from_str(include_str!("../fixtures/setup-snapshot.json")).unwrap();
    let mut opts = sample.options;
    let result = run(crate::service::validate_setup(&state, opts.clone())).unwrap();
    assert!(result.valid, "{result:?}");
    assert!(result
        .arguments
        .contains("--proxy-server=socks5://127.0.0.1:7890"));
    assert!(result.arguments.ends_with(&opts.extra));
    opts.port = "65536".into();
    let result = run(crate::service::validate_setup(&state, opts.clone())).unwrap();
    assert!(!result.valid);
    assert_eq!(
        result.native_error,
        windows_sys::Win32::Foundation::ERROR_INVALID_PARAMETER
    );
    assert!(state.try_close());
    let err = run(crate::service::validate_setup(&state, opts)).unwrap_err();
    assert_eq!(err.native_error, windows_sys::Win32::Foundation::ERROR_BUSY);
}

#[test]
fn raw_command_tail_preserves_quotes_empty_arguments_and_unicode() {
    let cases = [
        (
            "\"C:\\a b\\setup.exe\" --headless plan --extra-arg \"\" --extra-arg \"中文 \\\"x\"",
            "--headless plan --extra-arg \"\" --extra-arg \"中文 \\\"x\"",
        ),
        ("C:\\setup.exe\t  --headless info", "--headless info"),
        ("\"C:\\a b\\setup.exe\"   ", ""),
        ("C:\\setup.exe", ""),
        ("C:\\setup.exe \"\"", "\"\""),
    ];
    for (raw, expected) in cases {
        let raw: Vec<_> = raw.encode_utf16().collect();
        assert_eq!(
            bootstrap::command_tail(&raw),
            expected.encode_utf16().collect::<Vec<_>>()
        );
    }
    let raw = [b'a' as u16, 32, 0xd800, 32, 0xdc00];
    assert_eq!(bootstrap::command_tail(&raw), &raw[2..]);
}

#[test]
fn native_snapshot_preserves_options_and_defaults_the_cloud_fix_on() {
    let text = include_str!("../fixtures/setup-snapshot.json");
    let snapshot: model::Snapshot = serde_json::from_str(text).unwrap();
    assert_eq!(snapshot.schema_version, 1);
    assert!(snapshot.options.silent);
    assert!(!snapshot.options.cloud_codex);
    assert!(matches!(
        snapshot.options.fallback,
        model::LaunchFallback::Stop
    ));
    assert_eq!(
        snapshot.options.extra,
        "\"\" \"中文 参数\" \"quote\\\"end\""
    );
    let mut invalid: serde_json::Value = serde_json::from_str(text).unwrap();
    let mut explicit = invalid.clone();
    explicit["options"]["fallback"] = serde_json::json!("app-id");
    let saved = serde_json::from_value::<model::Snapshot>(explicit).unwrap();
    assert!(matches!(
        saved.options.fallback,
        model::LaunchFallback::AppId
    ));
    let mut legacy = invalid.clone();
    legacy["options"]
        .as_object_mut()
        .unwrap()
        .remove("cloudCodex");
    let old = serde_json::from_value::<model::Snapshot>(legacy).unwrap();
    assert!(old.options.cloud_codex);
    invalid["options"]
        .as_object_mut()
        .unwrap()
        .remove("codexEnv");
    assert!(serde_json::from_value::<model::Snapshot>(invalid).is_err());
}

#[test]
fn compatibility_accepts_only_a_single_explicit_switch() {
    for (tail, expected) in [
        ("--compatibility", true),
        ("\"--compatibility\" \t", true),
        ("", false),
        ("--compatibility --headless info", false),
        ("--headless info --compatibility", false),
        ("--compatibility 中文", false),
        ("--compatibility \"\"", false),
        ("--compatibilityx", false),
    ] {
        assert_eq!(
            bootstrap::is_compatibility(&tail.encode_utf16().collect::<Vec<_>>()),
            expected
        );
    }
}

#[test]
fn load_errors_preserve_the_native_conflict_directory() {
    let mut error =
        serde_json::json!({"nativeError":183, "message":"conflict", "commit":"not-started"});
    assert!(serde_json::from_value::<model::BridgeError>(error.clone())
        .unwrap()
        .conflict_directory
        .is_none());
    error["conflictDirectory"] = "C:\\Example".into();
    let decoded: model::BridgeError = serde_json::from_value(error.clone()).unwrap();
    assert_eq!(serde_json::to_value(&decoded).unwrap(), error);
    let save_error = model::SaveResult::unavailable(0, decoded);
    assert_eq!(save_error.conflict_directory, "C:\\Example");
    assert_eq!(save_error.native_error, 183);
}

#[test]
fn response_failure_preserves_the_independent_native_commit() {
    for (code, expected) in [
        (0, "not-started"),
        (1, "saved"),
        (2, "rolled-back"),
        (3, "rollback-incomplete"),
        (u32::MAX, "rollback-incomplete"),
    ] {
        let response = model::SaveResult::unavailable(code, model::BridgeError::native(8));
        let json = serde_json::to_value(response).unwrap();
        assert_eq!(json["commit"], expected);
        assert_eq!(json["nativeError"], 8);
        if code == 1 {
            assert_eq!(json["warnings"][0], "ui.save.response");
        }
        if code == u32::MAX {
            assert_eq!(json["message"], "ui.save.unknown");
        }
    }
}

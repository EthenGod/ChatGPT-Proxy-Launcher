// SPDX-License-Identifier: GPL-3.0-only
//! A consumer of the public setup API, without a renderer or a web runtime.

// Workspace-wide linting enables every feature. Never run a mixed host.
#[cfg(feature = "ui-prototype")]
fn main() {
    std::process::exit(2);
}

#[cfg(not(feature = "ui-prototype"))]
fn main() {
    use launcher_setup_core::{entry, harness, service};
    use std::path::{Path, PathBuf};
    use windows_sys::Win32::Foundation::{ERROR_BUSY, ERROR_INVALID_PARAMETER};

    const _: () = assert!(entry::HOST_CONTRACT && launcher_setup_core::ISOLATED);

    fn resource(id: u16) -> Option<&'static [u8]> {
        use std::ptr::{null_mut, without_provenance};
        use windows_sys::Win32::System::LibraryLoader::{
            FindResourceW, LoadResource, LockResource, SizeofResource,
        };
        // Numeric resource IDs, RT_RCDATA = 10. The executable is mapped for
        // this process's lifetime and owns these read-only bytes.
        unsafe {
            let name = without_provenance(usize::from(id));
            let item = FindResourceW(null_mut(), name, without_provenance(10));
            if item.is_null() {
                return None;
            }
            let size = SizeofResource(null_mut(), item) as usize;
            let loaded = LoadResource(null_mut(), item);
            assert!(!loaded.is_null() && size != 0);
            let bytes = LockResource(loaded).cast::<u8>();
            assert!(!bytes.is_null());
            Some(std::slice::from_raw_parts(bytes, size))
        }
    }

    // Never accept an existing fixture, a real profile, or a CLI operation.
    assert!(entry::current_command_tail().is_empty());
    let root = PathBuf::from(std::env::var_os("CHATGPT_SETUP_TEST_ROOT").expect("test root"));
    let work = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../work");
    assert!(root.is_absolute());
    assert_eq!(
        root.parent().unwrap().canonicalize().unwrap(),
        work.canonicalize().unwrap()
    );
    std::fs::create_dir(&root).expect("expected a fresh child of work");

    for id in [101, 103, 113] {
        assert!(resource(id).unwrap().starts_with(b"MZ"));
    }
    for id in [104, 105, 106] {
        assert!(resource(id).is_none(), "live ChatRoute asset {id}");
    }
    let capabilities: serde_json::Value = serde_json::from_slice(resource(102).unwrap()).unwrap();
    assert_eq!(capabilities["requiresWebView2"], false);
    let policy: serde_json::Value = serde_json::from_slice(resource(116).unwrap()).unwrap();

    let instance = entry::start().expect("new instance");
    let runtime = tokio::runtime::Builder::new_current_thread()
        .build()
        .unwrap();
    let session = instance.bind(runtime.handle());
    assert!(session
        .window_class
        .starts_with("ChatGPTLauncherSetupPreview"));
    assert!(entry::start().is_none(), "single instance lock lost");
    runtime.block_on(async {
        let state = &session.state;
        let snapshot = service::read_setup_state(state).await.unwrap();
        let directory = harness::root().join("state");
        assert_eq!(Path::new(&snapshot.default_directory), directory);
        assert!(!snapshot.deployed && !snapshot.has_settings && snapshot.mcp.is_some());
        assert_eq!(
            snapshot.payload_bytes as usize,
            resource(101).unwrap().len()
        );
        assert_eq!(policy["tag"], format!("v{}", snapshot.setup_version));

        let mut options = snapshot.options;
        options.proxy = true;
        options.port = "1080".into();
        let result = service::validate_setup(state, options.clone())
            .await
            .unwrap();
        assert!(
            result.valid
                && result
                    .arguments
                    .contains("--proxy-server=http://127.0.0.1:1080")
        );
        options.port = "65536".into();
        let result = service::validate_setup(state, options.clone())
            .await
            .unwrap();
        assert!(!result.valid && result.native_error == ERROR_INVALID_PARAMETER);

        assert!(state.try_close());
        let error = service::validate_setup(state, options).await.unwrap_err();
        assert_eq!(error.native_error, ERROR_BUSY);
        assert!(!directory.exists(), "read-only host deployed files");
    });
    drop(session);
    assert!(entry::start().is_some(), "single instance lock retained");
    println!("PASS standalone setup host: resources, isolated state, validation and close");
}

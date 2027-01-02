// SPDX-License-Identifier: GPL-3.0-only
#[path = "../setup-resources.rs"]
mod resources;
use std::{env, fs, path::PathBuf};

fn main() {
    assert_eq!(
        env::var("TARGET").unwrap(),
        "x86_64-pc-windows-msvc",
        "Windows x64 MSVC only"
    );
    // canonicalize() adds a verbatim Windows prefix that cl.exe misparses.
    let manifest = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap());
    let root = manifest.parent().unwrap().parent().unwrap();
    let version = env::var("CARGO_PKG_VERSION").unwrap();
    println!(
        "cargo:rerun-if-changed={}",
        root.join("frontend/package.json").display()
    );
    println!(
        "cargo:rerun-if-changed={}",
        root.join("src/Setup.manifest").display()
    );
    let package: serde_json::Value =
        serde_json::from_str(&fs::read_to_string(root.join("frontend/package.json")).unwrap())
            .unwrap();
    let config: serde_json::Value =
        serde_json::from_str(&fs::read_to_string("tauri.conf.json").unwrap()).unwrap();
    assert_eq!(package["version"], version);
    assert_eq!(config["version"], version);
    if !tauri_build::is_dev() {
        let overrides: serde_json::Value =
            serde_json::from_str(&env::var("TAURI_CONFIG").unwrap_or_else(|_| "{}".into()))
                .unwrap();
        let dist = overrides
            .pointer("/build/frontendDist")
            .or_else(|| config.pointer("/build/frontendDist"))
            .and_then(serde_json::Value::as_str)
            .expect("Local frontend directory required");
        assert!(
            !dist.contains(':'),
            "Use a relative frontendDist; drive paths are interpreted as URLs"
        );
        assert!(
            manifest.join(dist).join("index.html").is_file(),
            "Build the frontend before embedding it"
        );
    }

    let windows = tauri_build::WindowsAttributes::new()
        .static_vc_runtime(true)
        .window_icon_path(root.join("assets/ChatGPT.ico"))
        .app_manifest(fs::read_to_string(root.join("src/Setup.manifest")).unwrap())
        .append_rc_content(resources::payloads(
            root,
            &version,
            root.join("src/SetupUiCapabilities.json"),
        ));
    tauri_build::try_build(
        tauri_build::Attributes::new()
            .windows_attributes(windows)
            .app_manifest(tauri_build::AppManifest::new().commands(&[
                "read_setup_state",
                "setup_window_ready",
                "set_setup_appearance",
                "close_setup_window",
                "validate_setup",
                "detect_setup_port",
                "save_setup",
                "choose_setup_directory",
                "add_setup_program",
                "list_setup_programs",
                "verify_program_source",
                "verification_settings",
                "open_program_link",
                "set_program_enabled",
                "query_update",
                "local_update",
                "program_settings",
                "choose_setting_file",
                "configure_chatroute",
                "chatroute_nodes",
                "test_chatroute_udp",
                "setup_feedback",
                "open_setup_location",
                "set_setup_preferences",
            ])),
    )
    .expect("Tauri build configuration failed");
}

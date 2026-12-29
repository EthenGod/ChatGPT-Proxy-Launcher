// SPDX-License-Identifier: GPL-3.0-only
//! Shared at build time only. The host must declare its own UI requirements
//! (resource 102); native payloads and verification pins are common.
use sha2::{Digest, Sha256};
use std::{
    env,
    fmt::Write,
    fs,
    path::{Path, PathBuf},
};

pub fn payloads(root: &Path, version: &str, capabilities: PathBuf) -> String {
    let catalog_path = root.join("src/VerifiedPrograms.json");
    let project_path = root.join("src/VerifiedProjects.json");
    let source_path = root.join("src/VerifiedSources.json");
    let settings_path = root.join("src/VerifiedSettings.json");
    for (path, field) in [
        (&settings_path, "SettingsSnapshotSha256"),
        (&catalog_path, "SnapshotSha256"),
        (&project_path, "ProjectSnapshotSha256"),
        (&source_path, "SourceSnapshotSha256"),
    ] {
        let mut digest = String::with_capacity(64);
        for byte in Sha256::digest(fs::read(path).unwrap()) {
            write!(digest, "{byte:02x}").unwrap();
        }
        let pin = format!("inline constexpr wchar_t {field}[] = L\"{digest}\";");
        assert!(
            include_str!("../src/VerifiedPrograms.h").contains(&pin),
            "Unapproved verification catalog. Check the reviewed commit and digest."
        );
    }
    println!(
        "cargo:rerun-if-changed={}",
        root.join("src/AppVersion.h").display()
    );
    let version_header = fs::read_to_string(root.join("src/AppVersion.h")).unwrap();
    assert!(
        version_header.contains(&format!("#define APP_RELEASE_VERSION \"{version}\"")),
        "Version differs from AppVersion.h"
    );

    println!("cargo:rerun-if-env-changed=CHATGPT_UI_TEST_LAUNCHER");
    let launcher_dir = if env::var("CHATGPT_UI_TEST_LAUNCHER").as_deref() == Ok("1") {
        "work/ui-test-native"
    } else {
        "outputs"
    };
    let launcher = root.join(launcher_dir).join("ChatGPTProxyLauncher.exe");
    assert!(
        launcher.is_file(),
        "Build the native launcher first with build.cmd"
    );
    let notice = root.join(launcher_dir).join("ChatGPTLauncherNotice.exe");
    assert!(notice.is_file(), "Build the notification helper first");
    // Only a build-time package can supply the worker. Never search next to
    // the running setup EXE or read paths from web content.
    println!("cargo:rerun-if-env-changed=CHATGPT_CHATROUTE_PACKAGE");
    let mut data = String::new();
    let mut resource = |id, path: PathBuf| {
        assert!(path.is_file(), "Missing setup resource {id}");
        println!("cargo:rerun-if-changed={}", path.display());
        let file = path.display().to_string().replace('\\', "\\\\");
        write!(data, "\n{id} RCDATA \"{file}\"").unwrap();
    };
    resource(101, launcher);
    resource(102, capabilities);
    resource(103, notice);
    resource(109, catalog_path);
    resource(110, source_path);
    resource(117, project_path);
    resource(111, settings_path);
    let helper_dir = if launcher_dir == "outputs" {
        "work"
    } else {
        launcher_dir
    };
    resource(
        113,
        root.join(helper_dir)
            .join("update/ChatGPTLauncherUpdate.exe"),
    );
    resource(114, root.join("src/UpdateProgram.json"));
    resource(115, root.join("src/UpdateDisplay.json"));
    resource(116, root.join("tools/release-level.json"));
    // A developer's package path must never put a live worker in an isolated UI.
    let package =
        env::var_os("CHATGPT_CHATROUTE_PACKAGE").filter(|_| !cfg!(feature = "test-harness"));
    if package.is_some() || cfg!(all(feature = "test-harness", not(feature = "ui-prototype"))) {
        resource(107, root.join("extensions/chatroute/companion.json"));
        resource(108, root.join("extensions/chatroute/companion.ui.json"));
    }
    if let Some(dir) = package {
        let dir = PathBuf::from(dir);
        assert!(dir.is_absolute(), "Expected an absolute package directory");
        let package_manifest = dir.join("companion.json");
        println!("cargo:rerun-if-changed={}", package_manifest.display());
        let supplied: serde_json::Value =
            serde_json::from_slice(&fs::read(package_manifest).unwrap()).unwrap();
        let expected: serde_json::Value =
            serde_json::from_str(include_str!("../extensions/chatroute/companion.json")).unwrap();
        for field in ["id", "version", "entry"] {
            assert_eq!(supplied[field], expected[field], "Wrong ChatRoute package");
        }
        resource(104, dir.join("ChatRoute.exe"));
        resource(105, dir.join("sdk/WinDivert.dll"));
        resource(106, dir.join("sdk/LICENSE"));
    }
    data
}

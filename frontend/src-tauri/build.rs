use sha2::{Digest, Sha256};
use std::{env, fmt::Write, fs, path::PathBuf};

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
            include_str!("../../src/VerifiedPrograms.h").contains(&pin),
            "Unapproved verification catalog. Check the reviewed commit and digest."
        );
    }
    let version_header = fs::read_to_string(root.join("src/AppVersion.h")).unwrap();
    assert!(
        version_header.contains(&format!("#define APP_RELEASE_VERSION \"{version}\"")),
        "Version differs from AppVersion.h"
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

    // Link the core and compatibility UI, excluding the standalone WinMain.
    let sources = [
        "Localization",
        "SetupCore",
        "SetupArguments",
        "CodexEnv",
        "AutomationJson",
        "AutomationIO",
        "DeploymentDiscovery",
        "SetupCommandLine",
        "CompanionManifest",
        "CompanionRegistry",
        "StartupIntegration",
        "SetupBridge",
        "SetupProgramIcons",
        "SetupUiServices",
        "ChatGPTLauncherSetup",
        "ProxyDetection",
        "CodexClose",
    ];
    let mut native = cc::Build::new();
    native
        .cpp(true)
        .static_crt(true)
        .define("SETUP_UI_EMBEDDED", None)
        .opt_level(1);
    for flag in include_str!("../../tools/msvc-common.rsp").lines() {
        native.flag(flag);
    }
    for name in sources {
        native.file(root.join(format!("src/{name}.cpp")));
    }
    native.compile("setup_native");
    for library in [
        "kernel32",
        "user32",
        "shell32",
        "ole32",
        "uuid",
        "shlwapi",
        "windowscodecs",
        "crypt32",
        "advapi32",
        "xmllite",
        "version",
        "gdi32",
        "gdiplus",
        "comctl32",
        "uxtheme",
        "dwmapi",
        "iphlpapi",
        "ws2_32",
        "winhttp",
        "runtimeobject",
    ] {
        println!("cargo:rustc-link-lib={library}");
    }
    println!("cargo:rerun-if-changed={}", root.join("src").display());
    for header in ["Probe.h", "SocksUdp.h", "SocketIo.h"] {
        println!(
            "cargo:rerun-if-changed={}",
            root.join("extensions/chatroute").join(header).display()
        );
    }
    println!(
        "cargo:rerun-if-changed={}",
        root.join("work/LocalizationData.h").display()
    );
    println!(
        "cargo:rerun-if-changed={}",
        root.join("frontend/package.json").display()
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
    println!("cargo:rerun-if-changed={}", launcher.display());
    let notice = root.join(launcher_dir).join("ChatGPTLauncherNotice.exe");
    assert!(notice.is_file(), "Build the notification helper first");
    println!("cargo:rerun-if-changed={}", notice.display());
    // Resource 102 identifies dual-UI builds without running an old EXE.
    // Only a build-time package can supply the worker. Never search next to
    // the running setup EXE or read paths from web content.
    println!("cargo:rerun-if-env-changed=CHATGPT_CHATROUTE_PACKAGE");
    let mut route_rc = String::new();
    let mut resource = |id, path: PathBuf| {
        assert!(path.is_file(), "Missing setup resource {id}");
        println!("cargo:rerun-if-changed={}", path.display());
        let file = path.display().to_string().replace('\\', "\\\\");
        route_rc.push_str(&format!("\n{id} RCDATA \"{file}\""));
    };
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
            serde_json::from_str(include_str!("../../extensions/chatroute/companion.json"))
                .unwrap();
        for field in ["id", "version", "entry"] {
            assert_eq!(supplied[field], expected[field], "Wrong ChatRoute package");
        }
        resource(104, dir.join("ChatRoute.exe"));
        resource(105, dir.join("sdk/WinDivert.dll"));
        resource(106, dir.join("sdk/LICENSE"));
    }
    let windows = tauri_build::WindowsAttributes::new()
        .static_vc_runtime(true)
        .window_icon_path(root.join("assets/ChatGPT.ico"))
        .app_manifest(fs::read_to_string(root.join("src/Setup.manifest")).unwrap())
        .append_rc_content(format!(
            "101 RCDATA \"{}\"\n103 RCDATA \"{}\"\n102 RCDATA \"{}\"{route_rc}",
            launcher.display().to_string().replace('\\', "\\\\"),
            notice.display().to_string().replace('\\', "\\\\"),
            root.join("src/SetupUiCapabilities.json")
                .display()
                .to_string()
                .replace('\\', "\\\\")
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
                "setup_feedback",
                "open_setup_location",
                "set_setup_preferences",
            ])),
    )
    .expect("Tauri build configuration failed");
}

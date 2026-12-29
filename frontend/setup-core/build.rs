// SPDX-License-Identifier: GPL-3.0-only
use std::{env, path::PathBuf};

#[cfg(all(feature = "host-contract", not(feature = "ui-prototype")))]
#[path = "../setup-resources.rs"]
mod resources;

#[cfg(all(feature = "host-contract", not(feature = "ui-prototype")))]
fn host_contract(root: &std::path::Path) {
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    let capabilities = out.join("host-capabilities.json");
    std::fs::write(
        &capabilities,
        br#"{"schemaVersion":1,"requiresWebView2":false}"#,
    )
    .unwrap();
    let policy: serde_json::Value =
        serde_json::from_str(include_str!("../../tools/release-level.json")).unwrap();
    let version = policy["tag"].as_str().unwrap().strip_prefix('v').unwrap();
    let payloads = resources::payloads(root, version, capabilities);
    let rc = out.join("setup-host.rc");
    std::fs::write(&rc, format!("#pragma code_page(65001)\n{payloads}")).unwrap();
    embed_resource::compile_for_examples(&rc, embed_resource::NONE)
        .manifest_required()
        .expect("compile isolated setup host resources");
}

fn main() {
    assert_eq!(
        env::var("TARGET").unwrap(),
        "x86_64-pc-windows-msvc",
        "Windows x64 MSVC only"
    );
    // canonicalize() adds a verbatim Windows prefix that cl.exe misparses.
    let manifest = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap());
    let root = manifest.parent().unwrap().parent().unwrap();
    #[cfg(all(feature = "host-contract", not(feature = "ui-prototype")))]
    host_contract(root);
    // Keep the same C ABI and compatibility UI in every Windows host. No WinMain here.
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
    for header in [
        "Context.h",
        "Probe.h",
        "Restart.h",
        "Session.h",
        "SocksUdp.h",
        "SocketIo.h",
    ] {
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
        root.join("tools/msvc-common.rsp").display()
    );
}

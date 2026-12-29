// SPDX-License-Identifier: GPL-3.0-only
//! Complete CLI and compatibility dispatch before asking a host to build any UI.
#[cfg(feature = "test-harness")]
use crate::harness;
use crate::{bridge, jobs::NativeJobs, mcp_proxy, NativeState};
use std::os::windows::io::OwnedHandle;

/// Only the isolated, windowless example may skip normal UI initialization.
pub const HOST_CONTRACT: bool = cfg!(all(
    feature = "host-contract",
    not(feature = "ui-prototype")
));

/// Match the Windows executable-token scan, then preserve the remaining UTF-16
/// exactly. Do not round-trip user arguments through UTF-8 or re-quote them.
pub fn command_tail(command: &[u16]) -> &[u16] {
    let mut quoted = false;
    let mut end = 0;
    while end < command.len() {
        let ch = command[end];
        if ch == 34 {
            quoted = !quoted;
        } else if !quoted && (ch == 32 || ch == 9) {
            break;
        }
        end += 1;
    }
    while end < command.len() && (command[end] == 32 || command[end] == 9) {
        end += 1;
    }
    &command[end..]
}

pub fn current_command_tail() -> Vec<u16> {
    unsafe {
        let raw = windows_sys::Win32::System::Environment::GetCommandLineW();
        if raw.is_null() {
            return vec![];
        }
        let mut len = 0;
        while len < 32767 && *raw.add(len) != 0 {
            len += 1;
        }
        command_tail(std::slice::from_raw_parts(raw, len)).to_vec()
    }
}

pub fn is_compatibility(tail: &[u16]) -> bool {
    let end = tail
        .iter()
        .rposition(|&ch| ch != 32 && ch != 9)
        .map_or(0, |i| i + 1);
    ["--compatibility", "\"--compatibility\""]
        .iter()
        .any(|value| tail[..end].iter().copied().eq(value.encode_utf16()))
}

pub(crate) fn mcp_home() -> std::path::PathBuf {
    #[cfg(feature = "test-harness")]
    return harness::root().to_owned();
    #[cfg(not(feature = "test-harness"))]
    std::env::var_os("CODEX_HOME")
        .filter(|v| !v.is_empty())
        .map(std::path::PathBuf::from)
        .or_else(|| std::env::home_dir().map(|p| p.join(".codex")))
        .unwrap_or_default()
}

/// Created only after CLI dispatch and single-instance checks.
pub struct Instance {
    locks: [OwnedHandle; 2],
    window_class: String,
    paths: Option<Vec<u8>>,
}

/// The host must retain this guard through the end of the event loop.
pub struct Session {
    _locks: [OwnedHandle; 2],
    pub window_class: String,
    pub state: NativeState,
}

pub fn start() -> Option<Instance> {
    let tail = current_command_tail();
    if HOST_CONTRACT || cfg!(feature = "program-sample") {
        if !tail.is_empty() {
            std::process::exit(2);
        }
    } else {
        bridge::initialize();
    }
    if !tail.is_empty() {
        let mut args = std::env::args_os();
        if args.nth(1).as_deref() == Some(std::ffi::OsStr::new("--mcp-proxy")) {
            let home = mcp_home();
            let args: Result<Vec<_>, _> = args.map(|x| x.into_string()).collect();
            let code = args
                .map_err(|_| 20)
                .and_then(|args| mcp_proxy::execute(&home, &args));
            std::process::exit(code.unwrap_or_else(|e| e));
        }
    }
    #[cfg(not(feature = "test-harness"))]
    let paths: Option<Vec<u8>> = None;
    #[cfg(feature = "test-harness")]
    let paths = Some(harness::paths());
    let compatibility = is_compatibility(&tail);
    // Same binary and CLI contract. Do this before any GUI lock, window, or runtime is created.
    if !tail.is_empty() && !compatibility {
        std::process::exit(bridge::headless(&tail, paths.as_deref()));
    }
    #[cfg(not(feature = "test-harness"))]
    let window_class = String::from("ChatGPTLauncherSetup");
    #[cfg(feature = "test-harness")]
    let window_class = harness::window_class();
    let locks = match bridge::acquire_gui(&window_class) {
        Ok(Some(handle)) => handle,
        Ok(None) => return None,
        Err(code) => {
            if !HOST_CONTRACT {
                bridge::bootstrap_error(compatibility);
            }
            std::process::exit(code as i32);
        }
    };
    if compatibility {
        run_compatibility(paths.as_deref(), &window_class);
    }
    Some(Instance {
        locks,
        window_class,
        paths,
    })
}

impl Instance {
    /// Use the host's blocking pool even when a different event loop polls a future.
    pub fn bind(self, executor: &tokio::runtime::Handle) -> Session {
        Session {
            _locks: self.locks,
            window_class: self.window_class,
            state: std::sync::Arc::new(NativeJobs::new(self.paths, executor)),
        }
    }

    pub fn fallback(&self) -> ! {
        if cfg!(feature = "program-sample") {
            bridge::initialize();
            startup_error();
        }
        run_compatibility(self.paths.as_deref(), &self.window_class)
    }
}

pub fn startup_error() -> ! {
    bridge::bootstrap_error(false);
    std::process::exit(1)
}

fn run_compatibility(paths: Option<&[u8]>, window_class: &str) -> ! {
    #[cfg(feature = "test-harness")]
    harness::mark("compatibility-entered");
    let code = bridge::compatibility(paths, window_class);
    if code != 0 {
        bridge::bootstrap_error(true);
    }
    std::process::exit(code);
}

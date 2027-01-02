// SPDX-License-Identifier: GPL-3.0-only
//! On-demand UDP diagnostics and opt-in routing for ChatRoute.
mod catalog;
mod core;
#[cfg(feature = "diagnostics")]
mod diagnostics;
mod probe;
pub use catalog::{nodes, parse, Mode, Node};
pub use core::Core;
fn hex(bytes: &[u8]) -> String {
    use std::fmt::Write;
    let mut text = String::with_capacity(bytes.len() * 2);
    for b in bytes {
        write!(text, "{b:02x}").unwrap();
    }
    text
}
#[cfg(feature = "diagnostics")]
pub use diagnostics::{diagnose, Report};

#[cfg(not(feature = "diagnostics"))]
mod controller {
    use super::*;
    use std::{os::windows::io::AsRawHandle, ptr::null_mut, time::Duration};

    // Bit 0 is WebRTC, bit 1 is QUIC. A working path must stay on the
    // original proxy even when the other UDP port needs a fallback.
    fn failed(port: u16, enabled: u8, timeout: Duration) -> u8 {
        let check = |bit| {
            if enabled & bit != 0 && probe::probe(port, bit == 1, timeout).is_none() {
                bit
            } else {
                0
            }
        };
        if enabled == 3 {
            std::thread::scope(|s| {
                let voice = s.spawn(|| check(1));
                check(2) | voice.join().unwrap_or(1)
            })
        } else {
            check(enabled)
        }
    }

    pub(super) fn choose<T>(
        enabled: u8,
        port: u16,
        check: impl Fn(u16, u8, Duration) -> u8,
        start: impl FnOnce() -> Result<(T, u16), &'static str>,
    ) -> Result<Option<(T, u8)>, &'static str> {
        let missing = check(port, enabled, Duration::from_millis(2100));
        if missing == 0 {
            return Ok(None);
        }
        let (core, backup) = start()?;
        if check(backup, missing, Duration::from_millis(4200)) != 0 {
            return Err("probe");
        }
        Ok(Some((core, missing)))
    }

    // Only the ordinary controller calls this once per new session. The elevated
    // worker receives a loopback port, never a node, executable or configuration.
    #[no_mangle]
    unsafe extern "C" fn chatroute_udp_open(
        key: *const u8,
        len: usize,
        port: u16,
        enabled: u8,
        chosen: *mut u16,
        replaced: *mut u8,
    ) -> *mut Core {
        if key.is_null()
            || chosen.is_null()
            || replaced.is_null()
            || len != 69
            || port == 0
            || !(1..=3).contains(&enabled)
        {
            return null_mut();
        }
        *chosen = 0;
        *replaced = 0;
        let Ok(policy) = std::str::from_utf8(std::slice::from_raw_parts(key, len)) else {
            return null_mut();
        };
        if parse(policy).is_none() {
            return null_mut();
        }
        let result = std::panic::catch_unwind(|| {
            choose(enabled, port, failed, || {
                let core = Core::start(policy)?;
                let backup = core.port;
                Ok((core, backup))
            })
        });
        match result {
            Ok(Ok(None)) => {
                *chosen = port;
                null_mut()
            }
            Ok(Ok(Some((mut c, mask)))) => {
                if !c.alive() {
                    return null_mut();
                }
                *chosen = c.port;
                *replaced = mask;
                Box::into_raw(Box::new(c))
            }
            _ => null_mut(),
        }
    }
    #[no_mangle]
    unsafe extern "C" fn chatroute_udp_handle(p: *const Core) -> *mut std::ffi::c_void {
        (*p).child.as_raw_handle()
    }
    #[no_mangle]
    unsafe extern "C" fn chatroute_udp_close(p: *mut Core) {
        if !p.is_null() {
            drop(Box::from_raw(p))
        }
    }
}

// SPDX-License-Identifier: GPL-3.0-only
//! On-demand UDP diagnostics and opt-in routing for ChatRoute.
mod catalog;
mod core;
#[cfg(feature = "diagnostics")]
mod diagnostics;
mod probe;
mod uot;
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

// A route may use the existing proxy, a single isolated node, or a UoT
// adapter on top of either. Drop the adapter before its upstream process.
struct Route {
    bridge: Option<uot::Bridge>,
    core: Option<Core>,
    tcp: u16,
}
impl Route {
    fn start(port: u16, policy: &str) -> Result<Self, &'static str> {
        let (mode, id) = parse(policy).ok_or("missing")?;
        let (core, wrap) = if id.is_empty() {
            if port == 0 {
                return Err("port");
            }
            (None, uot::Stream::new(mode))
        } else {
            let (c, wrap) = Core::start(policy)?;
            (Some(c), wrap)
        };
        let tcp = core.as_ref().map_or(port, |c| c.port);
        let bridge = wrap
            .map(|target| uot::Bridge::start(tcp, target))
            .transpose()
            .map_err(|_| "port")?;
        Ok(Self { bridge, core, tcp })
    }
    fn udp(&self) -> u16 {
        self.bridge.as_ref().map_or(self.tcp, |b| b.port)
    }
    fn alive(&mut self) -> bool {
        self.core.as_mut().is_none_or(Core::alive)
            && self
                .bridge
                .as_ref()
                .is_none_or(|b| b.worker.as_ref().is_some_and(|h| !h.is_finished()))
    }
}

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
        follow_current: bool,
        check: impl Fn(u16, u8, Duration) -> u8,
        start: impl FnOnce() -> Result<(T, u16), &'static str>,
    ) -> Result<Option<(T, u8)>, &'static str> {
        let missing = check(port, enabled, Duration::from_millis(2100));
        if missing == 0 {
            return Ok(None);
        }
        let (core, backup) = match start() {
            Ok(route) => route,
            Err(_) if follow_current => return Ok(None),
            Err(code) => return Err(code),
        };
        let failed = check(backup, missing, Duration::from_millis(4200));
        // A working voice route must survive a blocked 443 probe. A user-
        // specified replacement still has to pass its full preflight.
        if failed != 0 && !follow_current {
            return Err("probe");
        }
        let switched = missing & !failed;
        Ok((switched != 0).then_some((core, switched)))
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
    ) -> *mut Route {
        if key.is_null()
            || chosen.is_null()
            || replaced.is_null()
            || !matches!(len, 4 | 69)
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
        let Some((_, id)) = parse(policy) else {
            return null_mut();
        };
        let result = std::panic::catch_unwind(|| {
            choose(enabled, port, id.is_empty(), failed, || {
                let core = Route::start(port, policy)?;
                let backup = core.udp();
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
                *chosen = c.udp();
                *replaced = mask;
                Box::into_raw(Box::new(c))
            }
            _ => null_mut(),
        }
    }
    #[no_mangle]
    unsafe extern "C" fn chatroute_udp_handle(p: *const Route) -> *mut std::ffi::c_void {
        let route = &*p;
        if let Some(c) = &route.core {
            return c.child.as_raw_handle();
        }
        route
            .bridge
            .as_ref()
            .and_then(|b| b.worker.as_ref())
            .map_or(null_mut(), AsRawHandle::as_raw_handle)
    }
    #[no_mangle]
    unsafe extern "C" fn chatroute_udp_close(p: *mut Route) {
        if !p.is_null() {
            drop(Box::from_raw(p))
        }
    }
}

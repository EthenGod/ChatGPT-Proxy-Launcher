// SPDX-License-Identifier: GPL-3.0-only
// Same document code as setup. No WebView, async runtime or filesystem writes.
#![allow(dead_code)]
include!("../src-tauri/src/mcp_document.rs");
include!("../src-tauri/src/mcp_repair.rs");

/// # Safety
/// Caller supplies independent, valid buffers for this synchronous call.
/// All output storage belongs to the caller. A rejected plan writes nothing.
#[no_mangle]
pub unsafe extern "C" fn repair_mcp(
    directory: *const u16,
    units: usize,
    input: *const u8,
    len: usize,
    header: *const u8,
    size: usize,
    output: *mut u8,
    capacity: usize,
) -> usize {
    std::panic::catch_unwind(|| {
        if units > 32767 || len > LIMIT || size > 256 || capacity != LIMIT {
            return 0;
        }
        let Ok(home) = String::from_utf16(std::slice::from_raw_parts(directory, units)) else {
            return 0;
        };
        let current = std::slice::from_raw_parts(input, len);
        let mark = std::slice::from_raw_parts(header, size);
        let Ok(next) = repair_document(Path::new(&home), current, mark) else {
            return 0;
        };
        if next.is_empty() || next.len() > capacity {
            return 0;
        }
        std::ptr::copy_nonoverlapping(next.as_ptr(), output, next.len());
        next.len()
    })
    .unwrap_or(0)
}

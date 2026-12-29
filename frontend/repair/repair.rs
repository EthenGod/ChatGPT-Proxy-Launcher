// SPDX-License-Identifier: GPL-3.0-only
// Same document code as setup. No WebView, async runtime or filesystem writes.
#![allow(dead_code)]
include!("../setup-core/src/mcp_document.rs");
include!("../setup-core/src/mcp_repair.rs");

use std::ffi::c_void;

type CopyOutput = unsafe extern "C" fn(*mut c_void, *const u8, usize) -> bool;

/// # Safety
/// The caller keeps the input slices and context valid for this call.
/// The callback must copy the bytes synchronously, retain no pointers and never unwind.
/// Success without a callback means the current document is already correct.
#[no_mangle]
pub unsafe extern "C" fn repair_mcp_into(
    directory: *const u16,
    units: usize,
    input: *const u8,
    len: usize,
    header: *const u8,
    size: usize,
    context: *mut c_void,
    copy: Option<CopyOutput>,
) -> bool {
    let Some(copy) = copy else { return false };
    if directory.is_null()
        || input.is_null()
        || header.is_null()
        || context.is_null()
        || !(1..=32767).contains(&units)
        || !(1..=LIMIT).contains(&len)
        || !(1..=256).contains(&size)
    {
        return false;
    }
    std::panic::catch_unwind(|| {
        let Ok(home) = String::from_utf16(std::slice::from_raw_parts(directory, units)) else {
            return false;
        };
        let current = std::slice::from_raw_parts(input, len);
        let mark = std::slice::from_raw_parts(header, size);
        let Ok(next) = repair_document(Path::new(&home), current, mark) else {
            return false;
        };
        match next {
            Cow::Borrowed(_) => true,
            Cow::Owned(bytes) if !bytes.is_empty() && bytes.len() <= LIMIT => {
                bytes == current || copy(context, bytes.as_ptr(), bytes.len())
            }
            _ => false,
        }
    })
    .unwrap_or(false)
}

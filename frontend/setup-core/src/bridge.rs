use crate::model::{Action, BridgeError, Options, SaveResult, Snapshot};
use serde::de::DeserializeOwned;
use std::os::windows::io::{FromRawHandle, OwnedHandle, RawHandle};
use std::{ptr, slice};
use windows_sys::Win32::Foundation::{ERROR_ALREADY_EXISTS, ERROR_INVALID_DATA};

const MAX_RESPONSE: usize = 1024 * 1024;
const MAX_REQUEST: usize = 64 * 1024; // automation::contract::JsonBytes

// Enforce the native limit while escaping strings, before a large intermediary
// can be queued or handed to C++. Return the same native status as the ABI.
struct Request(Vec<u8>);

impl std::io::Write for Request {
    fn write(&mut self, bytes: &[u8]) -> std::io::Result<usize> {
        if bytes.len() > MAX_REQUEST - self.0.len() {
            return Err(std::io::ErrorKind::InvalidInput.into());
        }
        self.0
            .try_reserve(bytes.len())
            .map_err(|_| std::io::ErrorKind::OutOfMemory)?;
        self.0.extend_from_slice(bytes);
        Ok(bytes.len())
    }
    fn flush(&mut self) -> std::io::Result<()> {
        Ok(())
    }
}

pub(crate) fn encode(request: &impl serde::Serialize) -> Result<Vec<u8>, BridgeError> {
    use std::io::ErrorKind;
    use windows_sys::Win32::Foundation::{ERROR_INVALID_PARAMETER, ERROR_NOT_ENOUGH_MEMORY};
    let mut bytes = Request(Vec::new());
    // Match serde_json::to_vec on the normal small-request path.
    bytes
        .0
        .try_reserve(128)
        .map_err(|_| BridgeError::native(ERROR_NOT_ENOUGH_MEMORY))?;
    serde_json::to_writer(&mut bytes, request).map_err(|error| {
        BridgeError::native(match error.io_error_kind() {
            Some(ErrorKind::InvalidInput) => ERROR_INVALID_PARAMETER,
            Some(ErrorKind::OutOfMemory) => ERROR_NOT_ENOUGH_MEMORY,
            _ => ERROR_INVALID_DATA,
        })
    })?;
    Ok(bytes.0)
}

#[repr(C)]
struct Buffer {
    data: *mut u8,
    length: usize,
}
impl Default for Buffer {
    fn default() -> Self {
        Self {
            data: ptr::null_mut(),
            length: 0,
        }
    }
}
impl Drop for Buffer {
    fn drop(&mut self) {
        // This allocation always belongs to the C++ bridge, including error replies.
        unsafe { setup_bridge_free(self) }
    }
}
impl Buffer {
    fn decode<T: DeserializeOwned>(&self, code: u32) -> Result<T, BridgeError> {
        if self.data.is_null() || self.length == 0 || self.length > MAX_RESPONSE {
            return Err(BridgeError::native(if code == 0 {
                ERROR_INVALID_DATA
            } else {
                code
            }));
        }
        // C++ owns these bytes until this Buffer drops. Deserialization owns its result.
        let data = unsafe { slice::from_raw_parts(self.data, self.length) };
        if code != 0 {
            return Err(serde_json::from_slice(data).unwrap_or_else(|_| BridgeError::native(code)));
        }
        serde_json::from_slice(data).map_err(|_| BridgeError::native(ERROR_INVALID_DATA))
    }
}
unsafe extern "C" {
    fn setup_bridge_initialize();
    fn setup_bridge_commit_mcp(
        path: *const u16,
        id: *const u16,
        before: *const u8,
        before_len: usize,
        after: *const u8,
        after_len: usize,
        rebased: *const u8,
        rebased_len: usize,
        commit: *mut u32,
    ) -> u32;
    fn setup_bridge_action(
        action: u32,
        request: *const u8,
        request_length: usize,
        paths: *const u8,
        paths_length: usize,
        owner: usize,
        output: *mut Buffer,
        commit: *mut u32,
    ) -> u32;
    fn setup_bridge_free(buffer: *mut Buffer);
    fn setup_bridge_read_state(paths: *const u8, length: usize, output: *mut Buffer) -> u32;
    fn setup_bridge_headless(
        tail: *const u16,
        length: usize,
        paths: *const u8,
        paths_length: usize,
    ) -> i32;
    fn setup_bridge_show_bootstrap_error(compatibility_failed: u32);
    fn setup_bridge_acquire_gui(
        window_class: *const u16,
        session: *mut RawHandle,
        user: *mut RawHandle,
    ) -> u32;
    fn setup_bridge_compatibility(paths: *const u8, length: usize, window_class: *const u16)
        -> i32;
}
fn bytes(value: Option<&[u8]>) -> (*const u8, usize) {
    value.map_or((ptr::null(), 0), |v| (v.as_ptr(), v.len()))
}
pub fn initialize() {
    unsafe { setup_bridge_initialize() }
}
pub fn commit_mcp(
    path: &std::path::Path,
    id: &str,
    before: &[u8],
    after: &[u8],
    rebased: Option<&[u8]>,
) -> Result<(), (u32, u32)> {
    use std::os::windows::ffi::OsStrExt;
    let path: Vec<_> = path.as_os_str().encode_wide().chain([0]).collect();
    let id: Vec<_> = id.encode_utf16().chain([0]).collect();
    let (base, base_len) = bytes(rebased);
    let mut commit = 0;
    let code = unsafe {
        setup_bridge_commit_mcp(
            path.as_ptr(),
            id.as_ptr(),
            before.as_ptr(),
            before.len(),
            after.as_ptr(),
            after.len(),
            base,
            base_len,
            &mut commit,
        )
    };
    if code == 0 {
        Ok(())
    } else {
        Err((code, commit))
    }
}
pub fn bootstrap_error(compatibility_failed: bool) {
    unsafe { setup_bridge_show_bootstrap_error(u32::from(compatibility_failed)) }
}
pub fn headless(tail: &[u16], paths: Option<&[u8]>) -> i32 {
    let (paths, length) = bytes(paths);
    unsafe { setup_bridge_headless(tail.as_ptr(), tail.len(), paths, length) }
}
pub fn acquire_gui(window_class: &str) -> Result<Option<[OwnedHandle; 2]>, u32> {
    let class: Vec<_> = window_class.encode_utf16().chain([0]).collect();
    let mut session = ptr::null_mut();
    let mut user = ptr::null_mut();
    match unsafe { setup_bridge_acquire_gui(class.as_ptr(), &mut session, &mut user) } {
        0 => Ok(Some(unsafe {
            [
                OwnedHandle::from_raw_handle(session),
                OwnedHandle::from_raw_handle(user),
            ]
        })),
        ERROR_ALREADY_EXISTS => Ok(None),
        error => Err(error),
    }
}

pub fn compatibility(paths: Option<&[u8]>, window_class: &str) -> i32 {
    let (paths, length) = bytes(paths);
    let class: Vec<_> = window_class.encode_utf16().chain([0]).collect();
    unsafe { setup_bridge_compatibility(paths, length, class.as_ptr()) }
}
pub fn read_state(paths: Option<&[u8]>) -> Result<Snapshot, BridgeError> {
    let mut buffer = Buffer::default();
    let (paths, length) = bytes(paths);
    let code = unsafe { setup_bridge_read_state(paths, length, &mut buffer) };
    let state: Snapshot = buffer.decode(code)?;
    if state.schema_version != 1 || state.payload_bytes == 0 {
        return Err(BridgeError::native(ERROR_INVALID_DATA));
    }
    Ok(state)
}

pub fn action<T: DeserializeOwned>(
    action: Action,
    request: &impl serde::Serialize,
    paths: Option<&[u8]>,
    owner: usize,
) -> (u32, Result<T, BridgeError>) {
    let mut buffer = Buffer::default();
    let request = match encode(request) {
        Ok(value) => value,
        Err(error) => return (0, Err(error)),
    };
    let (paths, length) = bytes(paths);
    let mut commit = 0;
    let code = unsafe {
        setup_bridge_action(
            action as u32,
            request.as_ptr(),
            request.len(),
            paths,
            length,
            owner,
            &mut buffer,
            &mut commit,
        )
    };
    (commit, buffer.decode(code))
}
pub fn save(options: Options, paths: Option<&[u8]>) -> SaveResult {
    let (commit, result) = action::<SaveResult>(Action::Save, &options, paths, 0);
    result.unwrap_or_else(|error| SaveResult::unavailable(commit, error))
}

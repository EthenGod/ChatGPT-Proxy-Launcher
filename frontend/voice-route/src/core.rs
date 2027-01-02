// SPDX-License-Identifier: GPL-3.0-only
//! Start exactly one verified local core, without passing a subscription to the child.
use crate::catalog::{self, Family};
use sha2::{Digest, Sha256};
use std::{
    collections::BTreeSet,
    env,
    fs::{self, File},
    io::{self, Write},
    mem::size_of,
    net::{Ipv4Addr, TcpListener, UdpSocket},
    os::windows::{
        ffi::OsStringExt,
        fs::MetadataExt,
        io::{AsRawHandle, FromRawHandle, OwnedHandle},
        process::CommandExt,
    },
    path::{Path, PathBuf},
    process::{Child, Command, Stdio},
    time::{Duration, Instant},
};
use windows_sys::Win32::{
    Foundation::INVALID_HANDLE_VALUE,
    NetworkManagement::IpHelper::{
        GetExtendedTcpTable, MIB_TCPROW_OWNER_PID, TCP_TABLE_OWNER_PID_LISTENER,
    },
    Security::{GetTokenInformation, TokenElevation, TOKEN_ELEVATION, TOKEN_QUERY},
    System::{Diagnostics::ToolHelp::*, Threading::*},
};

// SHA-256 of the extracted upstream Windows x64 executables, not the archives.
// Do not run an unverified core merely because it has a familiar name.
const ENGINES: &[(u64, &str, Family)] = &[
    (
        73973248,
        "60b7336156e510111d69ebe58a82d3cef4f96450ee1c4aa65927bd2c4bf4f663",
        Family::SingBox,
    ), // 1.14.10
    (
        34864640,
        "1ca7a2cf61ba2c5d20b21a80d405b57933939751081cb289f07bd8ddf7cc3185",
        Family::Xray,
    ), // 26.11.9
    (
        39981056,
        "e7a78aa95f164569658e8d1affb566c510be119e643b71cfab45be12de649cec",
        Family::V2ray,
    ), // 5.53.0
    (
        61185024,
        "0d406bcc913958c8d8e43ac418c58d7519b938d1503b6f965770a2bb9ea002b2",
        Family::Clash,
    ), // v1.19.35 amd64-v3
    (
        61185024,
        "ae3ac5ffb692123e0ab06a0a2620a73381d945a5222ed9c3a843038e0c203db0",
        Family::Clash,
    ), // v1.19.35 amd64
    (
        61208576,
        "ab30f18dbe4daa7923ce119287e6493c190a63eb18ca12ecbc00ab2549ae7a89",
        Family::Clash,
    ), // v1.19.35 amd64-v2
    (
        47458816,
        "98986b574e41f92b22ed65aa42a61ad8cadf886cc7b3f76b722cd73a3a52d878",
        Family::Clash,
    ), // v1.19.29 amd64-v2
];
fn unelevated() -> bool {
    // SAFETY: Win32 fills fixed-size structures. The token handle is owned on success.
    unsafe {
        let mut token = std::ptr::null_mut();
        if OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token) == 0 {
            return false;
        }
        let token = OwnedHandle::from_raw_handle(token);
        let mut level = TOKEN_ELEVATION::default();
        let mut n = 0;
        GetTokenInformation(
            token.as_raw_handle(),
            TokenElevation,
            (&mut level as *mut TOKEN_ELEVATION).cast(),
            size_of::<TOKEN_ELEVATION>() as u32,
            &mut n,
        ) != 0
            && level.TokenIsElevated == 0
    }
}
pub(crate) fn candidates() -> BTreeSet<PathBuf> {
    let mut files = BTreeSet::new();
    // SAFETY: snapshot and process handles are checked before use. Both buffers are caller-owned.
    unsafe {
        let h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if h == INVALID_HANDLE_VALUE {
            return files;
        }
        let snapshot = OwnedHandle::from_raw_handle(h);
        let mut row = PROCESSENTRY32W {
            dwSize: size_of::<PROCESSENTRY32W>() as u32,
            ..Default::default()
        };
        let mut ok = Process32FirstW(snapshot.as_raw_handle(), &mut row);
        while ok != 0 && files.len() < 24 {
            let e = row
                .szExeFile
                .iter()
                .position(|x| *x == 0)
                .unwrap_or(row.szExeFile.len());
            let name = String::from_utf16_lossy(&row.szExeFile[..e]).to_ascii_lowercase();
            let known = matches!(
                name.as_str(),
                "verge-mihomo.exe"
                    | "sing-box.exe"
                    | "xray.exe"
                    | "v2ray.exe"
                    | "mihomo.exe"
                    | "clash-meta.exe"
                    | "mihomo-windows-amd64.exe"
                    | "mihomotag-serv.exe"
                    | "clash-verge.exe"
                    | "mihomo party.exe"
                    | "clash party.exe"
            );
            if known {
                let h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, row.th32ProcessID);
                if !h.is_null() {
                    let proc = OwnedHandle::from_raw_handle(h);
                    let mut path = [0u16; 1024];
                    let mut n = path.len() as u32;
                    if QueryFullProcessImageNameW(
                        proc.as_raw_handle(),
                        0,
                        path.as_mut_ptr(),
                        &mut n,
                    ) != 0
                    {
                        let path =
                            PathBuf::from(std::ffi::OsString::from_wide(&path[..n as usize]));
                        match name.as_str() {
                            "clash-verge.exe" => {
                                files.insert(path.with_file_name("verge-mihomo.exe"));
                            }
                            "mihomo party.exe" | "clash party.exe" => {
                                files.insert(
                                    path.with_file_name("resources")
                                        .join("files")
                                        .join("mihomo.exe"),
                                );
                            }
                            _ => {
                                files.insert(path);
                            }
                        }
                    }
                }
            }
            ok = Process32NextW(snapshot.as_raw_handle(), &mut row);
        }
    }
    files
}
pub(crate) fn verified(path: &Path, family: Family) -> Option<File> {
    let mut f = catalog::plain(path)?;
    let size = f.metadata().ok()?.len();
    if !ENGINES.iter().any(|x| x.0 == size && x.2 == family) {
        return None;
    }
    let mut hash = Sha256::new();
    let mut buf = vec![0u8; 128 * 1024];
    loop {
        let n = io::Read::read(&mut f, &mut buf).ok()?;
        if n == 0 {
            break;
        }
        hash.update(&buf[..n]);
    }
    let digest = crate::hex(&hash.finalize());
    ENGINES
        .iter()
        .any(|x| x.0 == size && x.1 == digest && x.2 == family)
        .then_some(f)
}
fn owns_port(pid: u32, port: u16) -> bool {
    let mut entries = vec![0u32; 32 * 1024];
    let mut bytes = (entries.len() * 4) as u32;
    // SAFETY: TCP table is an aligned DWORD count followed by DWORD-aligned rows.
    unsafe {
        if GetExtendedTcpTable(
            entries.as_mut_ptr().cast(),
            &mut bytes,
            0,
            2,
            TCP_TABLE_OWNER_PID_LISTENER,
            0,
        ) != 0
        {
            return false;
        }
        let len = entries[0] as usize;
        if len > (entries.len() - 1) * 4 / size_of::<MIB_TCPROW_OWNER_PID>() {
            return false;
        }
        let rows =
            std::slice::from_raw_parts(entries.as_ptr().add(1).cast::<MIB_TCPROW_OWNER_PID>(), len);
        rows.iter().any(|r| {
            r.dwOwningPid == pid
                && r.dwLocalAddr.to_ne_bytes() == [127, 0, 0, 1]
                && u16::from_be(r.dwLocalPort as u16) == port
        })
    }
}
struct Scratch(PathBuf);
impl Drop for Scratch {
    fn drop(&mut self) {
        // Remove only this core's local cache and the directory if empty.
        if self
            .0
            .symlink_metadata()
            .is_ok_and(|m| m.file_attributes() & 0x400 == 0)
        {
            let _ = fs::remove_file(self.0.join("cache.db"));
            let _ = fs::remove_dir(&self.0);
        }
    }
}
pub struct Core {
    pub port: u16,
    pub(crate) child: Child,
    _scratch: Scratch,
}
impl Core {
    pub fn alive(&mut self) -> bool {
        matches!(self.child.try_wait(), Ok(None))
    }
    pub(crate) fn start(policy: &str) -> Result<(Self, Option<crate::uot::Stream>), &'static str> {
        if !unelevated() {
            return Err("elevated");
        }
        let (mode, node) = catalog::resolve(policy).ok_or("missing")?;
        let family = node.family;
        let wrap = node.bridge_target(mode);
        let (exe, _pin) = candidates()
            .into_iter()
            .find_map(|p| verified(&p, family).map(|f| (p, f)))
            .ok_or("engine")?;
        let tcp = TcpListener::bind((Ipv4Addr::LOCALHOST, 0)).map_err(|_| "port")?;
        let port = tcp.local_addr().map_err(|_| "port")?.port();
        let udp = UdpSocket::bind((Ipv4Addr::LOCALHOST, port)).map_err(|_| "port")?;
        let config = node.config(mode, port).ok_or("unsupported")?;
        let dir = env::temp_dir().join(format!("ChatRoute-{}", uuid::Uuid::new_v4()));
        fs::create_dir(&dir).map_err(|_| "core")?;
        let scratch = Scratch(dir);
        let mut cmd = Command::new(exe);
        match family {
            Family::Clash => cmd.arg("-d").arg(&scratch.0).args(["-f", "-"]),
            Family::SingBox => cmd.args(["run", "-c", "stdin"]),
            Family::Xray => cmd.args(["run", "-c", "stdin:", "-format", "json"]),
            Family::V2ray => cmd.args(["run", "-format", "json"]),
        };
        cmd.current_dir(&scratch.0)
            .env_clear()
            .env("SystemRoot", env::var_os("SystemRoot").ok_or("core")?)
            .stdin(Stdio::piped())
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .creation_flags(CREATE_NO_WINDOW);
        drop((tcp, udp));
        let child = cmd.spawn().map_err(|_| "core")?;
        let mut core = Self {
            port,
            child,
            _scratch: scratch,
        };
        let mut input = core.child.stdin.take().ok_or("core")?;
        let writer = std::thread::Builder::new()
            .spawn(move || input.write_all(&config))
            .map_err(|_| "core")?;
        let end = Instant::now() + Duration::from_secs(3);
        while Instant::now() < end && core.alive() {
            if writer.is_finished() && owns_port(core.child.id(), port) {
                if matches!(writer.join(), Ok(Ok(()))) {
                    return Ok((core, wrap));
                }
                break;
            }
            std::thread::sleep(Duration::from_millis(45));
        }
        Err("core")
    }
}
impl Drop for Core {
    fn drop(&mut self) {
        if self.alive() {
            let _ = self.child.kill();
        }
        let _ = self.child.wait();
    }
}

// SPDX-License-Identifier: GPL-3.0-only
//! All diagnostic traffic passes through SOCKS5 on IPv4 loopback. No direct fallback.
use std::{
    io::{self, Read, Write},
    net::{Ipv4Addr, SocketAddr, SocketAddrV4, TcpStream, UdpSocket},
    time::{Duration, Instant},
};
use uuid::Uuid;

fn local(port: u16) -> SocketAddr {
    SocketAddr::from((Ipv4Addr::LOCALHOST, port))
}
fn invalid() -> io::Error {
    io::ErrorKind::InvalidData.into()
}
pub(crate) fn left(end: Instant) -> io::Result<Duration> {
    end.checked_duration_since(Instant::now())
        .filter(|t| !t.is_zero())
        .ok_or_else(|| io::ErrorKind::TimedOut.into())
}
fn read(s: &mut TcpStream, mut buf: &mut [u8], end: Instant) -> io::Result<()> {
    while !buf.is_empty() {
        s.set_read_timeout(Some(left(end)?))?;
        let n = s.read(buf)?;
        if n == 0 {
            return Err(io::ErrorKind::UnexpectedEof.into());
        }
        buf = &mut buf[n..]
    }
    Ok(())
}
fn socks(port: u16, cmd: u8, dst: &[u8], end: Instant) -> io::Result<(TcpStream, u16)> {
    let mut sock = TcpStream::connect_timeout(&local(port), left(end)?)?;
    sock.set_write_timeout(Some(left(end)?))?;
    sock.write_all(&[5, 1, 0])?;
    let mut head = [0; 4];
    read(&mut sock, &mut head[..2], end)?;
    if head[..2] != [5, 0] {
        return Err(invalid());
    }
    sock.write_all(&[&[5u8, cmd, 0][..], dst].concat())?;
    read(&mut sock, &mut head, end)?;
    if head[..3] != [5, 0, 0] {
        return Err(invalid());
    }
    let mut addr = [0u8; 256];
    let len = match head[3] {
        1 => 4,
        4 => 16,
        3 if cmd == 1 => {
            read(&mut sock, &mut addr[..1], end)?;
            usize::from(addr[0])
        }
        _ => return Err(invalid()),
    };
    read(&mut sock, &mut addr[..len], end)?;
    if cmd == 3
        && !addr[..len].iter().all(|x| *x == 0)
        && addr[..len] != [127, 0, 0, 1]
        && !(len == 16 && addr[..15] == [0; 15] && addr[15] == 1)
    {
        return Err(invalid());
    }
    let mut p = [0; 2];
    read(&mut sock, &mut p, end)?;
    Ok((sock, u16::from_be_bytes(p)))
}
#[cfg(feature = "diagnostics")]
pub(crate) const OPENAI: &[u8] = b"\x03\x0bchatgpt.com\x01\xbb";
#[cfg(feature = "diagnostics")]
pub(crate) fn connect(port: u16, end: Instant) -> io::Result<TcpStream> {
    socks(port, 1, OPENAI, end).map(|x| x.0)
}
pub(crate) struct Relay {
    _control: TcpStream,
    pub socket: UdpSocket,
}
impl Relay {
    pub fn new(port: u16, end: Instant) -> io::Result<Self> {
        let socket = UdpSocket::bind(local(0))?;
        let [h, l] = socket.local_addr()?.port().to_be_bytes();
        let (ctrl, relay) = socks(port, 3, &[1, 127, 0, 0, 1, h, l], end)?;
        if relay == 0 {
            return Err(invalid());
        }
        socket.connect(local(relay))?;
        socket.set_write_timeout(Some(Duration::from_millis(250)))?;
        Ok(Self {
            _control: ctrl,
            socket,
        })
    }
    pub fn send(&self, target: &[u8], body: &[u8]) -> io::Result<()> {
        let packet = [&[0u8; 3][..], target, body].concat();
        if self.socket.send(&packet)? != packet.len() {
            return Err(invalid());
        }
        Ok(())
    }
}
pub fn probe(port: u16, voice: bool, timeout: Duration) -> Option<u32> {
    let start = Instant::now();
    let end = start + timeout;
    let relay = Relay::new(port, end).ok()?;
    // Public Cloudflare STUN and TURN Binding endpoints. Match IP, port, transaction and address attribute.
    let peer = if voice {
        SocketAddrV4::new(Ipv4Addr::new(162, 159, 207, 0), 3478)
    } else {
        SocketAddrV4::new(Ipv4Addr::new(141, 101, 90, 1), 443)
    };
    let mut dst = vec![1];
    dst.extend(peer.ip().octets());
    dst.extend(peer.port().to_be_bytes());
    let mut request = [0u8; 20];
    request[1] = 1;
    request[4..8].copy_from_slice(&0x2112a442u32.to_be_bytes());
    request[8..].copy_from_slice(&Uuid::new_v4().as_bytes()[..12]);
    let mut buf = [0u8; 2048];
    for stop in [start + timeout / 4, start + timeout / 2, end] {
        if stop <= Instant::now() {
            continue;
        }
        relay.send(&dst, &request).ok()?;
        while let Ok(t) = left(stop) {
            relay.socket.set_read_timeout(Some(t)).ok()?;
            let n = match relay.socket.recv(&mut buf) {
                Ok(n) => n,
                Err(e)
                    if matches!(
                        e.kind(),
                        io::ErrorKind::TimedOut | io::ErrorKind::WouldBlock
                    ) =>
                {
                    break
                }
                Err(_) => return None,
            };
            if n >= 30
                && buf[..3] == [0; 3]
                && buf[3..10] == dst
                && matches_binding(&buf[10..n], &request)
            {
                return Some(start.elapsed().as_millis().max(1) as u32);
            }
        }
    }
    None
}
fn matches_binding(r: &[u8], request: &[u8; 20]) -> bool {
    if r.len() < 20
        || r[..2] != [1, 1]
        || r[4..20] != request[4..]
        || r.len() != 20 + usize::from(u16::from_be_bytes([r[2], r[3]]))
    {
        return false;
    }
    let mut body = &r[20..];
    let mut found = false;
    while !body.is_empty() {
        if body.len() < 4 {
            return false;
        }
        let len = usize::from(u16::from_be_bytes([body[2], body[3]]));
        let padded = 4 + ((len + 3) & !3);
        if padded > body.len() {
            return false;
        }
        if body[..2] == [0, 32] {
            if !matches!(len, 8 | 20)
                || body[4] != 0
                || !matches!((len, body[5]), (8, 1) | (20, 2))
                || body[6..8] == request[4..6]
            {
                return false;
            }
            found = true
        }
        body = &body[padded..]
    }
    found
}
#[cfg(test)]
#[path = "../../../tests/rust/voice_probe.rs"]
mod tests;

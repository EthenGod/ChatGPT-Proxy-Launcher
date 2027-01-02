// SPDX-License-Identifier: GPL-3.0-only
//! Fixed anonymous tests only. Do not infer an authenticated voice session from any of them.
use crate::{
    probe::{self, left, Relay, OPENAI},
    Route,
};
use bytes::BytesMut;
use quinn_proto::{
    crypto::rustls::{HandshakeData, QuicClientConfig},
    ClientConfig, DatagramEvent, Endpoint, EndpointConfig, Event,
};
use serde::Serialize;
use std::{
    io::{ErrorKind, Write},
    net::SocketAddr,
    sync::Arc,
    time::{Duration, Instant},
};

const HOST: &str = "chatgpt.com";
const TIMEOUT: Duration = Duration::from_secs(5);

#[derive(Serialize, Debug)]
#[serde(rename_all = "camelCase")]
pub struct Report {
    pub tls: Option<u32>,
    pub quic: Option<u32>,
    pub quic_reply: bool,
    pub stun: Option<u32>,
    pub binding443: Option<u32>,
}
#[allow(
    deprecated,
    reason = "Use the same rustls provider as Quinn for anonymous connectivity checks only"
)]
fn tls_config() -> rustls::ClientConfig {
    let roots = rustls::RootCertStore::from_iter(webpki_roots::TLS_SERVER_ROOTS.iter().cloned());
    rustls::ClientConfig::builder_with_provider(Arc::new(rustls::crypto::ring::default_provider()))
        .with_safe_default_protocol_versions()
        .expect("ring TLS")
        .with_root_certificates(roots)
        .with_no_client_auth()
}
fn tls(port: u16) -> Option<u32> {
    let start = Instant::now();
    let end = start + TIMEOUT;
    let mut s = probe::connect(port, end).ok()?;
    let mut tls =
        rustls::ClientConnection::new(Arc::new(tls_config()), HOST.try_into().ok()?).ok()?;
    while tls.is_handshaking() || tls.wants_write() {
        if tls.wants_write() {
            s.set_write_timeout(Some(left(end).ok()?)).ok()?;
            if tls.write_tls(&mut s).ok()? == 0 {
                return None;
            }
        } else {
            s.set_read_timeout(Some(left(end).ok()?)).ok()?;
            if tls.read_tls(&mut s).ok()? == 0 {
                return None;
            }
            tls.process_new_packets().ok()?;
        }
    }
    s.flush().ok()?;
    Some(start.elapsed().as_millis().max(1) as u32)
}
// A domain request can return an IP address. TLS authenticates the server name.
fn reply(data: &[u8]) -> Option<&[u8]> {
    if !data.starts_with(&[0, 0, 0]) {
        return None;
    }
    let end = match *data.get(3)? {
        1 => 8,
        4 => 20,
        3 => 5 + usize::from(*data.get(4)?),
        _ => return None,
    };
    if data.get(end..end + 2)? != 443u16.to_be_bytes() {
        return None;
    }
    data.get(end + 2..)
}
fn quic(port: u16, received: &mut bool) -> Option<u32> {
    let start = Instant::now();
    let end = start + TIMEOUT;
    let relay = Relay::new(port, end).ok()?;
    let mut tls = tls_config();
    tls.alpn_protocols = vec![b"h3".to_vec()];
    let client = ClientConfig::new(Arc::new(QuicClientConfig::try_from(tls).ok()?));
    let mut ep = Endpoint::new(Arc::new(EndpointConfig::default()), None, false, None);
    // Synthetic peer identity for the protocol engine. Every packet goes to the loopback relay.
    let peer = SocketAddr::from(([127, 0, 0, 1], 443));
    let (handle, mut conn) = ep.connect(Instant::now(), client, peer, HOST).ok()?;
    let mut outgoing = Vec::with_capacity(2048);
    let mut buf = [0u8; 8192];
    let mut sent = 0;
    for _ in 0..128 {
        let now = Instant::now();
        if now >= end {
            return None;
        }
        while let Some(event) = conn.poll_endpoint_events() {
            if let Some(event) = ep.handle_event(handle, event) {
                conn.handle_event(event)
            }
        }
        loop {
            outgoing.clear();
            let Some(tx) = conn.poll_transmit(now, 1, &mut outgoing) else {
                break;
            };
            sent += 1;
            if sent > 40 {
                return None;
            }
            relay.send(OPENAI, outgoing.get(..tx.size)?).ok()?;
        }
        while let Some(event) = conn.poll() {
            match event {
                Event::Connected => {
                    let details = conn
                        .crypto_session()
                        .handshake_data()?
                        .downcast::<HandshakeData>()
                        .ok()?;
                    if details.protocol.as_deref() != Some(&b"h3"[..]) {
                        return None;
                    }
                    let ms = start.elapsed().as_millis().max(1) as u32;
                    conn.close(Instant::now(), 0u32.into(), Default::default());
                    outgoing.clear();
                    if let Some(tx) = conn.poll_transmit(Instant::now(), 1, &mut outgoing) {
                        let _ = relay.send(OPENAI, &outgoing[..tx.size]);
                    }
                    return Some(ms);
                }
                Event::ConnectionLost { .. } => return None,
                _ => {}
            }
        }
        let until = conn.poll_timeout().unwrap_or(end).min(end);
        let Ok(wait) = left(until) else {
            conn.handle_timeout(Instant::now());
            continue;
        };
        relay.socket.set_read_timeout(Some(wait)).ok()?;
        match relay.socket.recv(&mut buf) {
            Ok(n) => {
                let Some(body) = reply(&buf[..n]) else {
                    continue;
                };
                outgoing.clear();
                if let Some(DatagramEvent::ConnectionEvent(id, event)) = ep.handle(
                    Instant::now(),
                    peer,
                    None,
                    None,
                    BytesMut::from(body),
                    &mut outgoing,
                ) {
                    if id == handle {
                        // A response routed to this connection, even a close
                        // frame, is distinct from a completed TLS handshake.
                        *received = true;
                        conn.handle_event(event)
                    }
                }
            }
            Err(e) if matches!(e.kind(), ErrorKind::TimedOut | ErrorKind::WouldBlock) => {
                conn.handle_timeout(Instant::now())
            }
            Err(_) => return None,
        }
    }
    None
}
pub fn diagnose(port: u16, policy: &str) -> Result<Report, &'static str> {
    let core = if policy.is_empty() {
        None
    } else {
        Some(Route::start(port, policy)?)
    };
    let tcp = core.as_ref().map_or(port, |c| c.tcp);
    let port = core.as_ref().map_or(port, Route::udp);
    if port == 0 {
        return Err("port");
    }
    let report = std::thread::scope(|scope| {
        let https = scope.spawn(|| tls(tcp));
        let h3 = scope.spawn(|| {
            let mut received = false;
            (quic(port, &mut received), received)
        });
        let binding = scope.spawn(|| probe::probe(port, true, TIMEOUT));
        let binding443 = probe::probe(port, false, TIMEOUT);
        let (quic, quic_reply) = h3.join().unwrap_or_default();
        Report {
            tls: https.join().unwrap_or(None),
            quic,
            quic_reply,
            stun: binding.join().unwrap_or(None),
            binding443,
        }
    });
    if core.is_some_and(|mut c| !c.alive()) {
        return Err("core");
    }
    Ok(report)
}
#[cfg(test)]
#[path = "../../../tests/rust/voice_diagnostics.rs"]
mod tests;

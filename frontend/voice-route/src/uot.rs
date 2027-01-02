// SPDX-License-Identifier: GPL-3.0-only
//! Stream adapter for a local SOCKS5 proxy. One fixed peer per association,
//! matching ChatRoute's worker. Only the SOCKS listener is dialled locally.
//! Format: https://github.com/SagerNet/sing/tree/dev/common/uot
use crate::Mode;
use std::{
    future::{poll_fn, Future},
    io,
    net::{Ipv4Addr, Ipv6Addr},
    pin::pin,
    sync::Arc,
    task::Poll,
    thread,
    time::Duration,
};
use tokio::{
    io::{AsyncRead, AsyncReadExt, AsyncWriteExt},
    net::{TcpListener, TcpStream, UdpSocket},
    sync::{oneshot, Semaphore},
    time::timeout,
};

const IP: Ipv4Addr = Ipv4Addr::LOCALHOST;
const PAYLOAD: usize = 8192;
const HEADER: usize = 3 + 19;
const LIMIT: Duration = Duration::from_secs(5);
// The isolated sing-box SOCKS listener consumes UoT service addresses itself.
// Use a private name only inside that listener, restored by its route action.
pub(crate) const LOCAL_ALIAS: &str = "uot.chatroute.invalid";

#[derive(Clone, Copy)]
pub(crate) struct Stream {
    pub name: &'static str,
    v2: bool,
}
impl Stream {
    pub fn new(mode: Mode) -> Option<Self> {
        let name = match mode {
            Mode::Uot1 => "sp.udp-over-tcp.arpa",
            Mode::Uot2 => "sp.v2.udp-over-tcp.arpa",
            Mode::Node => return None,
        };
        Some(Self {
            name,
            v2: mode == Mode::Uot2,
        })
    }
}
fn invalid() -> io::Error {
    io::ErrorKind::InvalidData.into()
}

// Stop as soon as the control connection, either direction or the owner exits.
// Dropping the other future cancels outstanding I/O, including partial frames.
async fn race<T>(a: impl Future<Output = T>, b: impl Future<Output = T>) -> T {
    let mut a = pin!(a);
    let mut b = pin!(b);
    poll_fn(move |cx| match a.as_mut().poll(cx) {
        Poll::Ready(value) => Poll::Ready(value),
        Poll::Pending => b.as_mut().poll(cx),
    })
    .await
}

pub(crate) struct Bridge {
    pub port: u16,
    pub worker: Option<thread::JoinHandle<()>>,
    stop: Option<oneshot::Sender<()>>,
}
impl Bridge {
    pub fn start(upstream: u16, stream: Stream) -> io::Result<Self> {
        if upstream == 0 {
            return Err(invalid());
        }
        let listener = std::net::TcpListener::bind((IP, 0))?;
        let port = listener.local_addr()?.port();
        if port == upstream {
            return Err(invalid());
        }
        listener.set_nonblocking(true)?;
        let rt = tokio::runtime::Builder::new_current_thread()
            .enable_all()
            .build()?;
        let listener = {
            let _enter = rt.enter();
            TcpListener::from_std(listener)?
        };
        let (stop, stopped) = oneshot::channel();
        let worker = thread::Builder::new()
            .name("chatroute-uot".into())
            .spawn(move || {
                rt.block_on(race(
                    async {
                        let _ = stopped.await;
                    },
                    async {
                        // Eight media associations plus setup and health checks.
                        let pool = Arc::new(Semaphore::new(12));
                        while let Ok((client, peer)) = listener.accept().await {
                            if peer.ip() != IP {
                                continue;
                            }
                            let Ok(slot) = pool.clone().try_acquire_owned() else {
                                continue;
                            };
                            tokio::spawn(async move {
                                let _permit = slot;
                                let _ = serve(client, upstream, stream).await;
                            });
                        }
                    },
                ));
            })?;
        Ok(Self {
            port,
            worker: Some(worker),
            stop: Some(stop),
        })
    }
}
impl Drop for Bridge {
    fn drop(&mut self) {
        if let Some(tx) = self.stop.take() {
            let _ = tx.send(());
        }
        if let Some(worker) = self.worker.take() {
            let _ = worker.join();
        }
    }
}

async fn associate(client: &mut TcpStream) -> io::Result<UdpSocket> {
    let mut hello = [0; 3];
    client.read_exact(&mut hello).await?;
    if hello != [5, 1, 0] {
        return Err(invalid());
    }
    client.write_all(&[5, 0]).await?;
    let mut request = [0; 10];
    client.read_exact(&mut request).await?;
    let source = u16::from_be_bytes([request[8], request[9]]);
    if request[..8] != [5, 3, 0, 1, 127, 0, 0, 1] || source == 0 {
        return Err(invalid());
    }
    let udp = UdpSocket::bind((IP, 0)).await?;
    udp.connect((IP, source)).await?;
    let [a, b] = udp.local_addr()?.port().to_be_bytes();
    client.write_all(&[5, 0, 0, 1, 127, 0, 0, 1, a, b]).await?;
    Ok(udp)
}

// Ping the proxy only after the first datagram. Local UDP ASSOCIATE preflights
// must not cause a DNS lookup or an outbound stream.
async fn connect(upstream: u16, target: Stream, dst: &[u8]) -> io::Result<TcpStream> {
    let mut stream = TcpStream::connect((IP, upstream)).await?;
    stream.set_nodelay(true)?;
    stream.write_all(&[5, 1, 0]).await?;
    let mut head = [0; 4];
    stream.read_exact(&mut head[..2]).await?;
    if head[..2] != [5, 0] {
        return Err(invalid());
    }
    let name = target.name;
    let mut request = vec![5, 1, 0, 3, name.len() as u8];
    request.extend(name.as_bytes());
    // SOCKS clients often reject port zero. The UoT service is identified by
    // the reserved name. Destination ports are carried inside the stream.
    request.extend(443u16.to_be_bytes());
    stream.write_all(&request).await?;
    stream.read_exact(&mut head).await?;
    if head[..3] != [5, 0, 0] {
        return Err(invalid());
    }
    let n = match head[3] {
        1 => 4,
        4 => 16,
        3 => stream.read_u8().await? as usize,
        _ => return Err(invalid()),
    };
    let mut bound = [0; 257];
    stream.read_exact(&mut bound[..n + 2]).await?;
    if target.v2 {
        // Packet mode, followed by the first SOCKS address. Packet mode accepts
        // an IP response to the diagnostic hostname without local resolution.
        stream.write_all(&[&[0][..], dst].concat()).await?;
    }
    Ok(stream)
}

fn peer(packet: &[u8]) -> io::Result<&[u8]> {
    if !packet.starts_with(&[0, 0, 0]) {
        return Err(invalid());
    }
    let dst = &packet[3..];
    let n = match dst.first() {
        Some(1) if dst.len() >= 7 => {
            let ip = Ipv4Addr::new(dst[1], dst[2], dst[3], dst[4]);
            if ip.is_unspecified()
                || ip.is_loopback()
                || ip.is_private()
                || ip.is_link_local()
                || ip.is_multicast()
                || ip.is_broadcast()
            {
                return Err(invalid());
            }
            7
        }
        Some(4) if dst.len() >= 19 => {
            let ip = Ipv6Addr::from(<[u8; 16]>::try_from(&dst[1..17]).map_err(|_| invalid())?);
            if (ip.segments()[0] & 0xe000) != 0x2000 {
                return Err(invalid());
            }
            19
        }
        Some(3) if dst.starts_with(crate::probe::OPENAI) => crate::probe::OPENAI.len(),
        _ => return Err(invalid()),
    };
    if !matches!(u16::from_be_bytes([dst[n - 2], dst[n - 1]]), 3478 | 443)
        || !(1..=PAYLOAD).contains(&(dst.len() - n))
    {
        return Err(invalid());
    }
    Ok(&dst[..n])
}

fn packet_header(dst: &[u8]) -> io::Result<Vec<u8>> {
    let mut header = dst.to_vec();
    header[0] = match dst[0] {
        1 => 0,
        4 => 1,
        3 => 2,
        _ => return Err(invalid()),
    };
    Ok(header)
}
async fn read_frame(
    input: &mut (impl AsyncRead + Unpin),
    expected: &[u8],
    packet: &mut [u8],
) -> io::Result<usize> {
    let kind = input.read_u8().await?;
    let (atyp, n) = match kind {
        0 => (1, 7),
        1 => (4, 19),
        2 => {
            let len = input.read_u8().await? as usize;
            if len != 11 {
                return Err(invalid());
            }
            packet[4] = len as u8;
            (3, len + 4)
        }
        _ => return Err(invalid()),
    };
    packet[..4].copy_from_slice(&[0, 0, 0, atyp]);
    let head = 3 + n;
    let start = if kind == 2 { 5 } else { 4 };
    input.read_exact(&mut packet[start..head]).await?;
    if &packet[3..head] != expected
        && !(expected == crate::probe::OPENAI
            && atyp != 3
            && packet[head - 2..head] == 443u16.to_be_bytes())
    {
        return Err(invalid());
    }
    let size = input.read_u16().await? as usize;
    if !(1..=PAYLOAD).contains(&size) {
        return Err(invalid());
    }
    input.read_exact(&mut packet[head..head + size]).await?;
    Ok(head + size)
}

async fn relay(udp: UdpSocket, upstream: u16, target: Stream) -> io::Result<()> {
    let mut packet = [0; PAYLOAD + HEADER + 1];
    let mut n = timeout(LIMIT, udp.recv(&mut packet)).await??;
    let dst = peer(&packet[..n])?.to_vec();
    let prefix = packet_header(&dst)?;
    let mut stream = timeout(LIMIT, connect(upstream, target, &dst)).await??;
    let (mut input, mut output) = stream.split();
    let send = async {
        let mut frame = Vec::with_capacity(PAYLOAD + HEADER);
        loop {
            if peer(&packet[..n])? != dst {
                return Err(invalid());
            }
            let payload = &packet[3 + dst.len()..n];
            frame.clear();
            frame.extend(&prefix);
            frame.extend((payload.len() as u16).to_be_bytes());
            frame.extend(payload);
            timeout(LIMIT, output.write_all(&frame)).await??;
            n = udp.recv(&mut packet).await?;
        }
    };
    let receive = async {
        let mut reply = [0; PAYLOAD + HEADER];
        loop {
            let size = read_frame(&mut input, &dst, &mut reply).await?;
            if udp.send(&reply[..size]).await? != size {
                return Err(invalid());
            }
        }
    };
    race(send, receive).await
}
async fn serve(mut client: TcpStream, upstream: u16, target: Stream) -> io::Result<()> {
    client.set_nodelay(true)?;
    let socket = timeout(LIMIT, associate(&mut client)).await??;
    race(
        async {
            let _ = client.read_u8().await;
            Ok(())
        },
        relay(socket, upstream, target),
    )
    .await
}

#[cfg(test)]
#[path = "../../../tests/rust/voice_uot.rs"]
mod tests;

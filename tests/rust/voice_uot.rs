use super::*;

#[test]
#[ignore = "requires isolated local proxy fixtures with an echo endpoint"]
fn local_engine_echo() {
    let src = std::env::var("CHATROUTE_FIXTURE_SOURCE").unwrap();
    let id = crate::nodes()
        .into_iter()
        .find(|n| n.name == "Echo" && n.source == src)
        .unwrap()
        .id;
    for mode in ["uot1", "uot2"] {
        let route = crate::Route::start(0, &format!("{mode}-{id}")).expect("fixture core");
        let assoc = Relay::new(route.udp(), Instant::now() + Duration::from_secs(2)).unwrap();
        assoc
            .socket
            .set_read_timeout(Some(Duration::from_secs(3)))
            .unwrap();
        let dst = [1, 192, 0, 2, 1, 13, 150];
        for data in [vec![23; 20], vec![45; 1200], vec![67; 300]] {
            assoc.send(&dst, &data).unwrap();
            let mut buf = [0; 1300];
            let n = assoc.socket.recv(&mut buf).unwrap();
            assert_eq!(&buf[..n], [&[0; 3][..], &dst, &data].concat());
        }
        println!("{src} {mode} 3/3");
    }
}
use crate::probe::{Relay, OPENAI};
use std::{
    io::{Read, Write},
    net::TcpListener as Listener,
    time::Instant,
};

#[test]
fn frame_roundtrip_v1_v2() {
    for mode in [Mode::Uot1, Mode::Uot2] {
        for dst in [
            &[1u8, 192, 0, 2, 1, 13, 150][..],
            &[
                4, 32, 1, 13, 184, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 187,
            ],
            OPENAI,
        ] {
            let listener = Listener::bind((IP, 0)).unwrap();
            let upstream = listener.local_addr().unwrap().port();
            let bridge = Bridge::start(upstream, Stream::new(mode).unwrap()).unwrap();
            let server = thread::spawn(move || {
                let (mut stream, _) = listener.accept().unwrap();
                stream
                    .set_read_timeout(Some(Duration::from_secs(2)))
                    .unwrap();
                let mut greeting = [0; 3];
                stream.read_exact(&mut greeting).unwrap();
                assert_eq!(greeting, [5, 1, 0]);
                stream.write_all(&[5, 0]).unwrap();
                let mut request = [0; 5];
                stream.read_exact(&mut request).unwrap();
                assert_eq!(request[..4], [5, 1, 0, 3]);
                let mut name = vec![0; request[4] as usize];
                stream.read_exact(&mut name).unwrap();
                assert_eq!(
                    name,
                    if mode == Mode::Uot1 {
                        "sp.udp-over-tcp.arpa"
                    } else {
                        "sp.v2.udp-over-tcp.arpa"
                    }
                    .as_bytes()
                );
                let mut port = [0; 2];
                stream.read_exact(&mut port).unwrap();
                assert_eq!(port, 443u16.to_be_bytes());
                stream.write_all(&[5, 0, 0, 1, 127, 0, 0, 1, 0, 0]).unwrap();
                if mode == Mode::Uot2 {
                    let mut first = vec![0; 1 + dst.len()];
                    stream.read_exact(&mut first).unwrap();
                    assert_eq!(first[0], 0);
                    assert_eq!(&first[1..], dst);
                }
                for n in [20, 1200, PAYLOAD] {
                    let mut wire = vec![0; dst.len() + 2 + n];
                    stream.read_exact(&mut wire).unwrap();
                    assert_eq!(
                        wire[0],
                        match dst[0] {
                            1 => 0,
                            4 => 1,
                            _ => 2,
                        }
                    );
                    assert_eq!(&wire[1..dst.len()], &dst[1..]);
                    assert_eq!(&wire[dst.len()..dst.len() + 2], (n as u16).to_be_bytes());
                    stream.write_all(&wire[..1]).unwrap();
                    stream.write_all(&wire[1..]).unwrap();
                }
            });
            let assoc = Relay::new(bridge.port, Instant::now() + Duration::from_secs(2)).unwrap();
            assoc
                .socket
                .set_read_timeout(Some(Duration::from_secs(3)))
                .unwrap();
            for n in [20, 1200, PAYLOAD] {
                let data = vec![42; n];
                assoc.send(dst, &data).unwrap();
                let mut reply = [0; PAYLOAD + HEADER];
                let got = assoc.socket.recv(&mut reply).unwrap();
                assert_eq!(&reply[..got], [&[0; 3][..], dst, &data].concat());
            }
            server.join().unwrap();
            drop(bridge);
        }
    }
}
#[test]
fn reject_mismatched_address_and_fragment() {
    for bad in [
        &[0u8, 0, 1, 1, 192, 0, 2, 1, 1, 187, 9][..],
        &[0, 0, 0, 1, 127, 0, 0, 1, 1, 187, 9],
        &[0, 0, 0, 1, 192, 0, 2, 1, 0, 80, 9],
        &[0, 0, 0, 3, 255],
    ] {
        assert!(peer(bad).is_err());
    }
    let rt = tokio::runtime::Builder::new_current_thread()
        .build()
        .unwrap();
    let dst = [1, 192, 0, 2, 1, 1, 187];
    let mut input = &[0u8, 192, 0, 2, 2, 1, 187, 0, 1, 1][..];
    assert!(rt
        .block_on(read_frame(&mut input, &dst, &mut [0; PAYLOAD + HEADER]))
        .is_err());
}
#[test]
fn association_preflight_never_dials_upstream() {
    let listener = Listener::bind((IP, 0)).unwrap();
    let bridge = Bridge::start(
        listener.local_addr().unwrap().port(),
        Stream::new(Mode::Uot1).unwrap(),
    )
    .unwrap();
    listener.set_nonblocking(true).unwrap();
    let _session = Relay::new(bridge.port, Instant::now() + Duration::from_secs(1)).unwrap();
    drop(bridge);
    assert_eq!(
        listener.accept().unwrap_err().kind(),
        io::ErrorKind::WouldBlock
    );
}

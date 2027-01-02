use super::*;
use std::net::TcpListener;

fn serve(valid: bool) -> (u16, std::thread::JoinHandle<()>) {
    let t = TcpListener::bind(local(0)).unwrap();
    let p = t.local_addr().unwrap().port();
    (
        p,
        std::thread::spawn(move || {
            let (mut s, _) = t.accept().unwrap();
            let mut buf = [0; 256];
            s.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
            s.read_exact(&mut buf[..3]).unwrap();
            assert_eq!(buf[..3], [5, 1, 0]);
            s.write_all(&[5, 0]).unwrap();
            s.read_exact(&mut buf[..10]).unwrap();
            assert_eq!(buf[..4], [5, 3, 0, 1]);
            let relay = UdpSocket::bind(local(0)).unwrap();
            relay
                .set_read_timeout(Some(Duration::from_secs(2)))
                .unwrap();
            let [a, b] = relay.local_addr().unwrap().port().to_be_bytes();
            s.write_all(&[5, 0, 0, 1, 127, 0, 0, 1, a, b]).unwrap();
            for _ in 0..3 {
                let (n, peer) = relay.recv_from(&mut buf).unwrap();
                assert_eq!(n, 30);
                assert_eq!(buf[8..10], 3478u16.to_be_bytes());
                buf[10] = 1;
                buf[13] = 12;
                buf[30..42].copy_from_slice(&[0, 32, 0, 8, 0, 1, 9, 9, 0, 0, 0, 0]);
                if !valid {
                    buf[19] ^= 1
                }
                relay.send_to(&buf[..42], peer).unwrap();
                if valid {
                    break;
                }
            }
        }),
    )
}
#[test]
fn verify_transaction_over_a_local_association() {
    for ok in [true, false] {
        let (p, worker) = serve(ok);
        assert_eq!(probe(p, true, Duration::from_millis(650)).is_some(), ok);
        worker.join().unwrap();
    }
}
#[test]
fn malformed_attribute_is_not_a_reply() {
    let mut body = [0; 32];
    body[..4].copy_from_slice(&[1, 1, 0, 12]);
    body[20..].copy_from_slice(&[0, 32, 0, 8, 0, 1, 1, 1, 0, 0, 0, 0]);
    let request = [0; 20];
    assert!(matches_binding(&body, &request));
    for i in 0..32 {
        assert!(!matches_binding(&body[..i], &request))
    }
    body[23] = 16;
    assert!(!matches_binding(&body, &request));
}

#[cfg(not(feature = "diagnostics"))]
#[test]
fn selective_fallback_only_for_failed_ports() {
    use crate::controller::choose;
    for enabled in 1..=3 {
        for failed in 0..=3 {
            let expected = enabled & failed;
            let result = choose(
                enabled,
                1080,
                false,
                |port, mask, _| match port {
                    1080 => {
                        assert_eq!(mask, enabled);
                        failed & mask
                    }
                    1081 => {
                        assert_eq!(mask, expected);
                        0
                    }
                    _ => unreachable!(),
                },
                || {
                    assert_ne!(expected, 0);
                    Ok(("isolated", 1081))
                },
            );
            assert_eq!(
                result,
                Ok((expected != 0).then_some(("isolated", expected)))
            );
        }
    }
    assert_eq!(
        choose(1, 1080, false, |_, m, _| m, || Ok(((), 1081))),
        Err("probe")
    );
    assert_eq!(
        choose::<()>(2, 1080, false, |_, m, _| m, || Err("missing")),
        Err("missing")
    );
    for blocked in 0..=3 {
        let result = choose(
            3,
            1080,
            true,
            |port, m, _| {
                if port == 1080 {
                    m
                } else {
                    blocked
                }
            },
            || Ok(((), 1081)),
        );
        assert_eq!(result, Ok((blocked != 3).then_some(((), 3 & !blocked))));
    }
    assert_eq!(
        choose::<()>(1, 1080, true, |_, m, _| m, || Err("port")),
        Ok(None)
    );
}

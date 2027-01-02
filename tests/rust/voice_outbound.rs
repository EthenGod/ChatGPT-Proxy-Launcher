use super::*;
#[test]
fn one_outbound_no_inherited_route_or_api() {
    for (family, proxy) in [
        (
            Family::SingBox,
            json!({"type":"socks","tag":"Test","server":"test.invalid","server_port":1000,"password":"dummy"}),
        ),
        (
            Family::Xray,
            json!({"protocol":"vless","tag":"Test","settings":{"vnext":[{"address":"test.invalid","port":1000}]}}),
        ),
        (
            Family::V2ray,
            json!({"protocol":"trojan","tag":"Test","settings":{"servers":[{"address":"test.invalid","port":1000}]}}),
        ),
    ] {
        let mut nodes = vec![];
        let input = json!({"outbounds":[proxy,{"protocol":"freedom"},{"type":"direct"}],"inbounds":[{"listen":"0.0.0.0"}],"api":{}});
        visit_json("test", family, &input, &mut |c| nodes.push(c));
        assert_eq!(nodes.len(), 1);
        let c = nodes.pop().unwrap();
        assert!(c.node.udp && c.node.uot);
        assert!(!serde_json::to_string(&c.node).unwrap().contains("dummy"));
        assert_eq!(c.needs_bridge(Mode::Uot1), family != Family::SingBox);
        let cfg: Value = serde_json::from_slice(&c.config(Mode::Uot1, 8181).unwrap()).unwrap();
        assert_eq!(cfg["inbounds"][0]["listen"], "127.0.0.1");
        assert_eq!(cfg["outbounds"].as_array().unwrap().len(), 1);
        assert_eq!(cfg["outbounds"][0]["tag"], "out");
        assert!(cfg.get("api").is_none());
        if family == Family::SingBox {
            assert_eq!(cfg["outbounds"][0]["udp_over_tcp"]["version"], 1);
            assert_eq!(cfg["route"]["final"], "out");
        } else {
            assert!(cfg["outbounds"][0].get("udp_over_tcp").is_none());
        }
    }
}
#[test]
fn sing_stream_restores_the_service_only_after_the_local_inbound() {
    for proto in ["http", "trojan", "vless", "vmess", "shadowsocks", "anytls"] {
        for (mode, host) in [
            (Mode::Uot1, "sp.udp-over-tcp.arpa"),
            (Mode::Uot2, "sp.v2.udp-over-tcp.arpa"),
        ] {
            let p = json!({"type":proto,"server":"test.invalid","server_port":443,"network":"tcp"});
            let c = parse_one("test", Family::SingBox, &p).unwrap();
            let target = c.bridge_target(mode).unwrap();
            assert_ne!(target.name, host);
            let cfg: Value = serde_json::from_slice(&c.config(mode, 8181).unwrap()).unwrap();
            let rule = &cfg["route"]["rules"][0];
            assert_eq!(rule["domain"][0], target.name);
            assert_eq!(rule["override_address"], host);
            assert_eq!(rule["outbound"], "out");
            assert!(cfg["outbounds"][0].get("udp_over_tcp").is_none());
        }
    }
}
#[test]
fn reject_chains_external_files_and_multiple_servers() {
    let multi = json!({"protocol":"socks","settings":{"servers":[{"address":"test.invalid","port":1000},{"address":"other.invalid","port":2000}]}});
    assert!(parse_one("test", Family::Xray, &multi).is_none());
    for p in [
        json!({"detour":"direct"}),
        json!({"tls":{"certificate_path":"local"}}),
        json!({"plugin":"external"}),
    ] {
        let mut data =
            json!({"tag":"x","type":"shadowsocks","server":"test.invalid","server_port":1234});
        data.as_object_mut()
            .unwrap()
            .extend(p.as_object().unwrap().clone());
        assert!(parse_one("test", Family::SingBox, &data).is_none());
    }
    let udp = json!({"type":"trojan","network":"udp","server":"test.invalid","server_port":1234});
    let c = parse_one("test", Family::SingBox, &udp).unwrap();
    assert!(!c.node.uot);
    assert!(c.config(Mode::Uot2, 8080).is_none());
}

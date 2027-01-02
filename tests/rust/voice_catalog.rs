use super::*;
fn list(text: &str) -> Vec<Candidate> {
    let cfg = decode(text).unwrap();
    let mut out = vec![];
    visit("Test", &cfg, |c| out.push(c));
    out
}
const FIXTURE: &str = r#"
hosts: { test.invalid: alias.invalid }
proxies:
  - {name: "测试 一号", type: ss, server: test.invalid, port: 8443, udp: true, password: fixture-only, cipher: aes-128-gcm}
  - {name: "Test 2", type: anytls, server: any.invalid, port: 443, password: dummy}
  - {name: "No UDP", type: ss, server: nowhere.invalid, port: 443, udp: false}
  - {name: "Chained", type: ss, server: nowhere.invalid, port: 443, dialer-proxy: hidden}
rules: [MATCH,DIRECT]
external-controller: 127.0.0.1:1234
secret: hidden
"#;
#[test]
fn no_credentials_or_global_settings_cross_ui() {
    let mut nodes = list(FIXTURE);
    assert_eq!(nodes.len(), 3);
    let disabled = nodes.pop().unwrap();
    assert!(!disabled.node.udp && disabled.node.uot);
    assert!(disabled.config(Mode::Node, 39102).is_none());
    let label = serde_json::to_string(&nodes[0].node).unwrap();
    for bad in ["password", "fixture-only", "test.invalid", "hidden", "8443"] {
        assert!(!label.contains(bad))
    }
    assert!(nodes[0].node.uot);
    let anytls = nodes.pop().unwrap();
    assert!(anytls.needs_bridge(Mode::Uot1));
    assert!(!anytls.needs_bridge(Mode::Uot2));
    assert!(anytls.config(Mode::Uot1, 39102).is_some());
    let config: Value =
        serde_json::from_slice(&nodes.pop().unwrap().config(Mode::Uot1, 39102).unwrap()).unwrap();
    assert_eq!(config["proxies"].as_array().unwrap().len(), 1);
    assert_eq!(config["proxies"][0]["udp-over-tcp-version"], 1);
    assert_eq!(config["proxies"][0]["password"], "fixture-only");
    assert_eq!(config["hosts"]["test.invalid"], "alias.invalid");
    assert_eq!(config["listeners"][0]["listen"], "127.0.0.1");
    assert_eq!(config["listeners"][0]["proxy"], "out");
    assert_eq!(config["rules"][0], "MATCH,REJECT");
    assert!(config.get("external-controller").is_none() && config.get("secret").is_none());
}
#[test]
fn reject_ambiguous_names_and_stale_selection() {
    let portable = unique_nodes(|push| {
        for c in list(FIXTURE)
            .into_iter()
            .chain(list(&FIXTURE.replace("fixture-only", "other")))
        {
            push(c);
        }
    });
    assert!(portable.is_empty());
    let id = list(FIXTURE)[0].node.id.clone();
    assert_eq!(
        id,
        list(&FIXTURE.replace("fixture-only", "rotated"))[0].node.id
    );
    assert_ne!(id, list(&FIXTURE.replace("8443", "8444"))[0].node.id);
    assert_eq!(list(&FIXTURE.replace("Test 2", "测试 一号")).len(), 1);
    assert_eq!(parse("uot1"), Some((Mode::Uot1, "")));
    assert_eq!(parse("uot2"), Some((Mode::Uot2, "")));
    assert!(parse("node").is_none() && parse("uot1-").is_none());
    assert!(decode("proxies: []\nproxies: []").is_none());
    assert!(decode("x: &x [1]\ny: *x").is_none());
    assert_eq!(
        parse(&format!("uot2-{id}")),
        Some((Mode::Uot2, id.as_str()))
    );
    for bad in [
        format!("uot3-{id}"),
        format!("node-{id}extra"),
        "uot1-test".into(),
        "node-C:\\proxy".into(),
    ] {
        assert!(parse(&bad).is_none())
    }
}

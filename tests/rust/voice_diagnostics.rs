use super::*;
#[test]
fn require_a_complete_443_reply() {
    assert_eq!(reply(&[0, 0, 0, 1, 1, 2, 3, 4, 1, 187, 8]), Some(&[8][..]));
    assert!(reply(&[0, 0, 1, 1, 1, 2, 3, 4, 1, 187, 8]).is_none());
    assert!(reply(&[0, 0, 0, 3, 255]).is_none());
    assert!(reply(&[0, 0, 0, 1, 1, 2, 3, 4, 1, 188, 8]).is_none());
}

#[test]
#[ignore = "explicitly selected local node only; contacts public diagnostics endpoints"]
fn selected_node() {
    let name = std::env::var("CHATROUTE_TEST_NODE").unwrap();
    let source = std::env::var("CHATROUTE_TEST_SOURCE").unwrap();
    let mut nodes = crate::nodes()
        .into_iter()
        .filter(|n| n.name == name && n.source == source);
    let node = nodes.next().expect("selected node missing");
    assert!(nodes.next().is_none());
    let mode = std::env::var("CHATROUTE_TEST_MODE").unwrap();
    // Test the default adapter behind exactly one isolated outbound without
    // changing a running proxy or allowing its global group to select a peer.
    let report = if let Some(version) = mode.strip_prefix("stream-") {
        let core = Route::start(0, &format!("node-{}", node.id)).expect("isolate");
        diagnose(core.udp(), version)
    } else {
        diagnose(0, &format!("{mode}-{}", node.id))
    }
    .expect("probe failed");
    println!("{report:?}");
    assert!(report.tls.is_some() && report.stun.is_some());
}

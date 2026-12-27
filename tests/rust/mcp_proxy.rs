// SPDX-License-Identifier: GPL-3.0-only
use super::*;

const LOCAL: &[u8] = b"[mcp_servers]\nexample = { command = 'demo' }\n";

fn fixture(original: &[u8]) -> PathBuf {
    let home = Path::new(env!("CARGO_MANIFEST_DIR"))
        .parent()
        .unwrap()
        .parent()
        .unwrap()
        .join("work")
        .join(format!("mcp-gui-{}", uuid::Uuid::new_v4()));
    fs::create_dir(&home).unwrap();
    fs::write(home.join("config.toml"), original).unwrap();
    home
}

fn set(home: &Path, local: bool, meetings: bool) {
    let view = status(home).unwrap();
    let path = home.join("config.toml");
    let current = read(&path).unwrap();
    let req = McpSettings {
        local,
        meetings,
        ..view
    };
    let task = prepare(home, &current, &req).unwrap();
    task.commit(&path, &current).unwrap();
    let saved = status(home).unwrap();
    assert_eq!((saved.local, saved.meetings), (local, meetings));
}

#[test]
fn inline_root_preserves_custom_servers_and_round_trips_bom_and_crlf() {
    let original = b"\xef\xbb\xbf# Keep\r\nmcp_servers = { demo = { command = 'node', env_vars = ['https_proxy'] }, own = { command = 'python', env = { No_Proxy = '*' } } }\r\n";
    let home = fixture(original);
    let path = home.join("config.toml");
    set(&home, true, false);
    let current = read(&path).unwrap();
    assert!(current.starts_with(b"\xef\xbb\xbf# ChatGPT Launcher MCP v1 "));
    assert!(current.ends_with(b"\r\n"));
    let doc = parse(&current).unwrap();
    let servers = &doc["mcp_servers"];
    assert_eq!(
        servers["demo"]["env_vars"].as_array().unwrap().len(),
        PROXY.len()
    );
    assert!(servers["own"].get("env_vars").is_none());
    assert_eq!(plan(&home, &current, Target::Local).unwrap().data, current);
    set(&home, false, false);
    assert_eq!(read(&path).unwrap(), original);
}

#[test]
fn unchanged_checks_never_allocate_a_backup_id_or_rewrite_the_input() {
    let input = b"[mcp_servers.demo]\ncommand = 'node'\nenv_vars = ['HTTP_PROXY', 'HTTPS_PROXY', 'ALL_PROXY', 'NO_PROXY', 'NODE_USE_ENV_PROXY']";
    let home = fixture(input);
    let task = plan(&home, input, Target::Local).unwrap();
    assert!(task.backup_id.is_empty());
    assert_eq!(task.data, input);
    let invalid = b"[mcp_servers.demo]\ncommand = 'node'\nenv_vars = [42]";
    assert!(matches!(plan(&home, invalid, Target::Local), Err(INVALID)));
}

#[test]
fn switching_only_local_keeps_the_managed_meetings_entry_without_reloading_the_plugin() {
    let home = fixture(LOCAL);
    // Simulate a formerly valid managed entry after an update moved the plugin.
    // No plugin directory exists. The fixture is only parsed, never executed.
    let body = [
        LOCAL,
        b"[mcp_servers.chatgpt-meetings]\ncommand = 'old.cmd'\n",
    ]
    .concat();
    let id = uuid::Uuid::new_v4().simple().to_string();
    let mark = format!("{MARK}{id} {} {}\n", digest(LOCAL), digest(&body));
    let path = home.join("config.toml");
    fs::write(home.join(format!("config.toml.launcher-{id}.bak")), LOCAL).unwrap();
    fs::write(&path, [mark.as_bytes(), &body].concat()).unwrap();
    set(&home, true, true);
    set(&home, false, true);
    assert_eq!(
        parse(&read(&path).unwrap()).unwrap()["mcp_servers"][MEETINGS]["command"].as_str(),
        Some("old.cmd")
    );
    set(&home, true, false);
    set(&home, false, false);
    assert_eq!(read(&path).unwrap(), LOCAL);
}

#[test]
fn stale_save_and_no_eligible_servers_are_rejected_before_writing() {
    let home = fixture(LOCAL);
    let mut request = status(&home).unwrap();
    request.local = true;
    let newer = b"[mcp_servers.disabled]\ncommand = 'demo'\nenabled = false\n";
    fs::write(home.join("config.toml"), newer).unwrap();
    assert!(matches!(prepare(&home, newer, &request), Err(CHANGED)));
    request.revision = status(&home).unwrap().revision;
    assert!(matches!(prepare(&home, newer, &request), Err(NO_LOCAL)));
    assert_eq!(fs::read_dir(home).unwrap().count(), 1);
}

fn legacy(home: &Path, original: &[u8], saved: &[u8], current: &[u8]) -> Vec<u8> {
    let id = uuid::Uuid::new_v4().simple().to_string();
    let mark = format!("{MARK}{id} {} {}\n", digest(original), digest(saved));
    let bytes = [mark.as_bytes(), current].concat();
    fs::write(
        home.join(format!("config.toml.launcher-{id}.bak")),
        original,
    )
    .unwrap();
    fs::write(home.join("config.toml"), &bytes).unwrap();
    bytes
}

#[test]
fn legacy_update_resets_local_keeps_meetings_and_preserves_the_new_runtime() {
    let original = b"notify = ['old']\n[mcp_servers.node_repl]\ncommand = 'old'\nenv_vars = ['BASE']\n[mcp_servers.node_repl.env]\nVERSION = 'one'\n";
    let home = fixture(original);
    let path = home.join("config.toml");
    let updated = b"notify = ['new']\n[projects.new]\ntrust_level = 'trusted'\n[mcp_servers.node_repl]\ncommand = 'new'\nenv_vars = ['BASE']\n[mcp_servers.node_repl.env]\nVERSION = 'two'\n";
    let meetings = b"\n[mcp_servers.chatgpt-meetings]\ncommand = 'old.cmd'\nenv_vars = [\"HTTPS_PROXY\", \"NO_PROXY\"]\n";
    let saved = [
        merge(&home, original, None, Target::Local)
            .unwrap()
            .as_slice(),
        meetings,
    ]
    .concat();
    let now = [updated.as_slice(), meetings].concat();
    let current = legacy(&home, original, &saved, &now);
    let view = status(&home).unwrap();
    assert_eq!((view.local, view.meetings), (false, true));
    assert_eq!(execute(&home, &["check".into()]), Ok(10));
    assert_eq!(read(&path).unwrap(), current);
    assert_eq!(fs::read_dir(&home).unwrap().count(), 2);
    assert_eq!(
        plan(&home, &current, Target::Restore).unwrap().data,
        updated
    );
    set(&home, true, true);
    let saved_again = read(&path).unwrap();
    assert!(saved_again.ends_with(meetings));
    let receipt = read(&home.join("config.toml.launcher-owner")).unwrap();
    assert!(receipt.starts_with(MARK.as_bytes()) && saved_again.starts_with(&receipt));
    assert_eq!(fs::read_dir(&home).unwrap().count(), 4);
    assert_eq!(execute(&home, &["check".into()]), Ok(0));
    set(&home, true, false);
    set(&home, false, false);
    assert_eq!(read(&path).unwrap(), updated);
    assert_eq!(
        read(&home.join("config.toml.launcher-owner")).unwrap(),
        b"launcher-disabled"
    );
}

#[test]
fn toggling_meetings_never_opts_in_a_new_local_server() {
    let original = b"[mcp_servers.demo]\ncommand = 'trusted'\n";
    let home = fixture(original);
    let path = home.join("config.toml");
    let meetings = b"\n[mcp_servers.chatgpt-meetings]\ncommand = 'old.cmd'\n";
    let new_server = b"\n[mcp_servers.new]\ncommand = 'other'\n";
    let saved = [
        merge(&home, original, None, Target::Local)
            .unwrap()
            .as_slice(),
        meetings,
    ]
    .concat();
    let now = [saved.as_slice(), new_server].concat();
    legacy(&home, original, &saved, &now);
    set(&home, true, false);
    let mut updated = read(&path).unwrap();
    let doc = parse(&updated).unwrap();
    assert!(doc["mcp_servers"]["new"].get("env_vars").is_none());
    assert_eq!(var_count(doc["mcp_servers"].get("demo")), PROXY.len());
    // A second external edit must still admit a scoped restore.
    let extra = b"env_vars = ['LOG_LEVEL']\n# unrelated\n";
    updated.extend_from_slice(extra);
    fs::write(&path, updated).unwrap();
    set(&home, false, false);
    assert_eq!(
        read(&path).unwrap(),
        [original.as_slice(), new_server, extra].concat()
    );
}

#[test]
fn meetings_toggle_does_not_restore_a_user_removed_proxy_name() {
    let original = b"[mcp_servers.demo]\ncommand = 'demo'\nenv_vars = [\"HTTPS_PROXY\"]\n";
    let home = fixture(original);
    let path = home.join("config.toml");
    let mut saved = merge(&home, original, None, Target::Local).unwrap();
    saved.extend_from_slice(b"\n[mcp_servers.chatgpt-meetings]\ncommand = 'old.cmd'\n");
    let edited = std::str::from_utf8(&saved)
        .unwrap()
        .replace("\"HTTPS_PROXY\", ", "");
    legacy(&home, original, &saved, edited.as_bytes());
    set(&home, true, false);
    let mut current = fs::read_to_string(&path).unwrap();
    assert!(!current.contains("HTTPS_PROXY"));
    current.push_str("# new setting\n");
    fs::write(&path, current).unwrap();
    set(&home, false, false);
    assert_eq!(
        fs::read_to_string(&path).unwrap(),
        "[mcp_servers.demo]\ncommand = 'demo'\nenv_vars = []\n# new setting\n"
    );
}

#[test]
fn unrelated_edits_and_custom_variables_survive_restore() {
    let original = "\u{feff}# header\r\n[mcp_servers.demo]\r\ncommand = 'demo'\r\nenv_vars = ['https_proxy'] # keep\r\n";
    let home = fixture(original.as_bytes());
    let path = home.join("config.toml");
    set(&home, true, false);
    let active = fs::read_to_string(&path).unwrap();
    let edit = |s: &str| {
        s.replace("'demo'", "'updated'")
            .replace("['https_proxy'", "['OTHER', 'https_proxy'")
            + "# later\r\n"
    };
    fs::write(&path, edit(&active)).unwrap();
    assert!(status(&home).unwrap().local);
    set(&home, false, false);
    assert_eq!(fs::read_to_string(&path).unwrap(), edit(original));
}

#[test]
fn conflicting_managed_edits_and_unproven_headers_are_read_only() {
    let home = fixture(LOCAL);
    let path = home.join("config.toml");
    set(&home, true, false);
    let active = fs::read_to_string(&path).unwrap();
    for text in [
        active.replace("\"NO_PROXY\"", "\"CUSTOM\""),
        active.replace("\"NO_PROXY\"", "{ name = 'NO_PROXY' }"),
        active.replace("\"NO_PROXY\"", "\"NO_PROXY\", \"NO_PROXY\""),
        active.replace("\"NO_PROXY\"", "\"no_proxy\""),
        format!("{active}{MARK}bad\n"),
    ] {
        fs::write(&path, &text).unwrap();
        assert!(matches!(status(&home), Err(CHANGED)));
        assert_eq!(execute(&home, &["restore".into()]), Err(CHANGED));
        assert_eq!(fs::read_to_string(&path).unwrap(), text);
    }
    let saved = [
        LOCAL,
        b"[mcp_servers.chatgpt-meetings]\ncommand = 'old.cmd'\n",
    ]
    .concat();
    let edited = [
        LOCAL,
        b"[mcp_servers.chatgpt-meetings]\ncommand = 'custom.cmd'\n",
    ]
    .concat();
    let current = legacy(&home, LOCAL, &saved, &edited);
    assert!(matches!(status(&home), Err(CHANGED)));
    assert_eq!(execute(&home, &["restore".into()]), Err(CHANGED));
    assert_eq!(read(&path).unwrap(), current);
}

#[test]
fn rebased_backup_collision_rolls_back_without_replacing_either_file() {
    let home = fixture(LOCAL);
    let path = home.join("config.toml");
    let id = uuid::Uuid::new_v4().simple().to_string();
    let backup = home.join(format!("config.toml.launcher-{id}.bak"));
    fs::write(&backup, b"keep").unwrap();
    let (_, commit) =
        crate::bridge::commit_mcp(&path, &id, LOCAL, b"pending", Some(b"new")).unwrap_err();
    assert_ne!(commit, 3);
    assert_eq!(read(&backup).unwrap(), b"keep");
    assert_eq!(read(&path).unwrap(), LOCAL);
}

#[test]
fn failed_deployment_rolls_back_only_the_pending_mcp_edit() {
    let home = fixture(LOCAL);
    let snapshot: crate::model::Snapshot =
        serde_json::from_str(include_str!("../fixtures/setup-snapshot.json")).unwrap();
    let request = McpSettings {
        local: true,
        ..status(&home).unwrap()
    };
    // Invalid nonempty isolated paths cause the native save to fail before
    // deployment. Do not fall back to the current user's setup paths.
    let report = save(&home, request, snapshot.options, Some(b"{}"));
    assert!(!matches!(
        report.commit,
        Commit::Saved | Commit::RollbackIncomplete
    ));
    assert_eq!(read(&home.join("config.toml")).unwrap(), LOCAL);
    assert_eq!(
        read(&home.join("config.toml.launcher-owner")).unwrap(),
        b"launcher-disabled"
    );
    assert_eq!(
        fs::read_dir(home).unwrap().count(),
        3,
        "expected the original backup and an inactive ownership receipt"
    );
}

#[test]
fn native_write_conflict_preserves_newer_bytes_and_reports_win32_status() {
    let home = fixture(LOCAL);
    let path = home.join("config.toml");
    let (error, commit) =
        crate::bridge::commit_mcp(&path, "", b"wrong snapshot", b"replacement", None).unwrap_err();
    assert_eq!(error, windows_sys::Win32::Foundation::ERROR_RETRY);
    assert_eq!(commit, 0);
    assert_eq!(read(&path).unwrap(), LOCAL);
}

#[test]
fn automatic_repair_preserves_saved_bytes_and_rechecks_the_backup() {
    for (prefix, newline) in [("", "\n"), ("\u{feff}", "\r\n")] {
        let text =
            format!("{prefix}# 保留{newline}[mcp_servers.demo]{newline}command = 'demo'{newline}");
        let original = text.as_bytes();
        let home = fixture(original);
        let saved = plan(&home, original, Target::Local).unwrap();
        let backup = home.join(format!("config.toml.launcher-{}.bak", saved.backup_id));
        fs::write(&backup, original).unwrap();
        let (first, body) = std::str::from_utf8(body_bytes(&saved.data))
            .unwrap()
            .split_once('\n')
            .unwrap();
        let header = first.trim_end_matches('\r').as_bytes();
        let hash = digest(body.as_bytes());
        assert_eq!(
            rebase(&home, original, body.as_bytes(), &hash).unwrap(),
            body_bytes(original)
        );
        let repaired = repair_document(&home, original, header).unwrap();
        assert_eq!(repaired.as_ref(), saved.data);
        let again = repair_document(&home, &repaired, header).unwrap();
        assert!(matches!(again, Cow::Borrowed(_)));
        assert_eq!(again.as_ptr(), repaired.as_ptr());
        for (bad, error) in [
            (b"# mixed\r\n# line\n".as_slice(), CHANGED),
            (b"# lone\r", CHANGED),
            (b"# repeated\r\r\n", CHANGED),
            (b"# invalid \xff", INVALID),
        ] {
            let invalid = [bad, body_bytes(original)].concat();
            assert_eq!(repair_document(&home, &invalid, header), Err(error));
            assert_eq!(rebase(&home, original, &invalid, &hash), Err(error));
        }
        // Nothing is missing, but the final ownership check must reject this edit.
        let edited = std::str::from_utf8(&saved.data)
            .unwrap()
            .replace("HTTP_PROXY", "http_proxy");
        assert_eq!(
            repair_document(&home, edited.as_bytes(), header),
            Err(CHANGED)
        );
        fs::write(&backup, b"# changed").unwrap();
        for input in [original, repaired.as_ref()] {
            assert_eq!(repair_document(&home, input, header), Err(CHANGED));
        }
        assert_eq!(read(&home.join("config.toml")).unwrap(), original);
    }
}

#[test]
fn automatic_repair_preserves_desktop_edits_and_checks_service_identity() {
    let home = fixture(LOCAL);
    set(&home, true, false);
    let bytes = read(&home.join("config.toml")).unwrap();
    let header = bytes.split(|&c| c == b'\n').next().unwrap();
    let reset=b"# new desktop\n[mcp_servers.example]\ncommand='demo'\nenv_vars=['KEEP','HTTP_PROXY']\n[mcp_servers.fresh]\ncommand='other'\n";
    let unchanged = repair_document(&home, &bytes, header).unwrap();
    assert!(matches!(unchanged, Cow::Borrowed(_)));
    assert_eq!(unchanged.as_ptr(), bytes.as_ptr());
    let repaired = repair_document(&home, reset, header).unwrap();
    assert!(matches!(repaired, Cow::Owned(_)));
    let text = std::str::from_utf8(&repaired).unwrap();
    assert!(text.contains("# new desktop") && text.contains("KEEP"));
    let doc = parse(&repaired).unwrap();
    let servers = doc.get("mcp_servers").unwrap();
    assert_eq!(proxy_vars(&servers["example"]).unwrap(), [true; 5]);
    assert!(servers["fresh"].get("env_vars").is_none());
    assert_eq!(repair_document(&home, &repaired, header).unwrap(), repaired);
    assert!(repair_document(
        &home,
        b"[mcp_servers.example]\ncommand='replaced'\n",
        header
    )
    .is_err());
    assert!(repair_document(&home, b"invalid [", header).is_err());
    assert!(repair_document(&home, reset, b"bad header").is_err());
    assert!(same_tool(
        "node_repl",
        &parse(
            br"[m]
command='C:\Program Files\WindowsApps\OpenAI.Codex_1.0.0.0_x64__2p2nqsd0c76g0\app\node.exe'
"
        )
        .unwrap()["m"],
        &parse(
            br"[m]
command='C:\Program Files\WindowsApps\OpenAI.Codex_1.1.0.0_x64__2p2nqsd0c76g0\app\node.exe'
"
        )
        .unwrap()["m"]
    ));
}

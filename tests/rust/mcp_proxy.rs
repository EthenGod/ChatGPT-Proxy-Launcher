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
    crate::bridge::commit_mcp(&path, &task.backup_id, &current, &task.data).unwrap();
    let saved = status(home).unwrap();
    assert_eq!((saved.local, saved.meetings), (local, meetings));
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
        fs::read_dir(home).unwrap().count(),
        2,
        "expected the original backup"
    );
}

#[test]
fn native_write_conflict_preserves_newer_bytes_and_reports_win32_status() {
    let home = fixture(LOCAL);
    let path = home.join("config.toml");
    let (error, commit) =
        crate::bridge::commit_mcp(&path, "", b"wrong snapshot", b"replacement").unwrap_err();
    assert_eq!(error, windows_sys::Win32::Foundation::ERROR_RETRY);
    assert_eq!(commit, 0);
    assert_eq!(read(&path).unwrap(), LOCAL);
}

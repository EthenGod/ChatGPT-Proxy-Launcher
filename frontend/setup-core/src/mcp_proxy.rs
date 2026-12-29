// SPDX-License-Identifier: GPL-3.0-only
//! Setup saves and explicit management commands. The offline repair path only shares the document parser.
#[cfg(test)]
#[path = "../../../tests/rust/mcp_proxy.rs"]
mod tests;

use crate::model::{BridgeError, Commit, McpSettings, Options, SaveResult};
include!("mcp_document.rs");
#[cfg(test)]
include!("mcp_repair.rs");

struct Plan {
    data: Vec<u8>,
    backup_id: String,
    rebased: Option<Vec<u8>>,
}
impl Plan {
    fn without_backup(data: Vec<u8>) -> Self {
        Self {
            data,
            backup_id: String::new(),
            rebased: None,
        }
    }
    fn commit(&self, path: &Path, before: &[u8]) -> std::result::Result<(), (u32, u32)> {
        crate::bridge::commit_mcp(
            path,
            &self.backup_id,
            before,
            &self.data,
            self.rebased.as_deref(),
        )
    }
}
// Only changes owned by this setup count as enabled. Never adopt an existing
// user entry or infer ownership from the presence of proxy environment names.
fn settings(base: &Baseline<'_>, current: &[u8]) -> Result<McpSettings> {
    let doc = parse(current)?;
    let mut view = McpSettings {
        revision: digest(current),
        ..Default::default()
    };
    if base.id.is_some() {
        let original = parse(&base.original)?;
        let old = original.get("mcp_servers");
        let Some(servers) = doc.get("mcp_servers") else {
            return if base.rebased { Ok(view) } else { Err(CHANGED) };
        };
        let servers = servers.as_table_like().ok_or(CHANGED)?;
        view.meetings =
            servers.contains_key(MEETINGS) && old.and_then(|t| t.get(MEETINGS)).is_none();
        // The clean baseline excludes exactly the verified additions.
        view.local = added_local(old, servers);
    }
    Ok(view)
}

pub fn status(home: &Path) -> Result<McpSettings> {
    let current = read(&home.join("config.toml"))?;
    settings(&baseline(home, &current)?, &current)
}

fn plan(home: &Path, current: &[u8], target: Target) -> Result<Plan> {
    let Baseline {
        original,
        id,
        rebased,
    } = baseline(home, current)?;
    if matches!(
        target,
        Target::Restore
            | Target::Gui {
                local: false,
                meetings: false
            }
    ) {
        if id.is_none() {
            return Err(CHANGED);
        }
        return Ok(Plan::without_backup(original.into_owned()));
    }
    let mut data = merge(home, &original, id.as_ref().map(|_| current), target)?;
    if data.as_slice() == original.as_ref() {
        return Ok(Plan::without_backup(data));
    }
    let body = body_bytes(&data);
    if rebased && current.splitn(2, |c| *c == b'\n').nth(1) == Some(body) {
        return Ok(Plan::without_backup(current.to_vec()));
    }
    let save = id.is_none() || rebased;
    let id = id
        .filter(|_| !rebased)
        .unwrap_or_else(|| uuid::Uuid::new_v4().simple().to_string());
    let newline = if body.windows(2).any(|w| w == b"\r\n") {
        "\r\n"
    } else {
        "\n"
    };
    let mark = format!("{MARK}{id} {} {}{newline}", digest(&original), digest(body));
    data = [&data[..data.len() - body.len()], mark.as_bytes(), body].concat();
    if data.len() > LIMIT {
        return Err(INVALID);
    }
    Ok(Plan {
        data,
        backup_id: if save { id } else { String::new() },
        rebased: rebased.then(|| original.into_owned()),
    })
}

fn prepare(home: &Path, current: &[u8], requested: &McpSettings) -> Result<Plan> {
    if requested.revision != digest(current) {
        return Err(CHANGED);
    }
    plan(
        home,
        current,
        Target::Gui {
            local: requested.local,
            meetings: requested.meetings,
        },
    )
}

fn failure(error: i32) -> SaveResult {
    let message = match error {
        PLUGIN => "ui.mcp.plugin",
        NO_LOCAL => "ui.mcp.none",
        CHANGED => "ui.mcp.changed",
        _ => "ui.mcp.unavailable",
    };
    SaveResult {
        message: message.into(),
        ..SaveResult::unavailable(0, BridgeError::native(0))
    }
}

// Run inside the existing native FIFO. Commit before the normal save can
// request a restart, and revert only if our exact bytes are still present.
pub fn save(
    home: &Path,
    requested: McpSettings,
    options: Options,
    paths: Option<&[u8]>,
) -> SaveResult {
    if (!options.proxy && (requested.local || requested.meetings))
        || (requested.meetings && options.protocol != "http")
    {
        return failure(PLUGIN);
    }
    let path = home.join("config.toml");
    let Ok(before) = read(&path) else {
        return failure(IO);
    };
    let task = match prepare(home, &before, &requested) {
        Ok(task) => task,
        Err(code) => return failure(code),
    };
    if task.data == before {
        return crate::bridge::save(options, paths);
    }
    if let Err((code, commit)) = task.commit(&path, &before) {
        let mut report = SaveResult::unavailable(commit, BridgeError::native(code));
        report.message = if matches!(report.commit, Commit::RollbackIncomplete) {
            "ui.mcp.rollback"
        } else if code == windows_sys::Win32::Foundation::ERROR_RETRY {
            "ui.mcp.changed"
        } else {
            "ui.mcp.unavailable"
        }
        .into();
        return report;
    }
    let handles_restart = options.proxy && options.codex_env;
    let mut report = crate::bridge::save(options, paths);
    if matches!(report.commit, Commit::Saved) {
        if !handles_restart {
            report.tasks.push("restart".into());
        }
    } else if let Err((code, _)) = crate::bridge::commit_mcp(&path, "", &task.data, &before, None) {
        report.commit = Commit::RollbackIncomplete;
        report.message = "ui.mcp.rollback".into();
        report.native_error = code;
    }
    report
}

pub fn execute(home: &Path, args: &[String]) -> Result<i32> {
    let (action, meet) = match args {
        [op] if matches!(op.as_str(), "enable" | "check" | "restore") => (op.as_str(), false),
        [op, flag] if matches!(op.as_str(), "enable" | "check") && flag == "--meetings" => {
            (op.as_str(), true)
        }
        _ => return Err(20),
    };
    let path = home.join("config.toml");
    let current = read(&path)?;
    let target = if action == "restore" {
        Target::Restore
    } else if meet {
        Target::WithMeetings
    } else {
        Target::Local
    };
    let task = plan(home, &current, target)?;
    if task.data == current {
        return Ok(0);
    }
    if action == "check" {
        return Ok(10);
    }
    task.commit(&path, &current).map_err(|_| IO)?;
    Ok(0)
}

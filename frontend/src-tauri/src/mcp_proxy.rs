// SPDX-License-Identifier: GPL-3.0-only
//! Only explicit setup changes write config.toml. Never used by the launcher.
#[cfg(test)]
#[path = "../../../tests/rust/mcp_proxy.rs"]
mod tests;

use crate::model::{BridgeError, Commit, McpSettings, Options, SaveResult};
use sha2::{Digest, Sha256};
use std::borrow::Cow;
use std::fs::{self, OpenOptions};
use std::io::Read;
use std::os::windows::fs::{MetadataExt, OpenOptionsExt};
use std::path::{Path, PathBuf};
use toml_edit::{value, Array, Document, Item, Table};

const LIMIT: usize = 1024 * 1024;
const MARK: &str = "# ChatGPT Launcher MCP v1 ";
const PROXY: [&str; 5] = [
    "HTTP_PROXY",
    "HTTPS_PROXY",
    "ALL_PROXY",
    "NO_PROXY",
    "NODE_USE_ENV_PROXY",
];
const MEETINGS: &str = "chatgpt-meetings";
const INVALID: i32 = 22;
const CHANGED: i32 = 21;
const PLUGIN: i32 = 23;
const NO_LOCAL: i32 = 24;
const IO: i32 = 50;
type Result<T> = std::result::Result<T, i32>;

fn digest(data: &[u8]) -> String {
    use std::fmt::Write;
    let mut hex = String::with_capacity(64);
    for byte in Sha256::digest(data) {
        let _ = write!(hex, "{byte:02x}");
    }
    hex
}

fn plain(path: &Path) -> Result<()> {
    if !path.is_absolute() {
        return Err(IO);
    }
    for p in path.ancestors().take_while(|p| p.parent().is_some()) {
        if fs::symlink_metadata(p).map_err(|_| IO)?.file_attributes() & 0x400 != 0 {
            return Err(IO);
        }
    }
    Ok(())
}

fn read(path: &Path) -> Result<Vec<u8>> {
    plain(path)?;
    let file = OpenOptions::new()
        .read(true)
        .custom_flags(0x00200000)
        .open(path)
        .map_err(|_| IO)?;
    let meta = file.metadata().map_err(|_| IO)?;
    if !meta.is_file() || meta.file_attributes() & 0x400 != 0 || meta.len() > LIMIT as u64 {
        return Err(IO);
    }
    let mut bytes = Vec::with_capacity(meta.len() as usize);
    file.take((LIMIT + 1) as u64)
        .read_to_end(&mut bytes)
        .map_err(|_| IO)?;
    if bytes.len() > LIMIT {
        return Err(IO);
    }
    Ok(bytes)
}

fn plugin_home(home: &Path) -> Result<PathBuf> {
    let family = home.join(r"plugins\cache\openai-curated-remote\chatgpt-meetings");
    plain(&family).map_err(|_| PLUGIN)?;
    let mut found = None;
    for entry in fs::read_dir(family).map_err(|_| PLUGIN)? {
        let path = entry.map_err(|_| PLUGIN)?.path();
        if !path.join(".mcp.json").is_file() {
            continue;
        }
        let version = path.file_name().and_then(|v| v.to_str()).ok_or(PLUGIN)?;
        if !version
            .split('.')
            .all(|part| !part.is_empty() && part.bytes().all(|c| c.is_ascii_digit()))
            || found.is_some()
        {
            return Err(PLUGIN);
        }
        found = Some(path);
    }
    found.ok_or(PLUGIN)
}

// Do not edit the installed package or execute commands read from its manifest.
// Only recognize the supported Windows launcher and its fixed production arguments.
fn meetings(home: &Path) -> Result<Table> {
    let root = plugin_home(home)?;
    let integrity: serde_json::Value =
        serde_json::from_slice(&read(&root.join("integrity.json")).map_err(|_| PLUGIN)?)
            .map_err(|_| PLUGIN)?;
    let files = integrity["files"].as_array().ok_or(PLUGIN)?;
    let checked = |name: &str| -> Result<Vec<u8>> {
        let bytes = read(&root.join(name)).map_err(|_| PLUGIN)?;
        let mut entries = files.iter().filter(|f| f["path"] == name);
        let entry = entries.next().ok_or(PLUGIN)?;
        if entries.next().is_some() || entry["sha256"] != digest(&bytes) {
            return Err(PLUGIN);
        }
        Ok(bytes)
    };
    let manifest: serde_json::Value =
        serde_json::from_slice(&checked(".codex-plugin/plugin.json")?).map_err(|_| PLUGIN)?;
    if manifest["name"] != MEETINGS
        || manifest["mcpServers"] != "./.mcp.json"
        || manifest["version"].as_str() != root.file_name().and_then(|x| x.to_str())
    {
        return Err(PLUGIN);
    }
    for file in [
        "scripts/launch_meetings_mcp.cmd",
        "scripts/start_bundled_meetings_mcp.mjs",
        "scripts/start_meetings_mcp.mjs",
        "scripts/meetings_mcp_entrypoint.py",
        "scripts/meetings_api_client_transport.py",
    ] {
        checked(file)?;
    }
    let decl: serde_json::Value =
        serde_json::from_slice(&checked(".mcp.json")?).map_err(|_| PLUGIN)?;
    let server = &decl["mcpServers"][MEETINGS];
    if server["command"] != "./scripts/launch_meetings_mcp"
        || server["cwd"] != "."
        || server["args"]
            != serde_json::json!([
                "./scripts/start_bundled_meetings_mcp.mjs",
                "--profile",
                "production"
            ])
        || server.as_object().ok_or(PLUGIN)?.keys().any(|k| {
            !matches!(
                k.as_str(),
                "title"
                    | "description"
                    | "command"
                    | "args"
                    | "cwd"
                    | "startup_timeout_sec"
                    | "env_vars"
            )
        })
    {
        return Err(PLUGIN);
    }
    let root = root.to_str().ok_or(PLUGIN)?;
    if root.contains(['%', '!', '"', '\r', '\n', '&', '|', '^', '<', '>']) {
        return Err(PLUGIN);
    }
    let mut table = Table::new();
    table["command"] = value(format!(r"{root}\scripts\launch_meetings_mcp.cmd"));
    table["cwd"] = value(root);
    table["args"] = value(Array::from_iter([
        "./scripts/start_bundled_meetings_mcp.mjs",
        "--profile",
        "production",
    ]));
    table["startup_timeout_sec"] = value(
        server["startup_timeout_sec"]
            .as_i64()
            .filter(|n| (1..=120).contains(n))
            .ok_or(PLUGIN)?,
    );
    let mut vars = Array::new();
    for v in server["env_vars"].as_array().ok_or(PLUGIN)? {
        let name = v.as_str().ok_or(PLUGIN)?;
        if !matches!(
            name,
            "CHATGPT_MEETINGS_APPLICATIONS_ROOTS"
                | "CHATGPT_MEETINGS_NODE_PATH"
                | "CHATGPT_MEETINGS_NATIVE_ALLOW_UNSIGNED"
                | "CODEX_BROWSER_USE_NODE_PATH"
                | "CODEX_CA_CERTIFICATE"
                | "CODEX_CLI_PATH"
                | "CODEX_ELECTRON_RESOURCES_PATH"
                | "CODEX_HOME"
                | "CODEX_MCP_NODE_PATH"
                | "SSL_CERT_FILE"
                | "XDG_CACHE_HOME"
        ) {
            return Err(PLUGIN);
        }
        vars.push(name);
    }
    // The Meetings HTTP pool only accepts an HTTP CONNECT endpoint for HTTPS.
    vars.push("HTTPS_PROXY");
    vars.push("NO_PROXY");
    table["env_vars"] = value(vars);
    Ok(table)
}

fn missing_vars(item: &Item) -> Result<[bool; PROXY.len()]> {
    let skip = [false; PROXY.len()];
    let Some(server) = item.as_table_like() else {
        return Ok(skip);
    };
    if !server
        .get("command")
        .and_then(Item::as_str)
        .is_some_and(|cmd| !cmd.is_empty())
        || server.contains_key("url")
        || server.contains_key("environment_id")
        || server.get("enabled").and_then(Item::as_bool) == Some(false)
    {
        return Ok(skip);
    }
    if let Some(env) = server.get("env") {
        if env
            .as_table_like()
            .ok_or(INVALID)?
            .iter()
            .any(|(key, _)| PROXY.iter().any(|k| key.eq_ignore_ascii_case(k)))
        {
            return Ok(skip); // An explicitly configured per-server proxy takes precedence.
        }
    }
    let mut missing = [true; PROXY.len()];
    if let Some(vars) = server.get("env_vars") {
        for v in vars.as_array().ok_or(INVALID)? {
            let name = v
                .as_str()
                .or_else(|| v.as_inline_table()?.get("name")?.as_str())
                .ok_or(INVALID)?;
            if let Some(i) = PROXY.iter().position(|key| name.eq_ignore_ascii_case(key)) {
                missing[i] = false;
            }
        }
    }
    Ok(missing)
}

enum Target {
    Restore,
    Local,
    WithMeetings,
    Gui { local: bool, meetings: bool },
}

fn parse(bytes: &[u8]) -> Result<Document<&str>> {
    let text = std::str::from_utf8(bytes)
        .map_err(|_| INVALID)?
        .trim_start_matches('\u{feff}');
    Document::parse(text).map_err(|_| INVALID)
}

fn merge(home: &Path, input: &[u8], managed: Option<&[u8]>, target: Target) -> Result<Vec<u8>> {
    let utf = std::str::from_utf8(input).map_err(|_| INVALID)?;
    let text = utf.strip_prefix('\u{feff}').unwrap_or(utf);
    let crlf = text.contains("\r\n");
    let normal = if crlf {
        Cow::Owned(text.replace("\r\n", "\n"))
    } else {
        Cow::Borrowed(text)
    };
    let doc = Document::parse(normal.as_ref()).map_err(|_| INVALID)?;
    // An unrelated toggle must not refresh a versioned command or depend on
    // plugin availability. Only carry forward an entry absent from the backup
    // and covered by the verified managed-file digest.
    let user_entry = doc
        .get("mcp_servers")
        .and_then(|s| s.get(MEETINGS))
        .is_some();
    let existing =
        if !user_entry && matches!(target, Target::Local | Target::Gui { meetings: true, .. }) {
            managed
                .map(parse)
                .transpose()?
                .filter(|d| d.get("mcp_servers").and_then(|s| s.get(MEETINGS)).is_some())
                .and_then(|d| {
                    d.into_mut()
                        .get_mut("mcp_servers")?
                        .as_table_like_mut()?
                        .remove(MEETINGS)
                })
        } else {
            None
        };
    let install = existing.is_none()
        && matches!(
            target,
            Target::WithMeetings | Target::Gui { meetings: true, .. }
        );
    if install {
        if user_entry {
            return Err(PLUGIN);
        }
        if let Some(plugins) = doc.get("plugins").and_then(Item::as_table_like) {
            for (name, policy) in plugins.iter() {
                if name.split('@').next() == Some(MEETINGS)
                    && (policy.get("enabled").and_then(Item::as_bool) == Some(false)
                        || policy.get("mcp_servers").is_some())
                {
                    return Err(PLUGIN);
                }
            }
        }
    }
    // Keep a read-only parse until a change is necessary. A check of a fully
    // configured file should never need to render or reparse the document.
    let mut additions = Vec::new();
    if let Some(servers) = doc.get("mcp_servers") {
        let servers = servers.as_table_like().ok_or(INVALID)?;
        if !matches!(target, Target::Gui { local: false, .. }) {
            for (name, server) in servers.iter().filter(|(name, _)| *name != MEETINGS) {
                let missing = missing_vars(server)?;
                if missing.contains(&true) {
                    additions.push((name.to_owned(), missing));
                }
            }
        }
    }
    if additions.is_empty() {
        if matches!(target, Target::Gui { local: true, .. }) {
            return Err(NO_LOCAL);
        }
        if existing.is_none() && !install {
            return Ok(input.to_vec());
        }
    }
    let mut doc = doc.into_mut();
    if doc.to_string().trim_end_matches('\n') != normal.trim_end_matches('\n') {
        return Err(INVALID);
    }
    if !doc.contains_key("mcp_servers") {
        doc["mcp_servers"] = Item::Table(Table::new());
    }
    let servers = doc["mcp_servers"].as_table_like_mut().ok_or(INVALID)?;
    for (name, missing) in additions {
        let server = servers
            .get_mut(&name)
            .and_then(Item::as_table_like_mut)
            .ok_or(INVALID)?;
        if !server.contains_key("env_vars") {
            server.insert("env_vars", value(Array::new()));
        }
        let vars = server
            .get_mut("env_vars")
            .and_then(Item::as_array_mut)
            .ok_or(INVALID)?;
        for (key, add) in PROXY.into_iter().zip(missing) {
            if add {
                vars.push(key);
            }
        }
    }
    if let Some(entry) = existing {
        servers.insert(MEETINGS, entry);
    } else if install {
        servers.insert(MEETINGS, Item::Table(meetings(home)?));
    }
    let out = doc.to_string();
    Document::parse(&out).map_err(|_| INVALID)?;
    let out = if crlf { out.replace('\n', "\r\n") } else { out };
    if utf.len() == text.len() {
        return Ok(out.into_bytes());
    }
    Ok(format!("\u{feff}{out}").into_bytes())
}

struct Plan {
    data: Vec<u8>,
    backup_id: String,
}
struct Baseline<'a> {
    original: Cow<'a, [u8]>,
    id: Option<String>,
}
fn baseline<'a>(home: &Path, current: &'a [u8]) -> Result<Baseline<'a>> {
    let text = std::str::from_utf8(current).map_err(|_| INVALID)?;
    let header = text
        .trim_start_matches('\u{feff}')
        .lines()
        .next()
        .unwrap_or_default()
        .strip_prefix(MARK);
    if let Some(h) = header {
        let mut parts = h.split_whitespace();
        let id = parts.next().ok_or(CHANGED)?;
        let hash = parts.next().ok_or(CHANGED)?;
        let body = current.splitn(2, |c| *c == b'\n').nth(1).ok_or(CHANGED)?;
        if id.len() != 32
            || !id.bytes().all(|b| b.is_ascii_hexdigit())
            || Some(digest(body).as_str()) != parts.next()
            || parts.next().is_some()
        {
            return Err(CHANGED);
        }
        let original =
            read(&home.join(format!("config.toml.launcher-{id}.bak"))).map_err(|_| CHANGED)?;
        if digest(&original) != hash {
            return Err(CHANGED);
        }
        Ok(Baseline {
            original: Cow::Owned(original),
            id: Some(id.to_owned()),
        })
    } else {
        if text.contains(MARK) {
            return Err(CHANGED);
        }
        Ok(Baseline {
            original: Cow::Borrowed(current),
            id: None,
        })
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
        let servers = doc
            .get("mcp_servers")
            .and_then(Item::as_table_like)
            .ok_or(CHANGED)?;
        view.meetings =
            servers.contains_key(MEETINGS) && old.and_then(|t| t.get(MEETINGS)).is_none();
        // The only local edit we make is appending variables. Both files have
        // verified digests, so compare counts without serializing each array.
        let count = |s: &Item| {
            s.get("env_vars")
                .and_then(Item::as_array)
                .map_or(0, Array::len)
        };
        view.local = servers.iter().any(|(name, server)| {
            name != MEETINGS && count(server) > old.and_then(|t| t.get(name)).map_or(0, count)
        });
    }
    Ok(view)
}

pub fn status(home: &Path) -> Result<McpSettings> {
    let current = read(&home.join("config.toml"))?;
    settings(&baseline(home, &current)?, &current)
}

fn plan(home: &Path, current: &[u8], target: Target) -> Result<Plan> {
    let Baseline { original, id } = baseline(home, current)?;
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
        return Ok(Plan {
            data: original.into_owned(),
            backup_id: String::new(),
        });
    }
    let mut data = merge(home, &original, id.as_ref().map(|_| current), target)?;
    if data.as_slice() == original.as_ref() {
        return Ok(Plan {
            data,
            backup_id: String::new(),
        });
    }
    let save = id.is_none();
    let id = id.unwrap_or_else(|| uuid::Uuid::new_v4().simple().to_string());
    let body = data.strip_prefix(b"\xef\xbb\xbf").unwrap_or(&data);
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
    if let Err((code, commit)) =
        crate::bridge::commit_mcp(&path, &task.backup_id, &before, &task.data)
    {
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
    } else if let Err((code, _)) = crate::bridge::commit_mcp(&path, "", &task.data, &before) {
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
    crate::bridge::commit_mcp(&path, &task.backup_id, &current, &task.data).map_err(|_| IO)?;
    Ok(0)
}

// SPDX-License-Identifier: GPL-3.0-only
use sha2::{Digest, Sha256};
use std::borrow::Cow;
use std::fs::{self, OpenOptions};
use std::io::Read;
use std::os::windows::fs::{MetadataExt, OpenOptionsExt};
use std::path::{Path, PathBuf};
use toml_edit::{value, Array, Document, Item, Table, Value};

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

fn variable(v: &Value) -> Result<&str> {
    v.as_str()
        .or_else(|| v.as_inline_table()?.get("name")?.as_str())
        .ok_or(INVALID)
}

fn proxy_vars(server: &Item) -> Result<[bool; PROXY.len()]> {
    let mut present = [false; PROXY.len()];
    if let Some(vars) = server.get("env_vars") {
        for v in vars.as_array().ok_or(INVALID)? {
            let name = variable(v)?;
            if let Some(i) = PROXY.iter().position(|key| name.eq_ignore_ascii_case(key)) {
                present[i] = true;
            }
        }
    }
    Ok(present)
}

// On a Meetings-only change, carry exactly the previously added names.
// A longer array can also mean the user added an unrelated variable.
fn added_vars(base: &Item, active: &Item) -> Result<[bool; PROXY.len()]> {
    let before = proxy_vars(base)?;
    let now = proxy_vars(active)?;
    Ok(std::array::from_fn(|i| now[i] && !before[i]))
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
    Ok(proxy_vars(item)?.map(|present| !present))
}

#[derive(Clone, Copy)]
enum Local {
    Off,
    All,
    Existing,
}

#[derive(Clone, Copy)]
enum Target {
    Restore,
    Local,
    WithMeetings,
    Gui { local: bool, meetings: bool },
    // Reconstruct an old v1 write without installing or looking up a plugin.
    Replay { local: Local, meetings: bool },
}

fn parse(bytes: &[u8]) -> Result<Document<&str>> {
    let text = std::str::from_utf8(bytes)
        .map_err(|_| INVALID)?
        .trim_start_matches('\u{feff}');
    Document::parse(text).map_err(|_| INVALID)
}

fn render(doc: &toml_edit::DocumentMut, input: &[u8], crlf: bool) -> Result<Vec<u8>> {
    let out = doc.to_string();
    Document::parse(&out).map_err(|_| INVALID)?;
    let out = if crlf { out.replace('\n', "\r\n") } else { out };
    let bytes = if input.starts_with(b"\xef\xbb\xbf") {
        format!("\u{feff}{out}").into_bytes()
    } else {
        out.into_bytes()
    };
    if bytes.len() > LIMIT {
        return Err(INVALID);
    }
    Ok(bytes)
}

fn var_count(server: Option<&Item>) -> usize {
    server
        .and_then(|s| s.get("env_vars"))
        .and_then(Item::as_array)
        .map_or(0, Array::len)
}

fn added_local(old: Option<&Item>, servers: &dyn toml_edit::TableLike) -> bool {
    // Both inputs here have already been verified. They differ only by
    // launcher additions. Never use lengths alone to replay an external edit.
    servers.iter().any(|(name, server)| {
        name != MEETINGS && var_count(Some(server)) > var_count(old.and_then(|t| t.get(name)))
    })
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
    let old = doc.get("mcp_servers");
    let user_entry = old.and_then(|s| s.get(MEETINGS)).is_some();
    let mut prior = managed.map(parse).transpose()?.map(Document::into_mut);
    let prior_servers = prior
        .as_mut()
        .and_then(|d| d.get_mut("mcp_servers"))
        .and_then(Item::as_table_like_mut);
    // Only a deliberate local enable may grant proxy variables to new tools.
    let scope = match target {
        Target::Gui { local: false, .. } => Local::Off,
        Target::Gui { local: true, .. }
            if prior_servers
                .as_deref()
                .is_some_and(|s| added_local(old, s)) =>
        {
            Local::Existing
        }
        Target::Replay { local, .. } => local,
        _ => Local::All,
    };
    let existing = if !user_entry
        && matches!(
            target,
            Target::Local
                | Target::Gui { meetings: true, .. }
                | Target::Replay { meetings: true, .. }
        ) {
        prior_servers.and_then(|s| s.remove(MEETINGS))
    } else {
        None
    };
    if matches!(target, Target::Replay { meetings: true, .. }) && existing.is_none() {
        return Err(CHANGED);
    }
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
    if let Some(servers) = old {
        let servers = servers.as_table_like().ok_or(INVALID)?;
        if !matches!(scope, Local::Off) {
            let active = prior.as_ref().and_then(|d| d.get("mcp_servers"));
            for (name, server) in servers.iter().filter(|(name, _)| *name != MEETINGS) {
                let missing = if matches!(scope, Local::Existing) {
                    let Some(prior) = active.and_then(|t| t.get(name)) else {
                        continue;
                    };
                    added_vars(server, prior)?
                } else {
                    missing_vars(server)?
                };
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
    if let Some(mut entry) = existing {
        if let Some(table) = entry.as_table_mut() {
            // A table's absolute position in an updated document is not its
            // original insertion position relative to the old server list.
            table.set_position(None);
        }
        servers.insert(MEETINGS, entry);
    } else if install {
        servers.insert(MEETINGS, Item::Table(meetings(home)?));
    }
    render(&doc, input, crlf)
}

struct Baseline<'a> {
    original: Cow<'a, [u8]>,
    id: Option<String>,
    rebased: bool,
}

fn body_bytes(data: &[u8]) -> &[u8] {
    data.strip_prefix(b"\xef\xbb\xbf").unwrap_or(data)
}

// A v1 marker records the whole saved body, not the switches. Replay only
// launcher edits to the verified backup. An entry copied from
// today's file is untrusted until the entire reconstructed body matches.
fn saved_body(home: &Path, original: &[u8], body: &[u8], hash: &str) -> Result<Vec<u8>> {
    for (local, meetings) in [
        (Local::All, false),
        (Local::All, true),
        (Local::Off, true),
        (Local::Existing, false),
        (Local::Existing, true),
    ] {
        let target = Target::Replay { local, meetings };
        let prior = (meetings || matches!(local, Local::Existing)).then_some(body);
        let Ok(candidate) = merge(home, original, prior, target) else {
            continue;
        };
        if candidate != original && digest(body_bytes(&candidate)) == hash {
            return Ok(candidate);
        }
    }
    Err(CHANGED)
}

// Only plain strings appended by merge belong to us. A complete reset (for
// example a refreshed node_repl) means off. Partial edits, duplicates and
// user-defined mappings with the same name are ambiguous and must not be lost.
fn remove_local(old: &Item, saved: &Item, current: &mut Item) -> Result<()> {
    let owned = added_vars(old, saved)?;
    if !owned.contains(&true) {
        return Ok(());
    }
    let server = current.as_table_like_mut().ok_or(CHANGED)?;
    let Some(vars) = server.get_mut("env_vars") else {
        return Ok(());
    };
    let vars = vars.as_array_mut().ok_or(CHANGED)?;
    let mut indices = Vec::new();
    let mut expected = PROXY
        .into_iter()
        .zip(owned)
        .filter_map(|(k, added)| added.then_some(k));
    for (idx, v) in vars.iter().enumerate() {
        let name = variable(v)?;
        if PROXY
            .iter()
            .zip(owned)
            .any(|(k, added)| added && name.eq_ignore_ascii_case(k))
        {
            if v.as_str().is_none() || expected.next() != v.as_str() {
                return Err(CHANGED);
            }
            indices.push(idx);
        }
    }
    if indices.is_empty() {
        return Ok(());
    }
    if expected.next().is_some() {
        return Err(CHANGED);
    }
    for idx in indices.into_iter().rev() {
        vars.remove(idx);
    }
    if vars.is_empty() && old.get("env_vars").is_none() {
        server.remove("env_vars");
    }
    Ok(())
}

// Edits must preserve the current document. Reject mixed line endings before
// parsing and keep the LF input borrowed.
fn editable_document(text: &str) -> Result<(toml_edit::DocumentMut, bool)> {
    let crlf = text.contains('\r');
    let normal = if crlf {
        let mut lf = String::with_capacity(text.len());
        for line in text.split_inclusive('\n') {
            if let Some(line) = line.strip_suffix('\n') {
                lf.push_str(line.strip_suffix('\r').ok_or(CHANGED)?);
                lf.push('\n');
            } else {
                lf.push_str(line);
            }
        }
        if lf.contains('\r') {
            return Err(CHANGED);
        }
        Cow::Owned(lf)
    } else {
        Cow::Borrowed(text)
    };
    let doc = Document::parse(normal.as_ref())
        .map_err(|_| INVALID)?
        .into_mut();
    if doc.to_string().trim_end_matches('\n') != normal.trim_end_matches('\n') {
        return Err(CHANGED);
    }
    Ok((doc, crlf))
}

// Start from the current file. The old backup is evidence of ownership, never
// a replacement for unrelated settings written after the last launcher save.
fn rebase(home: &Path, original: &[u8], body: &[u8], hash: &str) -> Result<Vec<u8>> {
    let (doc, crlf) = rebase_servers(home, original, body, hash)?;
    render(&doc, body, crlf)
}

fn rebase_servers(
    home: &Path,
    original: &[u8],
    body: &[u8],
    hash: &str,
) -> Result<(toml_edit::DocumentMut, bool)> {
    let saved = saved_body(home, original, body, hash)?;
    let saved_doc = parse(&saved)?;
    let managed = saved_doc.get("mcp_servers").ok_or(CHANGED)?;
    let before = parse(original)?;
    let old = before.get("mcp_servers");
    let meetings = managed.get(MEETINGS).is_some() && old.and_then(|t| t.get(MEETINGS)).is_none();
    let text = std::str::from_utf8(body_bytes(body)).map_err(|_| INVALID)?;
    let (mut doc, crlf) = editable_document(text)?;
    if let Some(servers) = doc.get_mut("mcp_servers") {
        let servers = servers.as_table_like_mut().ok_or(CHANGED)?;
        if let Some(previous) = old.and_then(Item::as_table_like) {
            for (name, server) in previous.iter().filter(|(k, _)| *k != MEETINGS) {
                if let (Some(saved), Some(current)) = (managed.get(name), servers.get_mut(name)) {
                    if var_count(Some(saved)) > var_count(Some(server)) {
                        remove_local(server, saved, current)?;
                    }
                }
            }
        }
        if meetings {
            servers.remove(MEETINGS).ok_or(CHANGED)?;
            if servers.is_empty() && old.is_none() {
                doc.remove("mcp_servers");
            }
        }
    }
    Ok((doc, crlf))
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
        let saved = parts.next().ok_or(CHANGED)?;
        let body = current.splitn(2, |c| *c == b'\n').nth(1).ok_or(CHANGED)?;
        if id.len() != 32
            || !id.bytes().all(|b| b.is_ascii_hexdigit())
            || saved.len() != 64
            || !saved.bytes().all(|b| b.is_ascii_hexdigit())
            || parts.next().is_some()
            || std::str::from_utf8(body)
                .map_err(|_| INVALID)?
                .contains(MARK)
        {
            return Err(CHANGED);
        }
        let original =
            read(&home.join(format!("config.toml.launcher-{id}.bak"))).map_err(|_| CHANGED)?;
        if digest(&original) != hash {
            return Err(CHANGED);
        }
        let rebased = digest(body) != saved;
        let original = if rebased {
            let mut updated = rebase(home, &original, body, saved).map_err(|_| CHANGED)?;
            if current.starts_with(b"\xef\xbb\xbf") {
                updated.splice(..0, [0xef, 0xbb, 0xbf]);
            }
            updated
        } else {
            original
        };
        Ok(Baseline {
            original: Cow::Owned(original),
            id: Some(id.to_owned()),
            rebased,
        })
    } else {
        if text.contains(MARK) {
            return Err(CHANGED);
        }
        Ok(Baseline {
            original: Cow::Borrowed(current),
            id: None,
            rebased: false,
        })
    }
}

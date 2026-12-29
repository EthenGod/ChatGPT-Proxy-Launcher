// SPDX-License-Identifier: GPL-3.0-only
// Reconstruct the exact last authorized fields from the verified backup.
// Never copy the old document or any proxy values over today's settings.
fn same_tool(name: &str, old: &Item, now: &Item) -> bool {
    let field = |server: &Item, key: &str| server.get(key).map(ToString::to_string);
    if ["args", "cwd", "url", "environment_id"]
        .into_iter()
        .any(|key| field(old, key) != field(now, key))
    {
        return false;
    }
    let Some(first) = old.get("command").and_then(Item::as_str) else {
        return false;
    };
    let Some(last) = now.get("command").and_then(Item::as_str) else {
        return false;
    };
    if first == last {
        return true;
    }
    if name != "node_repl" {
        return false;
    }
    fn package(path: &str) -> Option<(&str, &str)> {
        let (root, rest) = path.split_once(r"\WindowsApps\OpenAI.Codex_")?;
        let (v, tail) = rest.split_once("_x64__2p2nqsd0c76g0\\")?;
        if !Path::new(root).is_absolute()
            || tail.contains("..")
            || tail.contains(':')
            || v.split('.').count() != 4
            || !v
                .split('.')
                .all(|p| !p.is_empty() && p.bytes().all(|b| b.is_ascii_digit()))
        {
            return None;
        }
        Some((root, tail))
    }
    package(first).is_some_and(|a| Some(a) == package(last))
}

fn repair_document<'a>(home: &Path, current: &'a [u8], header: &[u8]) -> Result<Cow<'a, [u8]>> {
    let marker = std::str::from_utf8(header).map_err(|_| CHANGED)?;
    let mut pieces = marker.strip_prefix(MARK).ok_or(CHANGED)?.split_whitespace();
    let id = pieces.next().ok_or(CHANGED)?;
    let hash = pieces.next().ok_or(CHANGED)?;
    let managed_hash = pieces.next().ok_or(CHANGED)?;
    if id.len() != 32
        || !id.bytes().all(|b| b.is_ascii_hexdigit())
        || pieces.next().is_some()
        || marker.contains(['\n', '\r'])
        || hash.len() != 64
        || managed_hash.len() != 64
    {
        return Err(CHANGED);
    }
    let original =
        read(&home.join(format!("config.toml.launcher-{id}.bak"))).map_err(|_| CHANGED)?;
    if digest(&original) != hash {
        return Err(CHANGED);
    }
    let text = std::str::from_utf8(body_bytes(current)).map_err(|_| INVALID)?;
    let body = if text.starts_with(MARK) {
        let (first, tail) = text.split_once('\n').ok_or(CHANGED)?;
        if first.trim_end_matches('\r') != marker {
            return Err(CHANGED);
        }
        tail
    } else {
        text
    };
    if body.is_empty() || body.contains(MARK) {
        return Err(CHANGED);
    }
    if text.starts_with(MARK) && digest(body.as_bytes()) == managed_hash {
        return Ok(Cow::Borrowed(current));
    }
    // Release the backup and both comparison documents before rendering and
    // independently validating the complete result against the backup on disk.
    let (doc, crlf) = repair_servers(home, original, body, managed_hash)?;
    let rendered = render(&doc, body.as_bytes(), crlf)?;
    drop(doc);
    let newline = if crlf {
        b"\r\n".as_slice()
    } else {
        b"\n".as_slice()
    };
    let prefix = &current[..current.len() - body_bytes(current).len()];
    if prefix.len() + header.len() + newline.len() + rendered.len() > LIMIT {
        return Err(INVALID);
    }
    let data = [prefix, header, newline, rendered.as_slice()].concat();
    drop(rendered);
    baseline(home, &data)?;
    Ok(Cow::Owned(data))
}

fn repair_servers(
    home: &Path,
    original: Vec<u8>,
    body: &str,
    managed_hash: &str,
) -> Result<(toml_edit::DocumentMut, bool)> {
    let saved = saved_body(home, &original, body.as_bytes(), managed_hash).or_else(|_| {
        for target in [
            Target::WithMeetings,
            Target::Gui {
                local: false,
                meetings: true,
            },
        ] {
            if let Ok(bytes) = merge(home, &original, None, target) {
                if digest(body_bytes(&bytes)) == managed_hash {
                    return Ok(bytes);
                }
            }
        }
        Err(CHANGED)
    })?;
    let saved = parse(&saved)?;
    let managed = saved
        .get("mcp_servers")
        .and_then(Item::as_table_like)
        .ok_or(CHANGED)?;
    let before = parse(&original)?;
    let old = before.get("mcp_servers");
    let (mut doc, crlf) = editable_document(body)?;
    let has_meetings =
        managed.contains_key(MEETINGS) && old.and_then(|t| t.get(MEETINGS)).is_none();
    if has_meetings {
        if let Some(plugins) = doc.get("plugins").and_then(Item::as_table_like) {
            for (name, policy) in plugins.iter() {
                if name.split('@').next() == Some(MEETINGS)
                    && (policy.get("enabled").and_then(Item::as_bool) == Some(false)
                        || policy.get("mcp_servers").is_some())
                {
                    return Err(CHANGED);
                }
            }
        }
        if !doc.contains_key("mcp_servers") {
            doc["mcp_servers"] = Item::Table(Table::new());
        }
    }
    let servers = doc
        .get_mut("mcp_servers")
        .and_then(Item::as_table_like_mut)
        .ok_or(CHANGED)?;
    for (name, saved) in managed.iter() {
        if name == MEETINGS {
            if !has_meetings {
                continue;
            }
            let approved = meetings(home)?;
            if Item::Table(approved.clone()).to_string() != saved.to_string() {
                return Err(CHANGED);
            }
            if !servers.contains_key(name) {
                servers.insert(name, Item::Table(approved));
                continue;
            }
            let existing = servers.get_mut(name).ok_or(CHANGED)?;
            let mut expected = saved.clone();
            let mut actual = existing.clone();
            expected
                .as_table_like_mut()
                .ok_or(CHANGED)?
                .remove("env_vars");
            actual
                .as_table_like_mut()
                .ok_or(CHANGED)?
                .remove("env_vars");
            if actual.to_string() != expected.to_string() {
                return Err(CHANGED);
            }
            let prior = saved
                .get("env_vars")
                .and_then(Item::as_array)
                .ok_or(CHANGED)?;
            if let Some(vars) = existing.get("env_vars") {
                let now = vars.as_array().ok_or(CHANGED)?;
                if !now
                    .iter()
                    .all(|v| v.as_str().is_some() && prior.iter().any(|s| s.as_str() == v.as_str()))
                {
                    return Err(CHANGED);
                }
            }
            existing["env_vars"] = saved["env_vars"].clone();
            continue;
        }
        let Some(old) = old.and_then(|t| t.get(name)) else {
            continue;
        };
        let owned = added_vars(old, saved)?;
        if !owned.contains(&true) {
            continue;
        }
        let Some(now) = servers.get_mut(name) else {
            continue;
        };
        if !same_tool(name, saved, now) {
            return Err(CHANGED);
        }
        let missing = missing_vars(now)?;
        if !missing.contains(&true) {
            continue;
        }
        let server = now.as_table_like_mut().ok_or(CHANGED)?;
        if !server.contains_key("env_vars") {
            server.insert("env_vars", value(Array::new()));
        }
        let vars = server
            .get_mut("env_vars")
            .and_then(Item::as_array_mut)
            .ok_or(CHANGED)?;
        let mut seen = [false; PROXY.len()];
        for idx in (0..vars.len()).rev() {
            let v = vars.get(idx).ok_or(CHANGED)?;
            let key = variable(v)?;
            if let Some(i) = PROXY.iter().position(|p| p.eq_ignore_ascii_case(key)) {
                if !owned[i] {
                    continue;
                }
                if seen[i] || v.as_str() != Some(PROXY[i]) {
                    return Err(CHANGED);
                }
                seen[i] = true;
                vars.remove(idx);
            }
        }
        for (i, key) in PROXY.iter().enumerate() {
            if owned[i] {
                vars.push(*key);
            }
        }
    }
    Ok((doc, crlf))
}

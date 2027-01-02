// SPDX-License-Identifier: GPL-3.0-only
//! Read only inline proxies from known client files. No provider fetches, includes or script execution.
use serde::Serialize;
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use std::{
    collections::HashSet,
    env,
    fs::OpenOptions,
    io::Read,
    os::windows::fs::{MetadataExt, OpenOptionsExt},
    path::{Path, PathBuf},
};

const LIMIT: u64 = 4 * 1024 * 1024;
#[path = "outbound.rs"]
mod outbound;
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub(crate) enum Family {
    Clash,
    SingBox,
    Xray,
    V2ray,
}
const SOURCES: &[(&str, &str, &str)] = &[
    (
        "Clash Verge Rev",
        "APPDATA",
        r"io.github.clash-verge-rev.clash-verge-rev\clash-verge.yaml",
    ),
    ("Clash Verge", "APPDATA", r"clash-verge\clash-verge.yaml"),
    ("Mihomo Party", "APPDATA", r"mihomo-party\work\config.yaml"),
    ("Clash Party", "APPDATA", r"clash-party\work\config.yaml"),
    ("Mihomo", "USERPROFILE", r".config\mihomo\config.yaml"),
    ("Clash", "USERPROFILE", r".config\clash\config.yaml"),
];

#[derive(Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Node {
    pub id: String,
    pub source: &'static str,
    pub name: String,
    pub protocol: String,
    pub uot: bool,
    pub udp: bool,
}
pub(crate) struct Candidate {
    pub node: Node,
    pub family: Family,
    proxy: Value,
    hosts: Value,
    dns: Value,
}
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Mode {
    Node,
    Uot1,
    Uot2,
}
pub fn parse(policy: &str) -> Option<(Mode, &str)> {
    if policy == "uot1" || policy == "uot2" {
        return Some((
            if policy == "uot1" {
                Mode::Uot1
            } else {
                Mode::Uot2
            },
            "",
        ));
    }
    let (mode, id) = policy.split_once('-')?;
    if id.len() != 64
        || !id
            .bytes()
            .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
    {
        return None;
    }
    Some((
        match mode {
            "node" => Mode::Node,
            "uot1" => Mode::Uot1,
            "uot2" => Mode::Uot2,
            _ => return None,
        },
        id,
    ))
}

pub(crate) fn plain(path: &Path) -> Option<std::fs::File> {
    // Don't follow UNC, device paths or junctions while looking for a configuration or core.
    if !matches!(path.components().next(),Some(std::path::Component::Prefix(x)) if matches!(x.kind(),std::path::Prefix::Disk(_)))
        || !path.is_absolute()
    {
        return None;
    }
    for dir in path.ancestors().skip(1) {
        if dir.symlink_metadata().ok()?.file_attributes() & 0x400 != 0 {
            return None;
        }
    }
    let f = OpenOptions::new()
        .read(true)
        .share_mode(1)
        .custom_flags(0x00200000)
        .open(path)
        .ok()?;
    let meta = f.metadata().ok()?;
    (meta.is_file() && meta.file_attributes() & 0x400 == 0).then_some(f)
}

fn config(path: &Path) -> Option<Value> {
    let file = plain(path)?;
    if file.metadata().ok()?.len() > LIMIT {
        return None;
    }
    let mut bytes = Vec::new();
    file.take(LIMIT + 1).read_to_end(&mut bytes).ok()?;
    if bytes.len() as u64 > LIMIT {
        return None;
    }
    decode(std::str::from_utf8(&bytes).ok()?)
}

fn decode(s: &str) -> Option<Value> {
    let mut opts = serde_saphyr::Options::default();
    let mut budget = serde_saphyr::budget::Budget::default();
    budget.max_depth = 40;
    budget.max_events = 240_000;
    budget.max_aliases = 0;
    opts.budget = Some(budget);
    opts.duplicate_keys = serde_saphyr::DuplicateKeyPolicy::Error;
    serde_saphyr::from_str_with_options(s, opts).ok()
}

fn safe_name(s: &str) -> bool {
    !s.trim().is_empty()
        && s.len() <= 256
        && !s.contains("://")
        && !s
            .chars()
            .any(|c| c.is_control() || matches!(c,'\u{2028}'..='\u{202e}'|'\u{2066}'..='\u{2069}'))
}
fn server(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= 255
        && s.bytes()
            .all(|b| b.is_ascii_alphanumeric() || b".-_:".contains(&b))
}
// Do not silently remove a chained dialer, client certificate, script or local interface constraint.
fn safe_options(v: &Value) -> bool {
    match v {
        Value::Object(o) => o.iter().all(|(k, x)| {
            !matches!(
                k.to_ascii_lowercase().as_str(),
                "dialer-proxy"
                    | "interface-name"
                    | "routing-mark"
                    | "private-key"
                    | "certificate"
                    | "ca"
                    | "ca-str"
                    | "client-certificate"
                    | "client-key"
                    | "client-fingerprint-file"
                    | "script"
                    | "path-file"
                    | "provider"
                    | "proxy-providers"
                    | "detour"
                    | "bind_interface"
                    | "routing_mark"
                    | "private_key_path"
                    | "certificate_path"
                    | "key_path"
                    | "certificatefile"
                    | "keyfile"
                    | "certificates"
                    | "proxysettings"
                    | "dialerproxy"
                    | "domain_resolver"
                    | "download"
                    | "plugin_path"
            ) && safe_options(x)
        }),
        Value::Array(a) => a.iter().all(safe_options),
        _ => true,
    }
}
fn candidate(src: &'static str, cfg: &Value, p: &Value) -> Option<Candidate> {
    let name = p.get("name")?.as_str()?;
    let protocol = p.get("type")?.as_str()?;
    let host = p.get("server")?.as_str()?;
    let port = u16::try_from(p.get("port")?.as_u64()?).ok()?;
    if port == 0
        || !safe_name(name)
        || !server(host)
        || !safe_options(p)
        || !matches!(
            protocol,
            "ss" | "anytls"
                | "trojan"
                | "vmess"
                | "vless"
                | "socks5"
                | "hysteria2"
                | "tuic"
                | "hysteria"
                | "ssr"
                | "snell"
                | "http"
                | "mieru"
                | "naive"
        )
        || p.get("udp").is_some_and(|x| !x.is_boolean())
        || p.get("plugin").is_some_and(|x| {
            !matches!(
                x.as_str(),
                Some("obfs" | "v2ray-plugin" | "shadow-tls" | "restls")
            )
        })
    {
        return None;
    }
    let mut proxy = p.clone();
    proxy["name"] = json!("out");
    let udp = p.get("udp") != Some(&Value::Bool(false)) && !matches!(protocol, "http" | "naive");
    proxy["udp"] = json!(udp);
    let mut hosts = json!({});
    if let Some(aliases) = cfg.get("hosts").and_then(|m| m.get(host)) {
        match aliases {
            Value::String(to) if server(to) => hosts[host] = aliases.clone(),
            Value::Array(to)
                if to.len() <= 16 && to.iter().all(|v| v.as_str().is_some_and(server)) =>
            {
                hosts[host] = aliases.clone()
            }
            _ => return None,
        }
    }
    let mut dns = json!({"enable":true,"ipv6":false,"enhanced-mode":"redir-host","use-hosts":true,"nameserver":["system"]});
    for field in [
        "nameserver",
        "proxy-server-nameserver",
        "default-nameserver",
    ] {
        if let Some(list) = cfg
            .get("dns")
            .and_then(|d| d.get(field))
            .and_then(Value::as_array)
        {
            if (1..=12).contains(&list.len())
                && list.iter().all(|v| {
                    v.as_str().is_some_and(|s| {
                        s.len() <= 256
                            && !s.contains(['#', '@'])
                            && (s == "system"
                                || s.parse::<std::net::IpAddr>().is_ok()
                                || s.starts_with("https://")
                                || s.starts_with("tls://"))
                    })
                })
            {
                dns[field] = Value::Array(list.clone())
            }
        }
    }
    let id = crate::hex(&Sha256::digest(
        format!("{src}\0{name}\0{protocol}\0{host}\0{port}").as_bytes(),
    ));
    let node = Node {
        id,
        source: src,
        name: name.into(),
        protocol: protocol.into(),
        uot: true,
        udp,
    };
    Some(Candidate {
        node,
        family: Family::Clash,
        proxy,
        hosts,
        dns,
    })
}
impl Candidate {
    // Prefer an actual version switch. Otherwise frame packets over the
    // outbound's TCP stream, never pass a made-up field to the engine.
    pub fn needs_bridge(&self, mode: Mode) -> bool {
        if mode == Mode::Node {
            return false;
        }
        if !self.node.udp {
            return true;
        }
        match (self.family, self.node.protocol.as_str()) {
            (Family::Clash, "ss") => {
                self.proxy.pointer("/smux/enabled") == Some(&Value::Bool(true))
            }
            (Family::SingBox, "socks" | "shadowsocks") => {
                self.proxy.pointer("/multiplex/enabled") == Some(&Value::Bool(true))
            }
            (Family::Clash | Family::SingBox, "anytls") => mode != Mode::Uot2,
            _ => true,
        }
    }
    pub(crate) fn bridge_target(&self, mode: Mode) -> Option<crate::uot::Stream> {
        if !self.needs_bridge(mode) {
            return None;
        }
        let mut target = crate::uot::Stream::new(mode)?;
        if self.family == Family::SingBox {
            target.name = crate::uot::LOCAL_ALIAS;
        }
        Some(target)
    }
    pub(crate) fn config(mut self, mode: Mode, port: u16) -> Option<Vec<u8>> {
        if (mode == Mode::Node && !self.node.udp) || (mode != Mode::Node && !self.node.uot) {
            return None;
        }
        if self.family != Family::Clash {
            return outbound::config(self, mode, port);
        }
        if mode != Mode::Node && !self.needs_bridge(mode) && self.node.protocol == "ss" {
            self.proxy["udp-over-tcp"] = json!(true);
            self.proxy["udp-over-tcp-version"] = json!(if mode == Mode::Uot1 { 1 } else { 2 });
        }
        serde_json::to_vec(&json!({
          "allow-lan":false,"bind-address":"127.0.0.1","log-level":"silent","mode":"rule","ipv6":false,
          "find-process-mode":"off","profile":{"store-selected":false,"store-fake-ip":false},
          "hosts":self.hosts,"dns":self.dns,"proxies":[self.proxy],
          "listeners":[{"type":"socks","name":"local","listen":"127.0.0.1","port":port,"udp":true,"proxy":"out"}],
          "rules":["MATCH,REJECT"]
        })).ok().filter(|b|b.len()<=65536)
    }
}
fn visit(src: &'static str, cfg: &Value, mut f: impl FnMut(Candidate)) {
    let Some(items) = cfg.get("proxies").and_then(Value::as_array) else {
        return;
    };
    if items.len() > 4096 {
        return;
    }
    let mut seen = HashSet::new();
    let mut ambiguous = HashSet::new();
    for p in items {
        if let Some(name) = p.get("name").and_then(Value::as_str) {
            if !seen.insert(name) {
                ambiguous.insert(name);
            }
        }
    }
    for p in items {
        if let Some(c) = candidate(src, cfg, p) {
            if !ambiguous.contains(c.node.name.as_str()) {
                f(c)
            }
        }
    }
}
fn walk(mut f: impl FnMut(Candidate)) {
    for &(source, base, rel) in SOURCES {
        let Some(base) = env::var_os(base) else {
            continue;
        };
        let path = PathBuf::from(base).join(rel);
        if let Some(cfg) = config(&path) {
            visit(source, &cfg, &mut f)
        }
    }
    outbound::walk(&mut f);
}
// Two portable profiles can give the same public identity different secrets.
// Never let file enumeration order choose credentials for a saved node.
fn unique_nodes(scan: impl FnOnce(&mut dyn FnMut(Candidate))) -> Vec<Node> {
    let mut seen = HashSet::new();
    let mut ambiguous = HashSet::new();
    let mut out = Vec::new();
    scan(&mut |c| {
        if seen.contains(&c.node.id) {
            ambiguous.insert(c.node.id);
        } else if out.len() < 2048 {
            seen.insert(c.node.id.clone());
            out.push(c.node)
        }
    });
    out.retain(|n| !ambiguous.contains(&n.id));
    out
}
pub fn nodes() -> Vec<Node> {
    unique_nodes(|f| walk(f))
}
pub(crate) fn resolve(policy: &str) -> Option<(Mode, Candidate)> {
    let (mode, id) = parse(policy)?;
    let mut found = None;
    let mut ambiguous = false;
    walk(|c| {
        if c.node.id == id && found.replace((mode, c)).is_some() {
            ambiguous = true;
        }
    });
    if ambiguous {
        None
    } else {
        found
    }
}
#[cfg(test)]
#[path = "../../../tests/rust/voice_catalog.rs"]
mod tests;

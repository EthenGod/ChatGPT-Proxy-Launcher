// SPDX-License-Identifier: GPL-3.0-only
//! Extract a single self-contained outbound. Never reuse the original
//! listeners, routing, DNS rules, external controllers or include paths.
use super::*;

const PROFILES: &[(&str, Family, &str, &str)] = &[
    (
        "sing-box",
        Family::SingBox,
        "USERPROFILE",
        r".config\sing-box\config.json",
    ),
    (
        "sing-box (AppData)",
        Family::SingBox,
        "APPDATA",
        r"sing-box\config.json",
    ),
    (
        "Xray",
        Family::Xray,
        "USERPROFILE",
        r".config\xray\config.json",
    ),
    (
        "Xray (AppData)",
        Family::Xray,
        "APPDATA",
        r"xray\config.json",
    ),
    (
        "V2Ray",
        Family::V2ray,
        "USERPROFILE",
        r".config\v2ray\config.json",
    ),
    (
        "V2Ray (AppData)",
        Family::V2ray,
        "APPDATA",
        r"v2ray\config.json",
    ),
];

fn address(p: &Value, family: Family) -> Option<(&str, u16)> {
    let (host, port) = if family == Family::SingBox {
        (p.get("server")?, p.get("server_port")?)
    } else {
        let settings = p.get("settings")?;
        let s = match (settings.get("vnext"), settings.get("servers")) {
            (Some(list), None) | (None, Some(list)) => {
                let [only] = list.as_array()?.as_slice() else {
                    return None;
                };
                if only
                    .get("users")
                    .is_some_and(|u| u.as_array().is_none_or(|a| a.len() != 1))
                {
                    return None;
                }
                only
            }
            (None, None) => settings,
            _ => return None,
        };
        (s.get("address")?, s.get("port")?)
    };
    let host = host.as_str()?;
    let port = u16::try_from(port.as_u64()?).ok()?;
    (port > 0 && server(host)).then_some((host, port))
}

fn parse_one(src: &'static str, family: Family, p: &Value) -> Option<Candidate> {
    let sing = family == Family::SingBox;
    let protocol = p.get(if sing { "type" } else { "protocol" })?.as_str()?;
    match protocol {
        "shadowsocks" | "vmess" | "vless" | "trojan" | "socks" | "http" => {}
        "anytls" | "tuic" | "hysteria" | "hysteria2" | "naive" | "shadowtls" if sing => {}
        _ => return None,
    }
    let name = match p.get("tag") {
        Some(t) => t.as_str()?,
        None => protocol,
    };
    let (host, port) = address(p, family)?;
    if !safe_name(name)
        || !safe_options(p)
        || p.get("sendThrough").is_some()
        || p.get("plugin")
            .is_some_and(|v| !matches!(v.as_str(), Some("obfs-local" | "v2ray-plugin")))
    {
        return None;
    }
    let network = if sing {
        p.get("network").and_then(Value::as_str).unwrap_or("")
    } else {
        ""
    };
    if !matches!(network, "" | "udp" | "tcp") {
        return None;
    }
    let udp = network != "tcp"
        && !matches!(protocol, "http" | "shadowtls" | "naive")
        && !(protocol == "socks"
            && p.get("version")
                .and_then(Value::as_str)
                .is_some_and(|v| v.starts_with('4')));
    let uot = network != "udp";
    if !udp && !uot {
        return None;
    }
    let id = crate::hex(&Sha256::digest(
        format!("{src}\0{family:?}\0{name}\0{protocol}\0{host}\0{port}").as_bytes(),
    ));
    let mut proxy = p.clone();
    proxy["tag"] = json!("out");
    Some(Candidate {
        node: Node {
            id,
            source: src,
            name: name.into(),
            protocol: protocol.into(),
            uot,
            udp,
        },
        family,
        proxy,
        hosts: Value::Null,
        dns: Value::Null,
    })
}
fn visit_json(src: &'static str, family: Family, cfg: &Value, f: &mut impl FnMut(Candidate)) {
    let Some(entries) = cfg.get("outbounds").and_then(Value::as_array) else {
        return;
    };
    if entries.len() > 4096 {
        return;
    }
    let mut seen = HashSet::new();
    let mut duplicate = HashSet::new();
    for p in entries {
        let key = p.get("tag").and_then(Value::as_str).unwrap_or_default();
        if !seen.insert(key) {
            duplicate.insert(key);
        }
    }
    for p in entries {
        if duplicate.contains(p.get("tag").and_then(Value::as_str).unwrap_or_default()) {
            continue;
        }
        if let Some(c) = parse_one(src, family, p) {
            f(c);
        }
    }
}

pub(super) fn walk(f: &mut impl FnMut(Candidate)) {
    let mut visited = HashSet::new();
    let mut read = |src, family, path: PathBuf| {
        if !visited.insert(path.clone()) {
            return;
        }
        if let Some(value) = super::config(&path) {
            visit_json(src, family, &value, f);
        }
    };
    for &(source, family, base, relative) in PROFILES {
        if let Some(root) = env::var_os(base) {
            read(source, family, PathBuf::from(root).join(relative));
        }
    }
    // Portable clients normally keep config.json beside the running core.
    // Read only these fixed locations, never command lines or arbitrary paths.
    for exe in crate::core::candidates() {
        let Some(dir) = exe.parent() else { continue };
        let Some(file) = exe.file_name().and_then(|s| s.to_str()) else {
            continue;
        };
        let (source, family) = match file.to_ascii_lowercase().as_str() {
            "sing-box.exe" => ("sing-box (Portable)", Family::SingBox),
            "xray.exe" => ("Xray (Portable)", Family::Xray),
            "v2ray.exe" => ("V2Ray (Portable)", Family::V2ray),
            _ => continue,
        };
        let portable = dir.join("config.json");
        let client = dir
            .parent()
            .filter(|p| p.file_name().is_some_and(|v| v.eq_ignore_ascii_case("bin")))
            .and_then(Path::parent)
            .filter(|p| plain(&p.join("v2rayN.exe")).is_some())
            .map(|p| p.join(r"binConfigs\config.json"));
        if client.is_none() && plain(&portable).is_none() {
            continue;
        }
        // A process name alone must not choose which local files we parse.
        let Some(_pin) = crate::core::verified(&exe, family) else {
            continue;
        };
        read(source, family, portable);
        if let Some(path) = client {
            read("v2rayN", family, path);
        }
    }
}
pub(super) fn config(mut node: Candidate, mode: Mode, port: u16) -> Option<Vec<u8>> {
    let cfg = if node.family == Family::SingBox {
        let mut route = json!({"final":"out"});
        if let Some(target) = node.bridge_target(mode) {
            let remote = crate::uot::Stream::new(mode)?;
            route["rules"] = json!([{
                "network":"tcp","domain":[target.name],"port":[443],
                "action":"route","outbound":"out","override_address":remote.name
            }]);
        } else if mode != Mode::Node
            && matches!(node.node.protocol.as_str(), "socks" | "shadowsocks")
        {
            node.proxy["udp_over_tcp"] =
                json!({"enabled":true,"version":if mode==Mode::Uot1{1}else{2}});
        }
        json!({
            "log":{"disabled":true},
            "inbounds":[{"type":"socks","listen":"127.0.0.1","listen_port":port}],
            "outbounds":[node.proxy],"route":route
        })
    } else {
        json!({
            "log":{"loglevel":"none"},
            "inbounds":[{"listen":"127.0.0.1","port":port,"protocol":"socks",
                "settings":{"auth":"noauth","ip":"127.0.0.1","udp":true}}],
            "outbounds":[node.proxy]
        })
    };
    serde_json::to_vec(&cfg)
        .ok()
        .filter(|bytes| bytes.len() <= 65536)
}
#[cfg(test)]
#[path = "../../../tests/rust/voice_outbound.rs"]
mod tests;

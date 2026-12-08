use serde_json::Value;
use std::net::Ipv4Addr;

// Read the running service, including during an upgrade: the new executable
// does not imply that an existing EasyTier process has adopted its policy.
pub(crate) fn latency_first(output: &[u8]) -> Option<bool> {
    let config: String = serde_json::from_slice(output).ok()?;
    #[derive(serde::Deserialize)]
    struct Config { flags: Flags }
    #[derive(serde::Deserialize)]
    struct Flags {
        // EasyTier 2.6.4 config::dump omits flags equal to gen_default_flags:
        // latency_first=false is normally absent even when explicitly configured.
        #[serde(default)]
        latency_first: bool,
    }
    // Decode JSON once, then parse TOML. Do not rewrite escapes inside values,
    // log the config, or infer defaults from a failed/invalid query.
    let parsed: Config = toml::from_str(&config).ok()?;
    Some(parsed.flags.latency_first)
}

pub(crate) fn classify(pair: &Value, latency_first: bool, local: impl Fn(Ipv4Addr) -> bool) -> &'static str {
    let route = &pair["route"];
    let cost = route.get(if latency_first { "cost_latency_first" } else { "cost" }).and_then(Value::as_u64);
    let hop = route.get(if latency_first { "next_hop_peer_id_latency_first" } else { "next_hop_peer_id" });
    if cost.is_some_and(|n| n > 1) { return "relay"; }
    if cost != Some(1) || hop != route.get("peer_id") { return "unknown"; }
    let peer = &pair["peer"];
    let Some(conns) = peer["conns"].as_array() else { return "unknown"; };
    let live: Vec<_> = conns.iter().filter(|c| c["is_closed"].as_bool() == Some(false)).collect();
    let selected = connection_id(&peer["default_conn_id"]);
    if !peer["default_conn_id"].is_null() && selected.is_none() { return "unknown"; }
    let conn = match selected {
        Some(id) => live.iter().find(|c| c["conn_id"].as_str() == Some(&id)).copied(),
        None if live.len() == 1 => Some(live[0]),
        _ => None,
    };
    let Some(conn) = conn else { return "unknown"; };
    let url = conn.pointer("/tunnel/resolved_remote_addr/url").or_else(|| conn.pointer("/tunnel/remote_addr/url")).and_then(Value::as_str);
    let ip = url.and_then(|u| u.split_once("://")).and_then(|(_, a)| a.rsplit_once(':')).and_then(|(h, _)| h.parse::<Ipv4Addr>().ok());
    match ip {
        Some(ip) if local(ip) => "lan",
        Some(ip) if !ip.is_private() && !ip.is_link_local() && !ip.is_loopback() && !ip.is_unspecified() && !ip.is_multicast() && !ip.is_broadcast() => "internet",
        _ => "unknown",
    }
}
fn connection_id(value: &Value) -> Option<String> {
    let parts: Option<Vec<u32>> = (1..=4).map(|n| value[format!("part{n}")].as_u64().and_then(|v| v.try_into().ok())).collect();
    let parts = parts?;
    let bytes: Vec<u8> = parts.into_iter().flat_map(u32::to_be_bytes).collect();
    Some(uuid::Uuid::from_slice(&bytes).ok()?.to_string())
}
pub(crate) fn virtual_ip(pair: &Value) -> Option<String> {
    let n: u32 = pair.pointer("/route/ipv4_addr/address/addr")?.as_u64()?.try_into().ok()?;
    Some(Ipv4Addr::from(n).to_string())
}
pub(crate) fn classify_route(pair: &Value, rows: &[Value], latency_first: bool, local: impl Fn(Ipv4Addr) -> bool) -> &'static str {
    let path = classify(pair, latency_first, &local);
    if path != "relay" { return path; }
    let route=&pair["route"];
    let hop=route.get(if latency_first { "next_hop_peer_id_latency_first" } else { "next_hop_peer_id" });
    if let Some(next)=rows.iter().find(|row|row["route"].get("peer_id")==hop){
        if classify(next,latency_first,local)=="internet" {return "internet-relay";}
    }
    "relay"
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    #[test]
    fn selected_route_and_endpoint_determine_path() {
        let mut pair = json!({"route":{"peer_id":2,"cost":1,"next_hop_peer_id":2,"cost_latency_first":1,"next_hop_peer_id_latency_first":2},"peer":{"conns":[{"is_closed":false,"tunnel":{"remote_addr":{"url":"tcp://192.168.1.3:11010"}}}]}});
        let local = |ip:Ipv4Addr| ip.octets()[..3] == [192,168,1];
        assert_eq!(classify(&pair,true,local),"lan");
        pair["route"]["cost_latency_first"] = json!(2);
        assert_eq!(classify(&pair,true,local),"relay");
        assert_eq!(classify(&pair,false,local),"lan");
        pair["route"]["cost_latency_first"] = json!(1);
        pair["peer"]["conns"][0]["tunnel"]["remote_addr"]["url"] = json!("udp://8.8.8.8:12345");
        assert_eq!(classify(&pair,true,local),"internet");
        pair["peer"]["conns"][0]["is_closed"] = json!(true);
        assert_eq!(classify(&pair,true,local),"unknown");
        assert_eq!(classify(&json!({}),true,local),"unknown");
    }
    #[test]
    fn running_policy_uses_easytier_defaults_only_in_valid_flags() {
        for (config, expected) in [
            ("[flags]\nlatency_first = false\n", Some(false)),
            ("[flags]\nlatency_first = true\n", Some(true)),
            ("[flags]\n", Some(false)),
            ("[flags]\nenable_ipv6 = false\nno_tun = true\n", Some(false)),
            ("[flags]\nlatency_first = false # direct first\n", Some(false)),
            ("[other]\nlatency_first = true\n", None),
            ("[flags]\nlatency_first = invalid\n", None),
            ("[flags]\nlatency_first = true\nlatency_first = false\n", None),
            ("[flags]\nlatency_first = \"false\"\n", None),
            ("[flags]\nlatency_first = false\nbroken = [\n", None),
            ("hostname = \"test\\n[flags]\\nlatency_first = true\"\n[flags]\n", Some(false)),
        ] {
            assert_eq!(latency_first(&serde_json::to_vec(config).unwrap()), expected);
        }
        assert_eq!(latency_first(b"{}"), None);
    }
}

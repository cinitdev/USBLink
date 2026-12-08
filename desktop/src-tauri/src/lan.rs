use hmac::{Hmac, Mac};
use serde::Serialize;
use sha2::{Digest, Sha256};
use std::collections::{HashMap, HashSet};
use std::net::{Ipv4Addr, SocketAddr, SocketAddrV4, UdpSocket};
use std::sync::{Mutex, OnceLock};
use std::time::{Duration, Instant};
use uuid::Uuid;

const DISCOVERY_PORT: u16 = 11012;
// EasyTier can own UDP 11012 on Windows. Android replies to the request's
// source endpoint, so our receive port need not equal the phone's listener.
pub(crate) const REPLY_PORT: u16 = 3242;
const MESH_PORT: u16 = 11010;
const MAGIC: &[u8; 8] = b"USBLAN01";
const BODY_SIZE: usize = 47;
const PACKET_SIZE: usize = 79;
const INTERVAL: Duration = Duration::from_secs(10);
const EXPIRY: Duration = Duration::from_secs(90);

#[derive(Clone, Debug, Default, Serialize)]
#[serde(rename_all = "camelCase")]
pub(crate) struct Status {
    pub scanning: bool,
    pub discovered: usize,
    pub connected: usize,
    pub problem: Option<String>,
    pub needs_repair: bool,
}
struct Observation {
    key: [u8; 32],
    at: Instant,
    status: Status,
}
static OBSERVATION: OnceLock<Mutex<Option<Observation>>> = OnceLock::new();
static ACCESS: OnceLock<Mutex<Result<(), String>>> = OnceLock::new();
fn access() -> &'static Mutex<Result<(), String>> {
    ACCESS.get_or_init(|| Mutex::new(Err("等待确认局域网发现权限".into())))
}
pub(crate) fn access_result(result: Result<(), String>) {
    if let Ok(mut current) = access().lock() {
        *current = result;
    }
}
fn observation() -> &'static Mutex<Option<Observation>> {
    OBSERVATION.get_or_init(|| Mutex::new(None))
}
pub(crate) fn status(key: Option<[u8; 32]>) -> Status {
    if let Some(error) = access()
        .lock()
        .ok()
        .and_then(|value| value.as_ref().err().cloned())
    {
        return Status {
            problem: Some(error),
            needs_repair: true,
            ..Status::default()
        };
    }
    observation()
        .lock()
        .ok()
        .and_then(|value| {
            value
                .as_ref()
                .filter(|o| Some(o.key) == key && o.at.elapsed() < INTERVAL * 3)
                .map(|o| o.status.clone())
        })
        .unwrap_or_default()
}
pub(crate) fn key(name: &str, secret: &str) -> [u8; 32] {
    let mut hash = Sha256::new();
    hash.update(b"USBLink LAN discovery v1\0");
    hash.update(name);
    hash.update([0]);
    hash.update(secret);
    hash.finalize().into()
}
fn packet(
    kind: u8,
    id: &[u8; 16],
    nonce: &[u8; 16],
    address: Ipv4Addr,
    key: &[u8; 32],
) -> [u8; PACKET_SIZE] {
    let mut data = [0; PACKET_SIZE];
    data[..8].copy_from_slice(MAGIC);
    data[8] = kind;
    data[9..25].copy_from_slice(id);
    data[25..41].copy_from_slice(nonce);
    data[41..45].copy_from_slice(&address.octets());
    data[45..47].copy_from_slice(&MESH_PORT.to_be_bytes());
    let mut mac = Hmac::<Sha256>::new_from_slice(key).expect("fixed HMAC key");
    mac.update(&data[..BODY_SIZE]);
    data[BODY_SIZE..].copy_from_slice(&mac.finalize().into_bytes());
    data
}
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
struct Subnet {
    address: Ipv4Addr,
    prefix: u8,
}
impl Subnet {
    fn mask(self) -> u32 {
        u32::MAX << (32 - self.prefix)
    }
    fn broadcast(self) -> Ipv4Addr {
        (u32::from(self.address) | !self.mask()).into()
    }
    fn accepts(self, address: Ipv4Addr) -> bool {
        let ip = u32::from(address);
        let mask = self.mask();
        private_address(address)
            && address != self.address
            && ip & mask == u32::from(self.address) & mask
            && ip & !mask != 0
            && ip | mask != u32::MAX
    }
}
fn private_address(ip: Ipv4Addr) -> bool {
    ip.is_private() || ip.is_link_local()
}
fn reply(
    data: &[u8],
    from: Ipv4Addr,
    network: Subnet,
    nonce: &[u8; 16],
    key: &[u8; 32],
) -> Option<Ipv4Addr> {
    if data.len() != PACKET_SIZE
        || &data[..8] != MAGIC
        || data[8] != 2
        || &data[25..41] != nonce
        || data[45..47] != MESH_PORT.to_be_bytes()
        || !network.accepts(from)
    {
        return None;
    }
    let mut mac = Hmac::<Sha256>::new_from_slice(key).ok()?;
    mac.update(&data[..BODY_SIZE]);
    mac.verify_slice(&data[BODY_SIZE..]).ok()?;
    let address = Ipv4Addr::new(data[41], data[42], data[43], data[44]);
    // A phone can announce its LAN endpoint before EasyTier allocates an IP.
    // This starts the encrypted connector only; presence still gates USB attach.
    (address.is_unspecified() || private_address(address)).then_some(address)
}

fn subnets() -> Result<Vec<Subnet>, String> {
    use windows_sys::Win32::NetworkManagement::IpHelper::{
        GetAdaptersAddresses, GAA_FLAG_SKIP_ANYCAST, GAA_FLAG_SKIP_DNS_SERVER,
        GAA_FLAG_SKIP_MULTICAST, IP_ADAPTER_ADDRESSES_LH,
    };
    use windows_sys::Win32::NetworkManagement::Ndis::IfOperStatusUp;
    use windows_sys::Win32::Networking::WinSock::{AF_INET, SOCKADDR_IN};
    let flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    let mut size = 16_384u32;
    for _ in 0..3 {
        // u64 storage supplies the alignment required by Windows' adapter structures.
        let mut storage = vec![0u64; (size as usize).div_ceil(8)];
        let head = storage.as_mut_ptr().cast::<IP_ADAPTER_ADDRESSES_LH>();
        let code = unsafe {
            GetAdaptersAddresses(AF_INET as u32, flags, std::ptr::null(), head, &mut size)
        };
        if code == 111 {
            continue;
        }
        if code == 232 {
            return Ok(vec![]);
        }
        if code != 0 {
            return Err("无法读取本机局域网接口".into());
        }
        let mut result = Vec::new();
        let mut adapter = head;
        while !adapter.is_null() {
            let value = unsafe { &*adapter };
            adapter = value.Next;
            // Ethernet and Wi-Fi include Windows mobile hotspot; exclude tunnel/loopback adapters.
            if value.OperStatus != IfOperStatusUp || !matches!(value.IfType, 6 | 71) {
                continue;
            }
            let label = unsafe { wide_string(value.FriendlyName) }.to_lowercase();
            if label.contains("usblink")
                || label.contains("easytier")
                || label.contains("vpn")
                || label.contains("wintun")
            {
                continue;
            }
            let mut address = value.FirstUnicastAddress;
            while !address.is_null() {
                let entry = unsafe { &*address };
                address = entry.Next;
                if entry.Address.lpSockaddr.is_null()
                    || !(8..=30).contains(&entry.OnLinkPrefixLength)
                {
                    continue;
                }
                let raw = unsafe { &*entry.Address.lpSockaddr.cast::<SOCKADDR_IN>() };
                if raw.sin_family != AF_INET {
                    continue;
                }
                let ip = Ipv4Addr::from(unsafe { raw.sin_addr.S_un.S_addr }.to_ne_bytes());
                if private_address(ip) {
                    let network = Subnet {
                        address: ip,
                        prefix: entry.OnLinkPrefixLength,
                    };
                    if !result.contains(&network) {
                        result.push(network);
                    }
                }
            }
        }
        return Ok(result);
    }
    Err("局域网接口持续变化，请稍后刷新".into())
}
pub(crate) fn is_local_endpoint(ip: Ipv4Addr) -> bool {
    subnets().is_ok_and(|networks| networks.iter().any(|net| net.accepts(ip)))
}
unsafe fn wide_string(value: *const u16) -> String {
    if value.is_null() {
        return String::new();
    }
    let mut len = 0;
    while len < 1024 && *value.add(len) != 0 {
        len += 1;
    }
    String::from_utf16_lossy(std::slice::from_raw_parts(value, len))
}

fn bind_receiver(address: Ipv4Addr) -> Result<UdpSocket, String> {
    UdpSocket::bind(SocketAddrV4::new(address, REPLY_PORT)).map_err(|error| {
        let reason = match error.kind() {
            std::io::ErrorKind::AddrInUse => "端口已被其他程序占用".to_string(),
            std::io::ErrorKind::PermissionDenied => "系统拒绝绑定，请检查端口保留或安全策略".to_string(),
            std::io::ErrorKind::AddrNotAvailable => "本机接口地址已变化".to_string(),
            _ => error.to_string(),
        };
        format!("无法监听 {address}:{REPLY_PORT}：{reason}（系统错误 {}）", error.raw_os_error().unwrap_or(0))
    })
}

fn discovery_socket(network: Subnet, request: &[u8]) -> Result<UdpSocket, String> {
    let socket = bind_receiver(network.address)?;
    socket.set_broadcast(true).map_err(|e| format!("无法启用局域网广播：{e}"))?;
    socket.set_nonblocking(true).map_err(|e| format!("无法准备局域网接收：{e}"))?;
    socket.send_to(request, SocketAddrV4::new(network.broadcast(), DISCOVERY_PORT))
        .map_err(|e| format!("无法从 {} 发送局域网发现：{e}", network.address))?;
    Ok(socket)
}

fn discover(key: &[u8; 32]) -> Result<HashMap<String, Ipv4Addr>, String> {
    let networks = subnets()?;
    if networks.is_empty() {
        return Err("未找到可用的 Wi-Fi／以太网 IPv4 接口".into());
    }
    let id = *Uuid::new_v4().as_bytes();
    let nonce = *Uuid::new_v4().as_bytes();
    let request = packet(1, &id, &nonce, Ipv4Addr::UNSPECIFIED, key);
    let mut sockets = Vec::new();
    let mut failures = Vec::new();
    for network in networks {
        match discovery_socket(network, &request) {
            Ok(socket) => sockets.push((network, socket)),
            Err(error) => failures.push(error),
        }
    }
    if sockets.is_empty() {
        return Err(failures.join("；"));
    }
    let start = Instant::now();
    let mut result = HashMap::new();
    let mut buffer = [0u8; PACKET_SIZE + 1];
    while start.elapsed() < Duration::from_millis(900) {
        for (network, socket) in &sockets {
            for _ in 0..128 {
                match socket.recv_from(&mut buffer) {
                    Ok((count, SocketAddr::V4(source))) => {
                        if let Some(mesh_ip) =
                            reply(&buffer[..count], *source.ip(), *network, &nonce, key)
                        {
                            result.insert(format!("tcp://{}:{MESH_PORT}", source.ip()), mesh_ip);
                        }
                    }
                    Ok(_) => (),
                    Err(error) if error.kind() == std::io::ErrorKind::WouldBlock => break,
                    Err(_) => break,
                }
            }
        }
        std::thread::sleep(Duration::from_millis(25));
    }
    Ok(result)
}

pub(crate) fn start() {
    std::thread::spawn(|| {
        let mut previous = None;
        let mut seen: HashMap<String, (Ipv4Addr, Instant)> = HashMap::new();
        let mut owned: HashSet<String> = HashSet::new();
        loop {
            if !crate::sharing_session::session().status().ready
                || access().lock().map_or(true, |value| value.is_err())
            {
                std::thread::sleep(INTERVAL);
                continue;
            }
            let key = crate::mesh::lan_key().ok().flatten();
            if key != previous {
                seen.clear();
                owned.clear();
                previous = key;
            }
            let Some(key) = key else {
                std::thread::sleep(INTERVAL);
                continue;
            };
            let mut state = Status {
                scanning: true,
                ..Status::default()
            };
            match discover(&key) {
                Ok(found) => {
                    for (url, ip) in found {
                        seen.insert(url, (ip, Instant::now()));
                    }
                }
                Err(error) => {
                    state.scanning = false;
                    state.problem = Some(error);
                }
            }
            let expired: Vec<_> = seen
                .iter()
                .filter(|(_, (_, time))| time.elapsed() > EXPIRY)
                .map(|(url, _)| url.clone())
                .collect();
            for url in &expired {
                seen.remove(url);
            }
            state.discovered = seen.len();
            reconcile(&key, &seen, &mut owned, &mut state);
            if let Ok(mut value) = observation().lock() {
                *value = Some(Observation {
                    key,
                    at: Instant::now(),
                    status: state,
                });
            }
            std::thread::sleep(INTERVAL);
        }
    });
}

fn reconcile(
    key: &[u8; 32],
    seen: &HashMap<String, (Ipv4Addr, Instant)>,
    owned: &mut HashSet<String>,
    state: &mut Status,
) {
    // Never hold the USB operation lock while polling or across an entire device list.
    // Recheck pairing under the lock for each connector mutation after this snapshot.
    let connectors = match crate::mesh::lan_connectors() {
        Ok(value) => value,
        Err(error) => {
            state.problem = Some(error);
            return;
        }
    };
    if crate::mesh::lan_key().ok().flatten() != Some(*key) {
        return;
    }
    state.connected = seen
        .keys()
        .filter(|url| connectors.get(*url) == Some(&true))
        .count();
    let obsolete: Vec<_> = owned
        .iter()
        // Missed discovery packets must never remove a healthy mesh path.
        .filter(|url| !seen.contains_key(*url) && connectors.get(*url) != Some(&true))
        .cloned()
        .collect();
    let missing: Vec<_> = seen
        .keys()
        .filter(|url| !connectors.contains_key(*url))
        .cloned()
        .collect();
    for (action, urls) in [("remove", obsolete), ("add", missing)] {
        for url in urls {
            let Ok(_guard) = crate::operation_lock().try_lock() else {
                return;
            };
            if !crate::sharing_session::session().status().ready
                || crate::mesh::lan_key().ok().flatten() != Some(*key)
            {
                return;
            }
            if action == "add" {
                owned.insert(url.clone());
            }
            match crate::mesh::lan_connector(action, &url) {
                Ok(()) => {
                    if action == "remove" {
                        owned.remove(&url);
                    }
                }
                Err(error) => state.problem = Some(error),
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn discovery_receiver_coexists_with_mesh_listener() {
        // Loopback only: model a mesh socket already occupying the phone's
        // discovery port, then exchange packets using the independent receiver.
        let listener = UdpSocket::bind((Ipv4Addr::LOCALHOST, DISCOVERY_PORT));
        if let Err(ref error) = listener {
            assert!(matches!(error.kind(), std::io::ErrorKind::AddrInUse | std::io::ErrorKind::PermissionDenied), "{error}");
        }
        let receiver = bind_receiver(Ipv4Addr::LOCALHOST).expect("desktop discovery must not bind the mesh port");
        receiver.set_read_timeout(Some(Duration::from_secs(1))).unwrap();
        let phone = UdpSocket::bind((Ipv4Addr::LOCALHOST, 0)).unwrap();
        phone.set_read_timeout(Some(Duration::from_secs(1))).unwrap();
        receiver.send_to(b"challenge", phone.local_addr().unwrap()).unwrap();
        let mut data = [0; 32];
        let (_, source) = phone.recv_from(&mut data).unwrap();
        assert_eq!(source.port(), REPLY_PORT);
        phone.send_to(b"response", source).unwrap();
        let (count, _) = receiver.recv_from(&mut data).unwrap();
        assert_eq!(&data[..count], b"response");
    }
    #[test]
    fn discovery_requires_same_pairing_nonce_and_local_subnet() {
        let key = key("usblink-test", "test-only");
        let nonce = [7; 16];
        let net = Subnet {
            address: Ipv4Addr::new(192, 168, 1, 2),
            prefix: 24,
        };
        let phone = Ipv4Addr::new(192, 168, 1, 3);
        let body = packet(2, &[3; 16], &nonce, Ipv4Addr::new(10, 0, 0, 2), &key);
        assert_eq!(body.iter().map(|byte|format!("{byte:02x}")).collect::<String>(),"5553424c414e30310203030303030303030303030303030303070707070707070707070707070707070a0000022b02c9dca9263285d8b30d2d37556e370350426529c7e902cef65ca821f71ae7d0d1","Java responder fixture must match byte for byte");
        assert_eq!(
            reply(&body, phone, net, &nonce, &key),
            Some(Ipv4Addr::new(10, 0, 0, 2))
        );
        assert_eq!(reply(&body, phone, net, &[8; 16], &key), None);
        assert_eq!(reply(&body, phone, net, &nonce, &[8; 32]), None);
        assert_eq!(
            reply(&body, Ipv4Addr::new(192, 168, 2, 3), net, &nonce, &key),
            None
        );
        assert_eq!(reply(&body, net.address, net, &nonce, &key), None);
        let booting = packet(2, &[3;16], &nonce, Ipv4Addr::UNSPECIFIED, &key);
        assert_eq!(reply(&booting,phone,net,&nonce,&key),Some(Ipv4Addr::UNSPECIFIED),"authenticated LAN discovery must bootstrap before DHCP");
        for size in [0, 46, 78] {
            assert_eq!(reply(&body[..size], phone, net, &nonce, &key), None);
        }
        for index in 0..PACKET_SIZE {
            let mut bad = body;
            bad[index] ^= 1;
            assert_eq!(reply(&bad, phone, net, &nonce, &key), None);
        }
        assert_eq!(net.broadcast(), Ipv4Addr::new(192, 168, 1, 255));
    }

    #[test]
    #[ignore = "runs two isolated loopback EasyTier nodes without TUN or public relays"]
    fn offline_easytier_connector_interop() {
        use std::net::TcpListener;
        use std::os::windows::process::CommandExt;
        use std::process::{Child, Command, Stdio};
        struct Node(Child);
        impl Drop for Node {
            fn drop(&mut self) {
                let _ = self.0.kill();
                let _ = self.0.wait();
            }
        }
        let ports: Vec<_> = (0..3)
            .map(|_| TcpListener::bind("127.0.0.1:0").unwrap())
            .collect();
        let numbers: Vec<_> = ports
            .iter()
            .map(|port| port.local_addr().unwrap().port())
            .collect();
        let rpc1 = format!("127.0.0.1:{}", numbers[0]);
        let rpc2 = format!("127.0.0.1:{}", numbers[1]);
        let target = format!("tcp://127.0.0.1:{}", numbers[2]);
        drop(ports);
        let assets = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("vendor/easytier");
        let name = format!("usblink-lan-test-{}", Uuid::new_v4().simple());
        let secret = Uuid::new_v4().simple().to_string();
        let spawn = |rpc: &str, ip: &str, listens: bool| {
            let mut cmd = Command::new(assets.join("easytier-core.exe"));
            cmd.args([
                "--network-name",
                &name,
                "--network-secret",
                &secret,
                "--instance-name",
                ip,
                "--no-tun",
                "true",
                "--latency-first",
                if listens { "false" } else { "true" },
                "--dhcp",
                "true",
                "--rpc-portal",
                rpc,
                "--rpc-portal-whitelist",
                "127.0.0.1/32",
                "--disable-ipv6",
                "true",
                "--disable-upnp",
                "true",
                "--bind-device",
                "false",
                "--stun-servers",
                "--console-log-level",
                "off",
                "--file-log-level",
                "off",
            ]);
            if listens {
                cmd.args(["--listeners", &target]);
                cmd.args(["--disable-p2p", "true", "--p2p-only", "true", "--disable-tcp-hole-punching", "true", "--disable-udp-hole-punching", "true", "--disable-sym-hole-punching", "true", "--stun-servers-v6"]);
            } else {
                cmd.arg("--no-listener");
            }
            Node(
                cmd.stdin(Stdio::null())
                    .stdout(Stdio::null())
                    .stderr(Stdio::null())
                    .creation_flags(crate::CREATE_NO_WINDOW)
                    .spawn()
                    .unwrap(),
            )
        };
        let mut first = spawn(&rpc1, "10.77.0.1", true);
        let mut second = spawn(&rpc2, "10.77.0.2", false);
        let cli = |rpc: &str, args: &[&str]| -> Option<serde_json::Value> {
            let mut request = vec!["-p", rpc, "-o", "json"];
            request.extend_from_slice(args);
            let result = crate::process::run(
                &assets.join("easytier-cli.exe"),
                &request,
                Duration::from_secs(2),
            )
            .ok()?;
            if !result.status.success() {
                return None;
            }
            serde_json::from_slice(&result.stdout).ok()
        };
        let start = Instant::now();
        loop {
            assert!(
                first.0.try_wait().unwrap().is_none() && second.0.try_wait().unwrap().is_none(),
                "isolated mesh process exited"
            );
            if cli(&rpc1, &["peer", "list"]).is_some() && cli(&rpc2, &["peer", "list"]).is_some() {
                break;
            }
            assert!(
                start.elapsed() < Duration::from_secs(12),
                "isolated nodes did not start"
            );
            std::thread::sleep(Duration::from_millis(100));
        }
        let result = crate::process::run(
            &assets.join("easytier-cli.exe"),
            &["-p", &rpc2, "connector", "add", &target],
            Duration::from_secs(3),
        )
        .unwrap();
        assert!(result.status.success(), "dynamic connector add failed");
        for (rpc, expected) in [(&rpc1, false), (&rpc2, true)] {
            let config = crate::process::run(
                &assets.join("easytier-cli.exe"),
                &["-p", rpc, "-o", "json", "node", "config"],
                Duration::from_millis(1500),
            ).unwrap();
            assert!(config.status.success(), "runtime config query failed");
            // Never print config: production output includes the pairing secret.
            assert_eq!(crate::mesh_path::latency_first(&config.stdout), Some(expected),
                "parse the bundled binary's running policy, including omitted defaults");
        }
        let start = Instant::now();
        loop {
            let peers = cli(&rpc2, &["peer", "list"]).unwrap_or_default();
            if peers.as_array().is_some_and(|rows| {
                rows.iter().any(|row| {
                    row.get("cost").and_then(serde_json::Value::as_str) != Some("Local")
                        && row
                            .get("ipv4")
                            .and_then(serde_json::Value::as_str)
                            .is_some_and(|ip| !ip.is_empty())
                })
            }) {
                break;
            }
            assert!(
                start.elapsed() < Duration::from_secs(12),
                "peer not found without a public relay; peers={peers}; connectors={:?}",
                cli(&rpc2, &["connector", "list"])
            );
            std::thread::sleep(Duration::from_millis(100));
        }
        let connectors = cli(&rpc2, &["connector", "list"]).unwrap();
        assert!(connectors.as_array().unwrap().iter().any(|row| row
            .pointer("/url/url")
            .and_then(serde_json::Value::as_str)
            == Some(target.as_str())
            && row["status"] == 0));
    }
}

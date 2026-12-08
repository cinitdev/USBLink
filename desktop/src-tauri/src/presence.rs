use hmac::{Hmac, Mac};
use sha2::Sha256;
use std::io::{Read, Write};
use std::net::{SocketAddr, TcpStream};
use std::time::Duration;
use uuid::Uuid;

pub(crate) const MAGIC: &[u8; 8] = b"USBLINK3";
pub(crate) const OWNER_MAGIC: &[u8; 8] = b"USBLINK5";
pub(crate) const TRANSPORT_MAGIC: &[u8; 8] = b"USBLINK6";
#[derive(Clone, Debug, PartialEq, serde::Serialize, serde::Deserialize)]
#[serde(rename_all="lowercase")]
pub(crate) enum OccupancyState { Free, Connecting, Connected, Releasing, #[serde(other)] Unknown }

#[derive(Clone, Debug, serde::Serialize, serde::Deserialize)]
#[serde(rename_all="camelCase")]
pub(crate) struct UsbOccupancy {
    pub state: OccupancyState,
    pub computer_id: Option<String>,
    pub computer_name: Option<String>,
}
impl UsbOccupancy {
    fn sanitize(&mut self) {
        self.computer_id=self.computer_id.take().filter(|id| id.len()==64 && id.bytes().all(|b| b.is_ascii_hexdigit()));
        self.computer_name=self.computer_name.take().filter(|name| !name.trim().is_empty() && name.chars().count()<=80 && !name.chars().any(char::is_control));
        if self.computer_id.is_none() || self.state==OccupancyState::Free { self.computer_name=None; }
        if self.state==OccupancyState::Free { self.computer_id=None; }
    }
    pub(crate) fn problem(&self, local_identity: Option<&str>) -> Option<String> {
        if self.state==OccupancyState::Free {return None;}
        if self.state==OccupancyState::Unknown {return Some("手机设备占用状态待确认，请刷新后再连接".into());}
        // A local mount can disappear before the source releases its session.
        // Keep the established manual, single-shot recovery path available to
        // that authenticated computer; the import gate still verifies absence.
        if self.computer_id.as_deref().is_some_and(|id|Some(id)==local_identity) {return None;}
        let owner=self.computer_name.as_deref().unwrap_or("另一台电脑");
        Some(match self.state {
            OccupancyState::Connected => format!("此设备已被「{owner}」连接，请先在该电脑断开"),
            OccupancyState::Connecting => format!("「{owner}」正在连接此设备，请等待当前操作完成"),
            OccupancyState::Releasing => format!("「{owner}」正在释放设备占用，请稍后再连接"),
            _ => unreachable!(),
        })
    }
}
#[derive(Clone, Debug, serde::Serialize, serde::Deserialize)]
#[serde(rename_all="camelCase")]
pub(crate) struct SharingInfo {
    pub enabled: bool,
    pub elapsed_ms: u64,
    pub remaining_ms: i64,
    pub limit_minutes: u32,
    pub access: String,
    #[serde(default)]
    pub sampled_at: u64,
    #[serde(default)]
    pub sharing_mode: Option<String>,
    #[serde(default)]
    pub path_allowed: Option<bool>,
    #[serde(default)]
    pub sharing_state: Option<String>,
    #[serde(default)]
    pub preparation: Option<String>,
    #[serde(default)]
    pub occupancy: Option<UsbOccupancy>,
}
impl SharingInfo {
    pub(crate) fn preparation_message(&self) -> Option<&str> {
        if !matches!(self.sharing_state.as_deref(), Some("waiting_system" | "starting")) { return None; }
        self.preparation.as_deref().filter(|text| !text.is_empty() && text.chars().count() <= 160 && !text.chars().any(char::is_control))
    }
    pub(crate) fn access_problem(&self) -> Option<&'static str> {
        if self.path_allowed == Some(false) { return Some("手机仅允许局域网共享，当前未确认局域网直连"); }
        match self.access.as_str() {
            "allowed" | "unrestricted" => None,
            "pending" => Some("请在手机连接页的电脑访问管理中批准这台电脑"),
            "blocked" => Some("这台电脑已被手机禁止访问"),
            _ => Some("手机无法验证本机身份，请更新电脑端 USBLink 并检查连接"),
        }
    }
}
pub(crate) fn sharing_info(host: &str) -> Option<SharingInfo> {
    let key=crate::mesh::presence_token().ok()??;
    let ip=host.parse::<std::net::Ipv4Addr>().ok()?;
    let mut stream=TcpStream::connect_timeout(&(ip,3241).into(),Duration::from_millis(900)).ok()?;
    stream.set_nodelay(true).ok()?;
    stream.set_read_timeout(Some(Duration::from_secs(4))).ok()?;
    stream.set_write_timeout(Some(Duration::from_secs(2))).ok()?;
    let nonce=*Uuid::new_v4().as_bytes();
    let tag=authenticator(&key,b"USBLink sharing info request v1\0",&nonce,&[]).finalize().into_bytes();
    stream.write_all(b"USBLINK8").ok()?;stream.write_all(&nonce).ok()?;stream.write_all(&tag).ok()?;
    let mut size=[0;4];stream.read_exact(&mut size).ok()?;
    let size=u32::from_be_bytes(size) as usize;if size==0 || size>2048{return None;}
    let mut payload=vec![0;size];let mut tag=[0;32];stream.read_exact(&mut payload).ok()?;stream.read_exact(&mut tag).ok()?;
    authenticator(&key,b"USBLink sharing info response v1\0",&nonce,&payload).verify_slice(&tag).ok()?;
    let mut value:SharingInfo=serde_json::from_slice(&payload).ok()?;
    if let Some(occupancy)=&mut value.occupancy {occupancy.sanitize();}
    if value.remaining_ms < -1 || value.limit_minutes>10080 || value.elapsed_ms>315_576_000_000 || !matches!(value.access.as_str(),"allowed"|"unrestricted"|"pending"|"blocked"|"unverified"){return None;}
    value.sampled_at=std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).ok()?.as_millis() as u64;
    Some(value)
}
const REQUEST: &[u8] = b"USBLink presence request v1\0";
const RESPONSE: &[u8] = b"USBLink presence response v1\0";
const OWNER_REQUEST: &[u8] = b"USBLink desktop owner request v1\0";
const OWNER_RESPONSE: &[u8] = b"USBLink desktop owner response v1\0";
const TRANSPORT_REQUEST: &[u8] = b"USBLink desktop transport request v1\0";
const TRANSPORT_RESPONSE: &[u8] = b"USBLink desktop transport response v1\0";
type Auth = Hmac<Sha256>;

#[derive(Clone, Copy, Debug, PartialEq)]
pub(crate) enum Phase {
    Preparing = 0,
    Ready = 1,
    Closing = 2,
    Failed = 3,
    AndroidOff = 4,
    AndroidReady = 5,
    AndroidPreparing = 6,
    AndroidFailed = 7,
    AndroidUsbOff = 8,
    AndroidUsbReady = 9,
    AndroidUsbPreparing = 10,
    AndroidUsbFailed = 11,
}

impl Phase {
    pub(crate) fn current() -> Self {
        match crate::sharing_session::session().status().phase {
            "ready" => Self::Ready,
            "closing" | "closed" => Self::Closing,
            "failed" => Self::Failed,
            _ => Self::Preparing,
        }
    }
}

fn authenticator(key: &[u8; 32], domain: &[u8], nonce: &[u8; 16], payload: &[u8]) -> Auth {
    let mut mac = Auth::new_from_slice(key).expect("HMAC accepts a 32-byte key");
    mac.update(domain);
    mac.update(nonce);
    mac.update(payload);
    mac
}

// The listener has already consumed MAGIC. No USB commands run on this path.
pub(crate) fn respond(
    stream: &mut TcpStream,
    key: &[u8; 32],
    phase: impl FnOnce() -> Phase,
) -> Result<(), String> {
    respond_payload(stream, key, REQUEST, RESPONSE, || vec![phase() as u8])
}

// Process lifetime, not a hostname/IP or persisted profile identity. The single
// instance lock prevents a replacement process becoming Ready before cleanup.
pub(crate) fn respond_owner(stream: &mut TcpStream, key: &[u8; 32]) -> Result<(), String> {
    respond_payload(stream, key, OWNER_REQUEST, OWNER_RESPONSE, || {
        let mut payload = instance().to_vec();
        payload.push(Phase::current() as u8);
        payload
    })
}

fn instance() -> &'static [u8; 16] {
    static INSTANCE: std::sync::OnceLock<[u8; 16]> = std::sync::OnceLock::new();
    INSTANCE.get_or_init(|| *Uuid::new_v4().as_bytes())
}

// Authenticated, read-only observation of the original USB/IP TCP four-tuple.
// The caller cannot nominate another phone/IP: addresses come from this stream.
pub(crate) fn respond_transport(stream: &mut TcpStream, key: &[u8; 32]) -> Result<(), String> {
    let local = stream.local_addr().map_err(|e| e.to_string())?;
    let remote = stream.peer_addr().map_err(|e| e.to_string())?;
    respond_transport_with(stream, key, |client_port, server_port| {
        match (local, remote) {
            (SocketAddr::V4(mut a), SocketAddr::V4(mut b)) if client_port != 0 && server_port == 3240 => {
                a.set_port(client_port); b.set_port(server_port);
                crate::transport_state::query(a, b)
            }
            _ => crate::transport_state::State::Unknown,
        }
    })
}

fn respond_transport_with(stream: &mut TcpStream, key: &[u8; 32],
    observe: impl FnOnce(u16, u16) -> crate::transport_state::State) -> Result<(), String> {
    let mut nonce = [0; 16]; let mut ports = [0; 4]; let mut tag = [0; 32];
    stream.read_exact(&mut nonce).and_then(|_| stream.read_exact(&mut ports))
        .and_then(|_| stream.read_exact(&mut tag)).map_err(|e| e.to_string())?;
    authenticator(key, TRANSPORT_REQUEST, &nonce, &ports).verify_slice(&tag)
        .map_err(|_| "传输状态请求认证失败".to_string())?;
    let mut payload = instance().to_vec();
    payload.push(Phase::current() as u8);
    payload.push(observe(u16::from_be_bytes([ports[0],ports[1]]), u16::from_be_bytes([ports[2],ports[3]])) as u8);
    let signed = [ports.as_slice(), payload.as_slice()].concat();
    let tag = authenticator(key, TRANSPORT_RESPONSE, &nonce, &signed).finalize().into_bytes();
    stream.write_all(&payload).and_then(|_| stream.write_all(&tag)).map_err(|e| e.to_string())
}

fn respond_payload(
    stream: &mut TcpStream,
    key: &[u8; 32],
    request: &[u8],
    response: &[u8],
    payload: impl FnOnce() -> Vec<u8>,
) -> Result<(), String> {
    let mut nonce = [0; 16];
    let mut tag = [0; 32];
    stream
        .read_exact(&mut nonce)
        .and_then(|_| stream.read_exact(&mut tag))
        .map_err(|e| e.to_string())?;
    authenticator(key, request, &nonce, &[])
        .verify_slice(&tag)
        .map_err(|_| "会话请求认证失败".to_string())?;
    let payload = payload();
    let tag = authenticator(key, response, &nonce, &payload)
        .finalize()
        .into_bytes();
    stream
        .write_all(&payload)
        .and_then(|_| stream.write_all(&tag))
        .map_err(|e| e.to_string())
}

pub(crate) fn query(address: SocketAddr, key: &[u8; 32]) -> Option<Phase> {
    let mut stream = TcpStream::connect_timeout(&address, Duration::from_millis(900)).ok()?;
    stream.set_nodelay(true).ok()?;
    stream.set_read_timeout(Some(Duration::from_secs(2))).ok()?;
    stream
        .set_write_timeout(Some(Duration::from_secs(2)))
        .ok()?;
    let nonce = *Uuid::new_v4().as_bytes();
    let tag = authenticator(key, REQUEST, &nonce, &[])
        .finalize()
        .into_bytes();
    stream.write_all(MAGIC).ok()?;
    stream.write_all(&nonce).ok()?;
    stream.write_all(&tag).ok()?;
    let mut payload = [0];
    let mut tag = [0; 32];
    stream.read_exact(&mut payload).ok()?;
    stream.read_exact(&mut tag).ok()?;
    verify_response(key, &nonce, payload[0], &tag)
}

fn verify_response(key: &[u8; 32], nonce: &[u8; 16], phase: u8, tag: &[u8]) -> Option<Phase> {
    authenticator(key, RESPONSE, nonce, &[phase])
        .verify_slice(tag)
        .ok()?;
    match phase {
        0 => Some(Phase::Preparing),
        1 => Some(Phase::Ready),
        2 => Some(Phase::Closing),
        3 => Some(Phase::Failed),
        4 => Some(Phase::AndroidOff),
        5 => Some(Phase::AndroidReady),
        6 => Some(Phase::AndroidPreparing),
        7 => Some(Phase::AndroidFailed),
        8 => Some(Phase::AndroidUsbOff),
        9 => Some(Phase::AndroidUsbReady),
        10 => Some(Phase::AndroidUsbPreparing),
        11 => Some(Phase::AndroidUsbFailed),
        _ => None,
    }
}

#[derive(Clone, Debug, serde::Deserialize, PartialEq)]
pub(crate) struct UsbExport {
    pub bus_id: String,
    pub vid_pid: String,
    pub path: String,
    pub name: String,
}

// The nonce binds this record to a fresh request, independently of the raw USB/IP list.
pub(crate) fn usb_export(host: &str) -> Result<UsbExport, String> {
    let key = crate::mesh::presence_token()?.ok_or("没有可用的配对认证")?;
    let ip = host.parse::<std::net::Ipv4Addr>().map_err(|_| "手机地址无效")?;
    query_usb_export((ip, 3241).into(), &key).ok_or_else(|| "手机 USB 共享信息未通过实时认证，请检查手机共享开关并刷新".into())
}

fn query_usb_export(address: SocketAddr, key: &[u8;32]) -> Option<UsbExport> {
    let mut stream=TcpStream::connect_timeout(&address,Duration::from_millis(900)).ok()?;
    stream.set_nodelay(true).ok()?;
    stream.set_read_timeout(Some(Duration::from_secs(2))).ok()?;
    stream.set_write_timeout(Some(Duration::from_secs(2))).ok()?;
    let nonce=*Uuid::new_v4().as_bytes();
    let auth=authenticator(key,b"USBLink USB export request v1\0",&nonce,&[]).finalize().into_bytes();
    stream.write_all(b"USBLINK4").ok()?;
    stream.write_all(&nonce).ok()?;
    stream.write_all(&auth).ok()?;
    let mut size=[0;4];stream.read_exact(&mut size).ok()?;
    let size=u32::from_be_bytes(size) as usize;
    if size==0 || size>2048{return None;}
    let mut payload=vec![0;size];let mut tag=[0;32];
    stream.read_exact(&mut payload).ok()?;stream.read_exact(&mut tag).ok()?;
    authenticator(key,b"USBLink USB export response v1\0",&nonce,&payload).verify_slice(&tag).ok()?;
    let value:UsbExport=serde_json::from_slice(&payload).ok()?;
    if !valid_usb_export(&value){return None;}
    Some(value)
}

fn valid_usb_export(value:&UsbExport)->bool {
    value.bus_id=="99-1" && value.vid_pid=="18d1:4ee7"
        && value.path.strip_prefix("/usblink/experimental/adb/").is_some_and(|id| Uuid::parse_str(id).is_ok())
        && !value.name.trim().is_empty() && value.name.chars().count()<=160 && !value.name.chars().any(char::is_control)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::TcpListener;

    fn android_test_key() -> [u8; 32] {
        use sha2::Digest;
        let mut hash = Sha256::new();
        hash.update(b"USBLink application presence v1\0");
        hash.update("0123456789abcdef".repeat(4).as_bytes());
        hash.finalize().into()
    }

    #[test]
    fn occupancy_preserves_legacy_metadata_and_blocks_only_other_owners() {
        let base=serde_json::json!({"enabled":true,"elapsedMs":0,"remainingMs":-1,"limitMinutes":0,"access":"unrestricted"});
        assert!(serde_json::from_value::<SharingInfo>(base.clone()).unwrap().occupancy.is_none());
        let local="a".repeat(64);
        for state in ["connecting","connected","releasing"] {
            let mut value:UsbOccupancy=serde_json::from_value(serde_json::json!({"state":state,"computerId":local,"computerName":"工作电脑"})).unwrap();
            value.sanitize();
            assert!(value.problem(Some(&local)).is_none(),"manual recovery by the same computer remains available");
            assert!(value.problem(Some(&"b".repeat(64))).unwrap().contains("工作电脑"));
        }
        let mut invalid:UsbOccupancy=serde_json::from_value(serde_json::json!({"state":"connected","computerId":"unverified","computerName":"fake"})).unwrap();
        invalid.sanitize();assert!(invalid.computer_name.is_none());assert!(invalid.problem(None).unwrap().contains("另一台电脑"));
        let free:UsbOccupancy=serde_json::from_value(serde_json::json!({"state":"free"})).unwrap();
        assert!(free.problem(None).is_none());
        let unknown:UsbOccupancy=serde_json::from_value(serde_json::json!({"state":"future"})).unwrap();
        assert!(unknown.problem(None).unwrap().contains("待确认"));
    }

    #[test]
    fn preparation_is_informational_and_legacy_metadata_still_parses() {
        let mut payload=serde_json::json!({"enabled":true,"elapsedMs":0,"remainingMs":-1,"limitMinutes":0,"access":"unrestricted"});
        let old:SharingInfo=serde_json::from_value(payload.clone()).unwrap();
        assert!(old.preparation_message().is_none());
        payload["sharingState"]=serde_json::json!("waiting_system");
        payload["preparation"]=serde_json::json!("正在等待系统网络防护就绪");
        let preparing:SharingInfo=serde_json::from_value(payload.clone()).unwrap();
        assert_eq!(preparing.preparation_message(),Some("正在等待系统网络防护就绪"));
        payload["sharingState"]=serde_json::json!("sharing");
        assert!(serde_json::from_value::<SharingInfo>(payload.clone()).unwrap().preparation_message().is_none());
        payload["sharingState"]=serde_json::json!("waiting_system");
        payload["preparation"]=serde_json::json!("untrusted\ntext");
        assert!(serde_json::from_value::<SharingInfo>(payload).unwrap().preparation_message().is_none());
    }

    #[test]
    fn android_and_windows_share_wire_vectors() {
        let key = android_test_key();
        let nonce = std::array::from_fn(|i| i as u8);
        let hex = |bytes: &[u8]| bytes.iter().map(|b| format!("{b:02x}")).collect::<String>();
        assert_eq!(
            hex(&key),
            "7e9a8a4e70233fa17d8b20a9cac62f594b4993e08b93b86ef7cf0ecfac3911e9"
        );
        assert_eq!(
            hex(&authenticator(&key, REQUEST, &nonce, &[])
                .finalize()
                .into_bytes()),
            "ed02256e94319d33347f2bfd42b3c26fff1fbb340ed2694fe1a2e07ed6f5c9eb"
        );
        let tag = authenticator(&key, RESPONSE, &nonce, &[5])
            .finalize()
            .into_bytes();
        assert_eq!(
            hex(&tag),
            "d07cecc77d74e12e65581e052bfc3f85543aaf511f3fb2a7c5fbb4de4a416af0"
        );
        assert_eq!(
            verify_response(&key, &nonce, 5, &tag),
            Some(Phase::AndroidReady)
        );
        assert_eq!(verify_response(&key, &nonce, 1, &tag), None);
    }

    #[test]
    fn desktop_owner_is_process_scoped_and_nonce_bound() {
        let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let address = listener.local_addr().unwrap();
        let server = std::thread::spawn(move || {
            for _ in 0..3 {
                let (mut stream, _) = listener.accept().unwrap();
                stream.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
                let mut magic = [0; 8];
                stream.read_exact(&mut magic).unwrap();
                assert_eq!(&magic, OWNER_MAGIC);
                let _ = respond_owner(&mut stream, &[7; 32]);
            }
        });
        let mut previous = None;
        for request in 0..3 {
            let nonce = *Uuid::new_v4().as_bytes();
            let key = if request == 2 { [8; 32] } else { [7; 32] };
            let mut stream = TcpStream::connect(address).unwrap();
            stream.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
            stream.write_all(OWNER_MAGIC).unwrap();
            stream.write_all(&nonce).unwrap();
            stream.write_all(&authenticator(&key, OWNER_REQUEST, &nonce, &[]).finalize().into_bytes()).unwrap();
            let mut payload = [0; 17];
            if request == 2 {
                assert!(stream.read_exact(&mut payload).is_err(), "Wrong key must not get an owner");
                continue;
            }
            let mut tag = [0; 32];
            stream.read_exact(&mut payload).unwrap();
            stream.read_exact(&mut tag).unwrap();
            assert!(authenticator(&key, OWNER_RESPONSE, &nonce, &payload).verify_slice(&tag).is_ok());
            assert!(authenticator(&key, OWNER_RESPONSE, &[0; 16], &payload).verify_slice(&tag).is_err());
            assert_ne!(&payload[..16], &[0; 16]);
            if let Some(old) = previous { assert_eq!(&payload[..16], old); }
            previous = Some(payload[..16].to_vec());
        }
        server.join().unwrap();
    }

    #[test]
    fn transport_observation_is_authenticated_and_tuple_bound() {
        let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let address = listener.local_addr().unwrap();
        let server = std::thread::spawn(move || {
            for request in 0..3 {
                let (mut stream, _) = listener.accept().unwrap();
                stream.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
                let mut magic = [0;8]; stream.read_exact(&mut magic).unwrap();
                assert_eq!(&magic, TRANSPORT_MAGIC);
                let result = respond_transport_with(&mut stream, &[7;32], |client, server| {
                    assert_eq!((client, server), (51001,3240));
                    assert_eq!(request, 0, "Invalid requests must never query the OS");
                    crate::transport_state::State::Gone
                });
                assert_eq!(result.is_ok(), request == 0);
            }
        });
        for request in 0..3 {
            let nonce = *Uuid::new_v4().as_bytes();
            let key = if request == 1 { [8;32] } else { [7;32] };
            let mut ports = [199,57,12,168];
            let tag = authenticator(&key, TRANSPORT_REQUEST, &nonce, &ports).finalize().into_bytes();
            if request == 2 { ports[0] ^= 1; }
            let mut stream = TcpStream::connect(address).unwrap();
            stream.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
            for data in [TRANSPORT_MAGIC.as_slice(), &nonce, &ports, &tag] { stream.write_all(data).unwrap(); }
            let mut payload = [0;18];
            if request > 0 { assert!(stream.read_exact(&mut payload).is_err()); continue; }
            let mut tag = [0;32];stream.read_exact(&mut payload).unwrap();stream.read_exact(&mut tag).unwrap();
            assert_eq!(payload[17], 2);
            assert_eq!(&payload[..16], instance());
            let signed = [ports.as_slice(),payload.as_slice()].concat();
            assert!(authenticator(&key,TRANSPORT_RESPONSE,&nonce,&signed).verify_slice(&tag).is_ok());
            assert!(authenticator(&key,TRANSPORT_RESPONSE,&[0;16],&signed).verify_slice(&tag).is_err());
            let mut other = signed.clone();other[0]^=1;
            assert!(authenticator(&key,TRANSPORT_RESPONSE,&nonce,&other).verify_slice(&tag).is_err());
        }
        server.join().unwrap();
    }

    #[test]
    #[ignore = "requires compiled experimental module host classes"]
    fn desktop_transport_java_interoperability() {
        let listener = TcpListener::bind(("127.0.0.1",0)).unwrap();
        listener.set_nonblocking(true).unwrap();
        let port = listener.local_addr().unwrap().port();
        let server = std::thread::spawn(move || {
            let deadline = std::time::Instant::now() + Duration::from_secs(8);
            while std::time::Instant::now() < deadline {
                if let Ok((mut stream,_)) = listener.accept() {
                    stream.set_nonblocking(false).unwrap();stream.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
                    let mut magic = [0;8];stream.read_exact(&mut magic).unwrap();
                    assert_eq!(&magic, TRANSPORT_MAGIC);
                    return respond_transport(&mut stream, &[7;32]);
                }
                std::thread::sleep(Duration::from_millis(10));
            }
            Err("Java did not connect".into())
        });
        let classes = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../mobile/build/usb-module/test-classes");
        let output = std::process::Command::new("java")
            .args(["-cp",classes.to_str().unwrap(),"io.usblink.mobile.DesktopOwnerTestMain","--query-transport",&port.to_string()])
            .output().unwrap();
        server.join().unwrap().unwrap();
        assert!(output.status.success(),"{}",String::from_utf8_lossy(&output.stderr));
    }

    #[test]
    #[ignore = "requires compiled experimental module host classes"]
    fn desktop_owner_java_interoperability() {
        let listener = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        listener.set_nonblocking(true).unwrap();
        let port = listener.local_addr().unwrap().port();
        let server = std::thread::spawn(move || {
            let deadline = std::time::Instant::now() + Duration::from_secs(8);
            while std::time::Instant::now() < deadline {
                if let Ok((mut stream, _)) = listener.accept() {
                    stream.set_nonblocking(false).unwrap();
                    stream.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
                    let mut magic = [0; 8]; stream.read_exact(&mut magic).unwrap();
                    assert_eq!(&magic, OWNER_MAGIC);
                    return respond_owner(&mut stream, &[7; 32]);
                }
                std::thread::sleep(Duration::from_millis(10));
            }
            Err("Java did not connect".into())
        });
        let classes = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../mobile/build/usb-module/test-classes");
        let output = std::process::Command::new("java")
            .args(["-cp", classes.to_str().unwrap(), "io.usblink.mobile.DesktopOwnerTestMain", "--query", &port.to_string()])
            .output().unwrap();
        server.join().unwrap().unwrap();
        assert!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
    }

    #[test]
    #[ignore = "requires mobile experimental module host classes; loopback only"]
    fn android_usb_metadata_java_interoperability() {
        use std::io::{BufRead,BufReader};
        use std::process::{Child,Command,Stdio};
        struct Fixture(Child);
        impl Drop for Fixture {fn drop(&mut self){let _=self.0.kill();let _=self.0.wait();}}
        let classes=std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../mobile/build/usb-module/test-classes");
        let mut fixture=Fixture(Command::new("java").args(["-cp",classes.to_str().unwrap(),"io.usblink.mobile.PresenceTestMain","--serve-usb"])
            .stdin(Stdio::piped()).stdout(Stdio::piped()).stderr(Stdio::inherit()).spawn().unwrap());
        let (sender,receiver)=std::sync::mpsc::channel();let output=fixture.0.stdout.take().unwrap();
        std::thread::spawn(move||{for line in BufReader::new(output).lines(){if sender.send(line.unwrap()).is_err(){break;}}});
        let port:u16=receiver.recv_timeout(Duration::from_secs(5)).unwrap().trim().parse().unwrap();
        let address=([127,0,0,1],port).into();let key=android_test_key();
        assert_eq!(query(address,&key),Some(Phase::AndroidUsbReady));
        let record=query_usb_export(address,&key).unwrap();
        assert_eq!(record.bus_id,"99-1");assert!(record.name.contains("测试手机"));
        assert_eq!(query_usb_export(address,&[0;32]),None);
        fixture.0.stdin.as_mut().unwrap().write_all(b"off\n").unwrap();
        assert_eq!(receiver.recv_timeout(Duration::from_secs(3)).unwrap(),"off");
        assert_eq!(query(address,&key),Some(Phase::AndroidUsbOff));
        assert_eq!(query_usb_export(address,&key),None);
    }

    #[test]
    #[ignore = "requires JDK and mobile/build/test-classes from mobile/scripts/build.ps1"]
    fn android_java_server_interoperates_with_windows_client() {
        use std::io::{BufRead, BufReader};
        use std::process::{Child, Command, Stdio};
        struct Fixture(Child);
        impl Drop for Fixture {
            fn drop(&mut self) {
                let _ = self.0.kill();
                let _ = self.0.wait();
            }
        }
        let classes =
            std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../mobile/build/test-classes");
        let mut fixture = Fixture(
            Command::new("java")
                .args([
                    "-cp",
                    classes.to_str().unwrap(),
                    "io.usblink.mobile.PresenceTestMain",
                    "--serve",
                ])
                .stdin(Stdio::piped())
                .stdout(Stdio::piped())
                .stderr(Stdio::inherit())
                .spawn()
                .unwrap(),
        );
        let (sender, receiver) = std::sync::mpsc::channel();
        let output = fixture.0.stdout.take().unwrap();
        std::thread::spawn(move || {
            for line in BufReader::new(output).lines() {
                if sender.send(line.unwrap()).is_err() {
                    break;
                }
            }
        });
        let port: u16 = receiver
            .recv_timeout(Duration::from_secs(8))
            .unwrap()
            .trim()
            .parse()
            .unwrap();
        let address = ([127, 0, 0, 1], port).into();
        assert_eq!(
            query(address, &android_test_key()),
            Some(Phase::AndroidReady)
        );
        assert_eq!(query(address, &[0; 32]), None);
        fixture
            .0
            .stdin
            .as_mut()
            .unwrap()
            .write_all(b"off\n")
            .unwrap();
        assert_eq!(
            receiver.recv_timeout(Duration::from_secs(3)).unwrap(),
            "off"
        );
        assert_eq!(query(address, &android_test_key()), Some(Phase::AndroidOff));
        fixture.0.kill().unwrap();
        fixture.0.wait().unwrap();
        assert_eq!(query(address, &android_test_key()), None);
    }

    #[test]
    fn real_socket_authenticates_each_phase_and_rejects_other_pairings() {
        for phase in [
            Phase::Ready,
            Phase::Preparing,
            Phase::Closing,
            Phase::Failed,
            Phase::AndroidOff,
            Phase::AndroidReady,
            Phase::AndroidPreparing,
            Phase::AndroidFailed,
            Phase::AndroidUsbOff,
            Phase::AndroidUsbReady,
            Phase::AndroidUsbPreparing,
            Phase::AndroidUsbFailed,
        ] {
            for same_key in [true, false] {
                let listener = TcpListener::bind("127.0.0.1:0").unwrap();
                let address = listener.local_addr().unwrap();
                let server = std::thread::spawn(move || {
                    let (mut stream, _) = listener.accept().unwrap();
                    let mut magic = [0; 8];
                    stream.read_exact(&mut magic).unwrap();
                    assert_eq!(&magic, MAGIC);
                    let result = respond(&mut stream, &[7; 32], || phase);
                    assert_eq!(result.is_ok(), same_key);
                });
                assert_eq!(
                    query(address, &[if same_key { 7 } else { 8 }; 32]),
                    same_key.then_some(phase)
                );
                server.join().unwrap();
            }
        }
    }

    #[test]
    fn rejects_replayed_modified_and_reflected_responses() {
        let key = [7; 32];
        let nonce = [1; 16];
        let tag = authenticator(&key, RESPONSE, &nonce, &[1])
            .finalize()
            .into_bytes();
        assert_eq!(verify_response(&key, &nonce, 1, &tag), Some(Phase::Ready));
        assert_eq!(verify_response(&key, &[2; 16], 1, &tag), None);
        assert_eq!(verify_response(&key, &nonce, 0, &tag), None);
        let reflected = authenticator(&key, REQUEST, &nonce, &[])
            .finalize()
            .into_bytes();
        assert_eq!(verify_response(&key, &nonce, 1, &reflected), None);
    }
}

//! VNT is a private transport for USBLink, not a VPN or a port forwarder.
//! Control messages arrive from the parent pipe. QUIC streams go only to
//! the fixed, authenticated loopback sink chosen by the parent at launch.
use anyhow::{Context, Result};
use quinn::{Connection, Endpoint, RecvStream, SendStream};
use serde::Deserialize;
use serde_json::json;
use std::{
    collections::HashMap,
    io::{self, BufRead, Write},
    net::{Ipv4Addr, SocketAddr},
    sync::Arc,
    time::Duration,
};
use tokio::{
    io::AsyncWriteExt,
    net::TcpStream,
    sync::{Mutex, mpsc},
    time::{interval, timeout},
};
use vnt_core::{
    api::VntApi,
    context::config::{Config, DeviceMode},
    log_manager::InstanceLog,
    network_info::RuntimeChangeManager,
};

const SERVER: &str = "tcp://vnt2.rustvnt.com:29872";
// Observed public self-signed cert. A rotation needs an explicit update.
const PIN: &str = "finger:7478a5922f182e0374a8f2a50987e06cbf6046374dbed4a86ebf013bb3283868";
const SETUP: Duration = Duration::from_secs(6);
#[derive(Deserialize)]
struct Init {
    group: String,
    password: String,
    node: String,
    port: u16,
    ticket: String,
    relay: bool,
}
#[derive(Deserialize)]
struct Dial {
    ip: Ipv4Addr,
    id: u64,
}
#[derive(Clone)]
struct Sink {
    port: u16,
    ticket: [u8; 32],
}
type Pool = HashMap<Ipv4Addr, Arc<Mutex<Option<Connection>>>>;

async fn pump(
    sink: Sink,
    ip: Ipv4Addr,
    id: u64,
    mut send: SendStream,
    mut recv: RecvStream,
) -> Result<()> {
    let mut tcp = timeout(SETUP, TcpStream::connect((Ipv4Addr::LOCALHOST, sink.port))).await??;
    tcp.set_nodelay(true)?;
    let mut header = [0u8; 44];
    header[..32].copy_from_slice(&sink.ticket);
    header[32..36].copy_from_slice(&ip.octets());
    header[36..].copy_from_slice(&id.to_be_bytes());
    tcp.write_all(&header).await?;
    let (mut reader, mut writer) = tcp.split();
    let tx = async {
        tokio::io::copy(&mut reader, &mut send).await?;
        send.finish()?;
        Ok::<_, anyhow::Error>(())
    };
    let rx = async {
        tokio::io::copy(&mut recv, &mut writer).await?;
        writer.shutdown().await?;
        Ok::<_, anyhow::Error>(())
    };
    tokio::pin!(tx, rx);
    tokio::select! {
        result=&mut tx=>{result?;timeout(Duration::from_secs(4),rx).await??;}
        result=&mut rx=>{result?;timeout(Duration::from_secs(4),tx).await??;}
    }
    Ok(())
}

async fn serve(sink: Sink, incoming: quinn::Incoming) -> Result<()> {
    let conn = timeout(SETUP, incoming).await??;
    let std::net::IpAddr::V4(ip) = conn.remote_address().ip() else {
        return Ok(());
    };
    while let Ok((tx, rx)) = conn.accept_bi().await {
        let sink = sink.clone();
        tokio::spawn(async move {
            let _ = pump(sink, ip, 0, tx, rx).await;
        });
    }
    Ok(())
}

async fn dial(
    ep: Endpoint,
    sink: Sink,
    slot: Arc<Mutex<Option<Connection>>>,
    cmd: Dial,
) -> Result<()> {
    let (tx, rx) = timeout(SETUP, async {
        let mut cached = slot.lock().await;
        if cached.as_ref().is_none_or(|c| c.close_reason().is_some()) {
            *cached = Some(
                ep.connect(SocketAddr::new(cmd.ip.into(), 10000), "localhost")?
                    .await?,
            );
        }
        let conn = cached.as_ref().context("no peer")?;
        Ok::<_, anyhow::Error>(conn.open_bi().await?)
    })
    .await??;
    pump(sink, cmd.ip, cmd.id, tx, rx).await
}

fn paths(api: &VntApi) -> (bool, HashMap<Ipv4Addr, &'static str>) {
    let mut peers = HashMap::new();
    let mut online = false;
    let local = api.network().map(|v| v.ip);
    for server in api.server_node_list().into_iter().filter(|s| s.connected) {
        online = true;
        for (ip, peer) in server.client_map {
            if peer.online && Some(ip) != local {
                peers.insert(ip, "internet-relay");
            }
        }
    }
    for (ip, _) in api.route_table() {
        if Some(ip) == local {
            continue;
        }
        if let Some(route) = api.find_route(&ip) {
            peers.insert(
                ip,
                if route.is_direct() {
                    "internet"
                } else {
                    "internet-relay"
                },
            );
        }
    }
    (online, peers)
}

async fn run(init: Init, mut commands: mpsc::Receiver<Dial>) -> Result<()> {
    let mut ticket = [0; 32];
    hex::decode_to_slice(&init.ticket, &mut ticket)?;
    let sink = Sink {
        port: init.port,
        ticket,
    };
    let cfg = Config {
        network_code: init.group,
        device_name: format!("usb-{}", &init.node[..10]),
        device_id: init.node,
        password: Some(init.password),
        device_mode: DeviceMode::No,
        no_nat: true,
        no_broadcast: true,
        no_punch: init.relay,
        server_addr: vec![SERVER.parse().map_err(anyhow::Error::msg)?],
        cert_mode: PIN.parse().map_err(anyhow::Error::msg)?,
        ..Config::default()
    };
    let mut manager =
        RuntimeChangeManager::new(cfg, None, Arc::new(InstanceLog::new("USBLink"))).await?;
    let api = manager.api().context("no api")?;
    let endpoint = api.stream_endpoint().context("no endpoint")?;
    let mut tick = interval(Duration::from_secs(2));
    let mut pool = Pool::new();
    let mut peers = HashMap::new();
    loop {
        tokio::select! {
            _=tick.tick()=>{
                let online;
                (online,peers)=paths(&api);
                pool.retain(|ip,_|peers.contains_key(ip));
                let address=api.network().map(|v|v.ip);
                writeln!(io::stdout(),"{}",json!({"online":online && address.is_some(),"ip":address,"peers":peers}))?;
            }
            Some(next)=endpoint.accept()=>{
                let sink=sink.clone();
                tokio::spawn(async move{let _=serve(sink,next).await;});
            }
            command=commands.recv()=>{
                let Some(cmd)=command else{break};
                if cmd.id==0 || !peers.contains_key(&cmd.ip){continue}
                let slot=pool.entry(cmd.ip).or_default().clone();
                let (ep,sink)=(endpoint.clone(),sink.clone());
                tokio::spawn(async move{let _=dial(ep,sink,slot,cmd).await;});
            }
        }
    }
    endpoint.close(0u32.into(), b"");
    manager.stop().await;
    Ok(())
}

#[tokio::main(worker_threads = 3)]
async fn main() {
    let mut first = String::new();
    if io::stdin().read_line(&mut first).is_err() {
        return;
    }
    let Ok(init) = serde_json::from_str::<Init>(&first) else {
        return;
    };
    if ![(&init.node, 32), (&init.group, 32), (&init.password, 64)]
        .iter()
        .all(|(s, n)| s.len() == *n && s.bytes().all(|b| b.is_ascii_hexdigit()))
    {
        return;
    }
    drop(first);
    let (tx, rx) = mpsc::channel(128);
    std::thread::spawn(move || {
        for line in io::stdin().lock().lines().map_while(Result::ok) {
            let Ok(cmd) = serde_json::from_str::<Dial>(&line) else {
                continue;
            };
            if tx.blocking_send(cmd).is_err() {
                break;
            }
        }
        // A stopped or killed parent must not leave a network service alive,
        // even while the server is unreachable during startup.
        std::process::exit(0);
    });
    if run(init, rx).await.is_err() {
        std::process::exit(2)
    }
}

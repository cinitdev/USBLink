package io.usblink.mobile;

import java.nio.file.*;
import java.util.*;

public final class SharingModeTestMain {
    private static int checks;
    private static void check(boolean ok,String message){checks++;if(!ok)throw new AssertionError(message);}
    public static void main(String[] args)throws Exception {
        Discovery discovery=new Discovery();
        try(MeshObservationTestMain.Fixture f=new MeshObservationTestMain.Fixture(discovery)){
            String code=f.mesh.pairingCode();
            check(f.mesh.sharingMode().equals("auto"),"Upgrades retain automatic cross-network mode");
            f.mesh.setSharingMode("lan");
            check(f.starts==0 && !discovery.listening,"Changing mode while off must not connect");
            check(new MeshManager(f.dir,f.dir).sharingMode().equals("lan"),"Mode persists independently across reboot");
            check(f.mesh.pairingCode().equals(code),"Mode does not change pairing code");
            try{f.mesh.setSharingMode("internet-any");throw new AssertionError("invalid mode accepted");}catch(java.io.IOException expected){checks++;}
            f.rpc="timeout";f.start();
            check(discovery.listening && discovery.address==null && f.mesh.localIp()==null,"Discovery starts before DHCP or RPC success");
            f.mesh.tick();
            check(discovery.listening,"Cold RPC failure cannot close the discovery bootstrap");
            String config=Files.readString(f.dir.resolve("mesh.toml"));
            for(String prohibited:new String[]{"[[peer]]",MeshProfile.DEFAULT_RELAY,MeshProfile.FALLBACK_RELAY,"0.0.0.0:11010","udp://"})check(!config.contains(prohibited),"LAN config excludes "+prohibited);
            for(String required:new String[]{"tcp://192.168.1.3:11010","stun_servers = []","stun_servers_v6 = []","disable_p2p = true","p2p_only = true","disable_tcp_hole_punching = true","disable_udp_hole_punching = true","disable_upnp = true"})check(config.contains(required),"LAN config includes "+required);
            check(config.contains("latency_first = false"),"LAN mode cannot prefer an indirect route over its direct peer");
            check(!f.mesh.allowsPeer("10.126.126.9"),"Unknown path cannot enter LAN-only sharing");
            f.rpc="no-relay";f.mesh.tick();
            check(f.mesh.localIp()!=null && discovery.listening,"Local network readiness never waits for public relay");
            Map<String,Object> observedRoute=Json.map("peer_id",9,"next_hop_peer_id",9,"cost",1,"ipv4_addr",Json.map("address",Json.map("addr",0x0a7e7e09)));
            Map<String,Object> observedConn=Json.map("is_closed",false,"tunnel",Json.map("remote_addr",Json.map("url","tcp://192.168.1.4:1234")));
            f.details=Json.stringify(List.of(Json.map("route",observedRoute,"peer",Json.map("conns",List.of(observedConn)))));f.mesh.tick();
            check(f.mesh.allowsPeer("10.126.126.9"),"A fresh matching LAN endpoint permits the correct peer");
            observedRoute.put("peer_id",10);observedRoute.put("next_hop_peer_id",10);
            f.details=Json.stringify(List.of(Json.map("route",observedRoute,"peer",Json.map("conns",List.of(observedConn)))));f.mesh.tick();
            check(!f.mesh.allowsPeer("10.126.126.9"),"Reused virtual IP cannot inherit another peer's LAN authorization");
            f.mesh.setSharingMode("auto");
            check(!((Process)f.child).isAlive() && !discovery.listening,"Mode change stops old network before replacement");
            f.mesh.tick();check(f.starts==2,"Next observation starts the selected network once");
            check(Files.readString(f.dir.resolve("mesh.toml")).contains(MeshProfile.DEFAULT_RELAY),"Automatic mode retains configured relays");
            check(Files.readString(f.dir.resolve("mesh.toml")).contains("latency_first = false"),"Automatic mode must prefer its direct peer over a lower-latency relay route");
            observedRoute.put("peer_id",9);observedRoute.put("next_hop_peer_id",9);
            observedRoute.put("cost_latency_first",2);observedRoute.put("next_hop_peer_id_latency_first",99);
            f.details=Json.stringify(List.of(Json.map("route",observedRoute,"peer",Json.map("conns",List.of(observedConn)))));f.mesh.tick();
            Map<String,Object> peer=Json.object(((List<?>)f.mesh.status().get("peers")).get(0));
            check("lan".equals(peer.get("path")),"Automatic mode displays the configured direct route despite a competing latency-first relay");
            check(f.mesh.pairingCode().equals(code),"Round trip preserves exact pairing");
            f.mesh.setEnabled(false);check(!discovery.listening,"Switching sharing off closes discovery");
        }
        failedSwitch();controllerSwitch();paths();
        System.out.println("PASS: "+checks+" sharing-mode checks");
    }
    private static void failedSwitch()throws Exception {
        try(MeshObservationTestMain.Fixture f=new MeshObservationTestMain.Fixture(new Discovery())){
            f.ready();f.child.refuseStop=true;
            try{f.mesh.setSharingMode("lan");throw new AssertionError("stuck old network accepted");}catch(java.io.IOException expected){checks++;}
            check(Boolean.TRUE.equals(f.mesh.status().get("modeBlocked")) && !f.mesh.allowsPeer("10.126.126.9"),"Incomplete switch denies new sharing");
            check(new MeshManager(f.dir,f.dir).sharingMode().equals("lan"),"Failed switch never restores wider preference on reboot");
            f.mesh.setEnabled(true);f.mesh.tick();check(f.starts==1,"Observation cannot retry a failed mode switch");
            f.child.refuseStop=false;f.mesh.setSharingMode("lan");
            check(!Boolean.TRUE.equals(f.mesh.status().get("modeBlocked")),"Explicit retry may complete cleanup");
        }
    }
    private static void controllerSwitch()throws Exception {
        try(MeshObservationTestMain.Fixture f=new MeshObservationTestMain.Fixture(new Discovery())){
            TestMain.FakePlatform phone=new TestMain.FakePlatform();phone.port=32123;
            AdbdRootControllerTestMain.Transport transport=new AdbdRootControllerTestMain.Transport();
            try(Controller controller=new Controller(phone,f.mesh,new SharingStore(f.dir,3),transport,0)){
                controller.handle("set-sharing",Json.map("enabled",true));controller.tick();controller.tick();
                controller.handle("set-sharing-limit",Json.map("minutes",30));
                byte[] before=Files.readAllBytes(f.dir.resolve("sharing.json"));int starts=phone.starts;int stopped=transport.stops;
                controller.handle("set-sharing-mode",Json.map("mode","lan"));
                check(Arrays.equals(before,Files.readAllBytes(f.dir.resolve("sharing.json"))),"Mode preserves sharing preference and exact deadline");
                check(phone.starts==starts && transport.stops>stopped,"Mode ends sessions without restarting adbd");
            }
        }
    }
    private static void paths(){
        List<LanDiscovery.Subnet> local=List.of(new LanDiscovery.Subnet(MeshPaths.bytes("192.168.1.2"),24));
        Map<String,Object> route=Json.map("peer_id",2,"next_hop_peer_id",2,"cost",1,"next_hop_peer_id_latency_first",2,"cost_latency_first",1,"ipv4_addr",Json.map("address",Json.map("addr",0x0a000002)));
        Map<String,Object> conn=Json.map("is_closed",false,"conn_id","00000001-0000-0002-0000-000300000004","tunnel",Json.map("remote_addr",Json.map("url","tcp://192.168.1.3:11010")));
        Map<String,Object> peer=Json.map("conns",List.of(conn),"default_conn_id",Json.map("part1",1,"part2",2,"part3",3,"part4",4));
        List<Object> data=List.of(Json.map("route",route,"peer",peer));
        check(MeshPaths.observe(data,local).get("10.0.0.2").equals("lan"),"Selected local endpoint identifies LAN");
        route.put("cost_latency_first",2);route.put("next_hop_peer_id_latency_first",3);
        check(MeshPaths.observe(data,local).get("10.0.0.2").equals("relay"),"Connected direct socket cannot hide selected relay route");
        check(MeshPaths.observe(data,local,false).get("10.0.0.2").equals("lan"),"LAN mode observes its own shortest-hop route policy");
        route.put("cost_latency_first",1);route.put("next_hop_peer_id_latency_first",2);
        conn.put("tunnel",Json.map("resolved_remote_addr",Json.map("url","udp://8.8.8.8:12345")));
        check(MeshPaths.observe(data,local).get("10.0.0.2").equals("internet"),"Public endpoint identifies Internet direct");
        conn.put("is_closed",true);check(MeshPaths.observe(data,local).get("10.0.0.2").equals("unknown"),"Closed connection cannot claim path");
        check(MeshPaths.observe(Json.map(),local).isEmpty(),"Unknown schema cannot invent a path");
    }
    private static final class Discovery implements LocalDiscovery {
        boolean listening;String address;
        public void configure(MeshProfile p,String address){listening=true;this.address=address;}
        public Map<String,Object> status(){return Json.map("listening",listening);}
        public List<LanDiscovery.Subnet> networks(){return List.of(new LanDiscovery.Subnet(MeshPaths.bytes("192.168.1.3"),24));}
        public void close(){listening=false;}
    }
}

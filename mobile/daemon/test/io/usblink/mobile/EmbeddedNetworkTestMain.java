package io.usblink.mobile;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;
import java.util.concurrent.atomic.AtomicInteger;

/** Drive the real parent pipe with a child that verifies the selected transport. */
public final class EmbeddedNetworkTestMain {
    private static void check(boolean result,String message){if(!result)throw new AssertionError(message);}
    public static void main(String[] args)throws Exception{
        if(args.length>0){respond(args[0]);return;}
        Path state=Files.createTempDirectory("usblink-network-");
        AtomicInteger starts=new AtomicInteger();
        EmbeddedNetwork net=new EmbeddedNetwork(state,"Phone",()->{
            int index=starts.getAndIncrement();
            return new ProcessBuilder(Paths.get(System.getProperty("java.home"),"bin","java").toString(),
                "-cp",System.getProperty("java.class.path"),EmbeddedNetworkTestMain.class.getName(),
                index==0?"vnt":index==1?"easytier":"lan").start();
        });
        try {
            String code=net.create();
            net.tick();
            check(starts.get()==0 && net.localIp()==null,"off started network");
            check("vnt".equals(net.status().get("engine")),"VNT is default");
            net.setEnabled(true);waitFor(net);
            check(net.allowsPeer("127.45.1.2") && !net.allowsPeer("127.45.1.3"),"unverified peer");
            check(Double.valueOf(32.75).equals(latency(net,0)),"VNT relay latency missing");
            check(latency(net,1)==null && latency(net,2)==null && latency(net,3)==null,"invalid or absent latency displayed");
            try {net.setEngine("easytier");throw new AssertionError("live switch");}
            catch(IOException expected){check(starts.get()==1,"active engine replaced");}
            net.setEnabled(false);
            net.setEngine("easytier");
            check(starts.get()==1 && net.localIp()==null,"switch connected while off");
            net.setEnabled(true);waitFor(net);
            check(net.pairingCode().equals(code) && starts.get()==2,"pairing changed on switch");
            check(Double.valueOf(17.0).equals(latency(net,0)),"EasyTier latency missing");
            net.setSharingMode("lan");waitFor(net);
            check("LAN".equals(net.status().get("backend")) && !net.allowsPeer("127.45.1.2"),"remote admitted in LAN mode");
            check(Double.valueOf(1.25).equals(latency(net,0)),"LAN latency missing");
            net.setEnabled(false);net.tick();
            check(starts.get()==3 && net.localIp()==null,"off restarted network");
            EmbeddedNetwork restored=reopen(state);
            check(restored.sharingMode().equals("lan") && "easytier".equals(restored.status().get("engine")),"selection lost");
            Files.writeString(StateLayout.file(state,"network-mode.json"),"{\"mode\":\"lan\",\"engine\":\"tailscale\"}");
            EmbeddedNetwork upgraded=reopen(state);
            check("vnt".equals(upgraded.status().get("engine")) && upgraded.sharingMode().equals("lan") && upgraded.pairingCode().equals(code),"old preference did not migrate safely");
            try{upgraded.setEngine("invalid");throw new AssertionError("invalid engine accepted");}catch(IOException expected){}
            System.out.println("PASS: VNT default, EasyTier option, migration, LAN isolation, peer latency, stop");
        } finally {net.stop();}
    }
    private static EmbeddedNetwork reopen(Path state)throws Exception {
        return new EmbeddedNetwork(state,"Phone",()->{throw new AssertionError("unexpected launch");});
    }
    private static Object latency(EmbeddedNetwork net,int index){
        return Json.object(((List<?>)net.status().get("peers")).get(index)).get("latency");
    }
    private static void waitFor(EmbeddedNetwork net)throws Exception{
        net.tick();
        for(int i=0;i<100 && net.localIp()==null;i++)Thread.sleep(40);
        check("127.43.1.2".equals(net.localIp()),"no fresh bridge response");
    }
    private static void respond(String expected)throws Exception{
        BufferedReader in=new BufferedReader(new InputStreamReader(System.in,StandardCharsets.UTF_8));
        Map<String,Object> config=Json.object(Json.parse(in.readLine()));
        boolean lan=Boolean.TRUE.equals(config.get("lanOnly"));
        check(expected.equals(lan?"lan":config.get("engine")),"wrong engine selected");
        check(Base64.getDecoder().decode(Json.string(config,"key")).length==32,"invalid pair key");
        boolean vnt=expected.equals("vnt");
        Map<String,Object> desktop=Json.map("name","Desktop","ip","127.45.1.2","id","desktop","path",vnt?"internet-relay":"internet");
        if(vnt)desktop.put("latencyMs",32.75);
        else desktop.put("latencyMs",17);
        System.out.println(Json.stringify(Json.map("ip","127.43.1.2","address","","backend",lan?"LAN":"Running","lan",true,
            "peers",Arrays.asList(desktop,
                Json.map("name","Old","ip","127.45.1.4","id","old","path","internet"),
                Json.map("name","Bad","ip","127.45.1.5","id","bad","path","internet","latencyMs",-1),
                Json.map("name","Invalid","ip","127.45.1.6","id","invalid","path","internet","latencyMs","20 ms"),
                Json.map("name","Local","ip","127.45.1.7","id","local","path","lan","latencyMs",1.25)))));
        in.readLine();
    }
}

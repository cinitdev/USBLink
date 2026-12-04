package io.usblink.mobile;

import java.io.IOException;
import java.nio.file.Files;
import java.util.Collections;
import java.util.List;
import java.util.Map;

/** Root failures must not rewrite sharing intent, tear down the mesh, or replay an attach. */
public final class AdbdRootControllerTestMain {
    static int checks;
    static void check(boolean ok,String why){checks++;if(!ok)throw new AssertionError(why);}
    static final class Phone implements Platform {
        boolean active,owned,fail,restoreFailure;int changes,restores,tcpStops;
        public Map<String,Object> device(){return Json.map("name","Test");}
        public void recoverTcp(){}
        public void startTcp(){}
        public int tcpPort(){return 27184;}
        public void stopTcp(){tcpStops++;}
        public void openDebugSettings(){}
        public void requireUsbDebugging(){}
        public Map<String,Object> adbRoot(boolean refresh){return Json.map("state",active?(owned?"on":"external"):"off","active",active,"owned",owned,"enabled",owned,"supported",!active||owned,"provider","ksu","problem",null);}
        public void setAdbdRoot(boolean enabled)throws IOException {changes++;if(fail)throw new IOException("模拟权限切换失败");active=enabled;owned=enabled;}
        public void restoreAdbdRoot()throws IOException {restores++;if(restoreFailure)throw new IOException("模拟权限恢复失败");active=false;owned=false;}
    }
    static final class Transport implements SharingTransport {
        boolean active;int stops,configures;
        public void configure(String kind,String ip,int port,int target){active=true;configures++;}
        public boolean active(String kind){return active;}
        public int boundPort(String kind){return 3240;}
        public void stopAll(){active=false;stops++;}
        public void disconnect(String id){}
        public List<Map<String,Object>> snapshot(){return Collections.emptyList();}
        public void close(){active=false;}
    }
    public static void main(String[] args)throws Exception {
        Phone phone=new Phone();TestMain.FakeMesh mesh=new TestMain.FakeMesh();mesh.ip="127.0.0.1";
        SharingStore store=new SharingStore(Files.createTempDirectory("root-controller-"),3);
        Transport transport=new Transport();Controller c=new Controller(phone,mesh,store,transport,0);
        try {
            c.handle("set-sharing",Json.map("enabled",true));
            int stops=transport.stops,networkStops=mesh.pauses;
            for(int i=0;i<3;i++)c.handle("get-adbd-root",Json.map());
            check(phone.changes==0&&transport.stops==stops,"observing root does not interrupt a mount");
            phone.active=true;phone.owned=false;
            for(boolean value:new boolean[]{false,true}) {
                try{c.handle("set-adbd-root",Json.map("enabled",value));throw new AssertionError("external takeover");}catch(IOException expected){}
            }
            check(phone.changes==0&&transport.stops==stops,"external root is rejected before transport mutation");
            phone.active=false;phone.fail=true;
            try{c.handle("set-adbd-root",Json.map("enabled",true));throw new AssertionError("failed root reported success");}catch(IOException expected){}
            check(phone.changes==1&&store.load(),"failed root submits once and preserves sharing preference");
            check(mesh.requested&&mesh.pauses==networkStops&&phone.tcpStops==0,"root error does not stop mesh or restore TCP configuration");
            c.tick();check(transport.active&&Json.object(c.status().get("sharing")).get("state").equals("sharing"),"ordinary sharing becomes ready again after root failure");
            phone.fail=false;c.handle("set-adbd-root",Json.map("enabled",true));c.tick();
            check(phone.active&&phone.owned&&store.load()&&mesh.requested,"root and sharing have separate preferences");
            c.handle("set-adbd-root",Json.map("enabled",false));c.tick();
            check(!phone.active&&transport.active&&store.load(),"off restores ordinary sharing without changing intent");
            phone.restoreFailure=true;
        } finally {c.close();}
        check(phone.restores==1&&phone.tcpStops==1&&!mesh.requested,"shutdown attempts TCP and mesh cleanup even if root restoration fails");
        System.out.println("PASS: "+checks+" controller Root/sharing isolation checks");
    }
}

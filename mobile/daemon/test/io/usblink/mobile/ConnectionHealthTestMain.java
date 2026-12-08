package io.usblink.mobile;

import java.nio.file.*;
import java.util.*;

public final class ConnectionHealthTestMain {
    static int checks;
    static void check(boolean value,String name){checks++;if(!value)throw new AssertionError(name);}
    static List<?> rows(Map<String,Object> page){return (List<?>)page.get("entries");}
    public static void main(String[] args)throws Exception {
        Path dir=Files.createTempDirectory("usblink-events-");
        try(ConnectionEvents events=new ConnectionEvents(dir,JdbcHistoryDatabase::new)) {
            for(int i=0;i<205;i++)events.record(i==0?"root":"connection","CONNECTED","10.0.0.2");
            Map<String,Object> page=events.page(Json.map());
            check(((Number)page.get("count")).intValue()==200 && rows(page).size()==50,"200 retained / 50 per page");
            long cursor=((Number)Json.object(rows(page).get(49)).get("id")).longValue();
            Map<String,Object> older=events.page(Json.map("epoch",page.get("epoch"),"before",cursor));
            check(rows(older).size()==50 && ((Number)Json.object(rows(older).get(0)).get("id")).longValue()==cursor-1,"stable older cursor");
            events.record("root","ROOT_ENABLED","");
            check(rows(events.page(Json.map("filter","root"))).size()==1,"filter searches full retention");
            check(events.page(Json.map()).get("count").equals(200),"retention after insert");
        }
        try(ConnectionEvents events=new ConnectionEvents(dir,JdbcHistoryDatabase::new)) {
            check(rows(events.page(Json.map("filter","root"))).size()==1,"SQLite survives reopen");
            Map<String,Object> page=events.page(Json.map());Object epoch=page.get("epoch");
            events.clear();events.record("connection","CONNECTED","not-an-address-secret");
            check(Json.object(rows(events.page(Json.map())).get(0)).get("peer").equals(""),"only IP peers are stored");
            try{events.page(Json.map("epoch",epoch,"before",100));throw new AssertionError("stale cursor accepted");}catch(IllegalArgumentException expected){checks++;}
        }
        try(ConnectionEvents events=new ConnectionEvents(dir,JdbcHistoryDatabase::new)) {
            check(((Number)events.summary().get("count")).intValue()==1,"clear cannot resurrect queued old records");
        }
        try(ConnectionEvents failed=new ConnectionEvents(dir,path->{throw new java.io.IOException("test denied");})) {
            failed.record("service","SERVICE_STARTED","");check(rows(failed.page(Json.map())).size()==1 && !failed.summary().get("problem").equals(""),"storage failure stays nonfatal and visible");
        }
        check(MeshManager.path("p2p").equals("direct") && MeshManager.path("relay(2)").equals("relay") && MeshManager.path("1").equals("unknown"),"explicit path evidence only");
        check(MeshManager.latency("NaN")==null && MeshManager.latency("-")==null && MeshManager.latency("-1")==null && MeshManager.latency("12.4")==12.4,"invalid latency stays unknown");
        Map<String,Object> snapshot=Json.map("version","0.3.39","device",Json.map("sdk",35,"serial","SECRET-SERIAL"),"sharing",Json.map("enabled",true,"active",true),
            "mesh",Json.map("configured",true,"running",true,"observedAt",System.currentTimeMillis()-20000,"secret","SECRET-KEY"),"debug",Json.map("enabled",true),"sessions",List.of(Json.map("peer","10.0.0.2")),"history",Json.map());
        Map<String,Object> report=Diagnostics.report(snapshot,Json.map("usbDebugging",true,"authentication",true,"selinux","enforcing","adbdUid",2000),Json.map("entries",List.of(Json.map("at",1,"code","CONNECTED","peer","10.0.0.2"))));
        String text=Diagnostics.text(report);
        check(!text.contains("SECRET")&&!text.contains("10.0.0.2") && text.contains("电脑 1"),"report allow-list removes secrets and address");
        check(((List<?>)report.get("checks")).stream().anyMatch(value->{Map<String,Object> row=Json.object(value);return row.get("title").equals("设备网络")&&row.get("state").equals("unknown");}),"stale network is not successful diagnosis");
        Map<String,Object> localNetwork=Json.object(snapshot.get("mesh"));localNetwork.put("observedAt",System.currentTimeMillis());localNetwork.put("relayConnected",false);
        String offline=Diagnostics.text(Diagnostics.report(snapshot,Json.map(),Json.map()));
        check(offline.contains("公共中继未连接") && !offline.contains("握手成功"),"Offline network never invents a public relay handshake");
        AdbdRootControllerTestMain.Phone phone=new AdbdRootControllerTestMain.Phone();TestMain.FakeMesh mesh=new TestMain.FakeMesh();
        AdbdRootControllerTestMain.Transport transport=new AdbdRootControllerTestMain.Transport();
        try(Controller controller=new Controller(phone,mesh,new SharingStore(dir,3),transport,0)) {
            int stops=transport.stops;controller.handle("diagnostics",Json.map());
            check(phone.changes==0 && phone.tcpStops==0 && transport.stops==stops && !mesh.requested,"diagnosis never enables/restarts/reconnects");
        }
        System.out.println("PASS: "+checks+" connection health checks");
    }
}

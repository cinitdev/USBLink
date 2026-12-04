package io.usblink.mobile;

import java.nio.file.*;
import java.security.*;
import java.security.spec.ECGenParameterSpec;
import java.nio.charset.StandardCharsets;
import java.util.*;
import java.util.function.BooleanSupplier;

public final class SharingAccessTestMain {
    static int checks;
    static void check(boolean value,String message){checks++;if(!value)throw new AssertionError(message);}
    static final class Clock implements Platform {
        long wall=1795000000000L,elapsed=50000;String boot="boot-a";
        public long wallMillis(){return wall;}public long elapsedMillis(){return elapsed;}public String bootIdentity(){return boot;}
        void advance(long ms){wall+=ms;elapsed+=ms;}
        public Map<String,Object> device(){return Json.map("name","test");}
        public void recoverTcp(){}public void startTcp(){}public int tcpPort(){return 27184;}public void stopTcp(){}public void openDebugSettings(){}public void requireUsbDebugging(){}
    }
    public static void main(String[] args)throws Exception {
        if(args.length==1) {
            Map<String,Object> fixture=Json.object(Json.parse(Files.readString(Paths.get(args[0]))));byte[] nonce=new byte[16];Arrays.fill(nonce,(byte)9);
            check(ComputerIdentity.verify(nonce,new byte[]{1,2,12,(byte)168},Base64.getDecoder().decode(Json.string(fixture,"payload")),Base64.getDecoder().decode(Json.string(fixture,"signature")),"10.0.0.2","10.0.0.3")!=null,"Windows Rust signature verifies on Java");
        }
        Clock clock=new Clock();SharingSchedule schedule=new SharingSchedule(clock,Json.map(),false);schedule.limit(1);schedule.toggle(true);
        check(schedule.remaining()==60000,"limit starts on enable");clock.advance(20000);
        Path root=Files.createTempDirectory("usblink-access-");SharingStore store=new SharingStore(root,3);store.save(true,schedule.data());
        SharingStore reopened=new SharingStore(root,3);check(reopened.load(),"sharing enabled persisted");schedule=new SharingSchedule(clock,reopened.timing(),true);
        check(schedule.remaining()==40000 && schedule.elapsed()==20000,"restart keeps deadline and elapsed");
        clock.boot="boot-b";clock.elapsed=2000;clock.wall+=10000;
        schedule=new SharingSchedule(clock,reopened.timing(),true);check(schedule.remaining()==30000,"phone reboot cannot renew deadline");
        clock.advance(31000);check(schedule.expired()&&!schedule.permits(),"deadline blocks admission without controller tick");
        schedule.expire();check(Boolean.TRUE.equals(schedule.status().get("expired")),"expired status remains visible");schedule.toggle(true);check(schedule.remaining()==60000,"manual enable begins a new period");
        clock.wall-=10000;check(schedule.expired(),"backwards clock fails closed");
        schedule.toggle(false);schedule.limit(0);schedule.toggle(true);clock.advance(100000);check(schedule.remaining()==-1&&schedule.permits(),"unlimited is allowed");
        schedule.limit(2);check(schedule.remaining()==120000,"editing restarts remaining only");schedule.limit(0);check(schedule.remaining()==-1,"cancel limit keeps sharing");

        try(ComputerAccess access=new ComputerAccess(root,JdbcHistoryDatabase::new)) {
            ComputerIdentity a=new ComputerIdentity("a".repeat(64),"Laptop","10.0.0.2"),b=new ComputerIdentity("b".repeat(64),"Laptop","10.0.0.2");
            BooleanSupplier permit=access.permit(a);check(permit.getAsBoolean(),"default unrestricted");access.setEnabled(true);
            check(!permit.getAsBoolean()&&!access.permit(null).getAsBoolean(),"enabling revokes pending and unverified sessions");
            access.edit(Json.map("identity",a.id,"decision","allowed","remark","我的电脑"));check(permit.getAsBoolean(),"approval unlocks existing guard");
            check(!access.permit(b).getAsBoolean(),"same IP and name cannot inherit approval");
            check(access.permit(new ComputerIdentity(a.id,"Renamed","10.0.0.9")).getAsBoolean(),"identity survives name and IP change");
            access.edit(Json.map("identity",a.id,"decision","blocked","remark","我的电脑"));check(!permit.getAsBoolean(),"block revokes active guard");
            check(((List<?>)access.page(Json.map("query","我的电脑")).get("entries")).size()==1,"search remarks");
        }
        try(ComputerAccess access=new ComputerAccess(root,JdbcHistoryDatabase::new)) {
            check(Boolean.TRUE.equals(access.summary().get("enabled"))&&!access.permit(new ComputerIdentity("a".repeat(64),"Laptop","10.0.0.2")).getAsBoolean(),"block persists across restart");
            for(int i=0;i<70;i++){String id=String.format("%064x",i);access.observe(new ComputerIdentity(id,"PC "+i,"10.0.0.2"));access.edit(Json.map("identity",id,"decision","allowed","remark",""));}
            Map<String,Object> page=access.page(Json.map());List<?> rows=(List<?>)page.get("entries");check(rows.size()==50&&Boolean.TRUE.equals(page.get("hasMore")),"no product cap with 50-row pages");
            long after=((Number)Json.object(rows.get(49)).get("seq")).longValue();check(((List<?>)access.page(Json.map("after",after)).get("entries")).size()==22,"stable next page");
        }
        try(ComputerAccess failed=new ComputerAccess(root,path->{throw new java.io.IOException();})) {try{failed.permit(null);throw new AssertionError("corrupt store allowed connection");}catch(java.io.IOException expected){checks++;}}

        KeyPairGenerator generator=KeyPairGenerator.getInstance("EC");generator.initialize(new ECGenParameterSpec("secp256r1"));KeyPair key=generator.generateKeyPair();
        byte[] nonce=new byte[16],ports=new byte[]{1,2,12,(byte)168};new SecureRandom().nextBytes(nonce);
        byte[] payload=Json.stringify(Json.map("key",Base64.getEncoder().encodeToString(key.getPublic().getEncoded()),"name","Laptop","desktop","10.0.0.2","phone","10.0.0.3","phase",1)).getBytes(StandardCharsets.UTF_8);
        Signature signer=Signature.getInstance("SHA256withECDSA");signer.initSign(key.getPrivate());signer.update(ComputerIdentity.RESPONSE);signer.update(nonce);signer.update(ports);signer.update(payload);byte[] signature=signer.sign();
        check(ComputerIdentity.verify(nonce,ports,payload,signature,"10.0.0.2","10.0.0.3")!=null,"P256 proof accepted");
        nonce[0]^=1;check(ComputerIdentity.verify(nonce,ports,payload,signature,"10.0.0.2","10.0.0.3")==null,"old nonce proof rejected");nonce[0]^=1;
        ports[0]^=1;check(ComputerIdentity.verify(nonce,ports,payload,signature,"10.0.0.2","10.0.0.3")==null,"other connection proof rejected");ports[0]^=1;
        check(ComputerIdentity.verify(nonce,ports,payload,signature,"10.0.0.4","10.0.0.3")==null,"relayed identity rejected");
        // Tick expiry persists off and stops the mesh without WebUI involvement.
        clock=new Clock();store=new SharingStore(Files.createTempDirectory("usblink-expiry-"),3);TestMain.FakeMesh mesh=new TestMain.FakeMesh();mesh.ip="127.0.0.1";
        try(Controller controller=new Controller(clock,mesh,store,new AdbdRootControllerTestMain.Transport(),0)) {
            controller.handle("set-sharing-limit",Json.map("minutes",1));controller.handle("set-sharing",Json.map("enabled",true));clock.advance(61000);controller.tick();
            check(!store.load()&&!mesh.requested&&!Boolean.TRUE.equals(Json.object(controller.status().get("sharing")).get("enabled")),"expiry stops network and persists off");
        }
        System.out.println("PASS: "+checks+" sharing/access checks");
    }
}

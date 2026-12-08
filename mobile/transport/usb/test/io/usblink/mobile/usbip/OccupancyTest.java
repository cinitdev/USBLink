package io.usblink.mobile.usbip;

import java.io.*;
import java.net.*;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.*;
import java.util.concurrent.*;
import java.util.concurrent.atomic.*;
import java.util.function.BooleanSupplier;

/** Isolated protocol tests: observes one import gate without ADB or USB drivers. */
public final class OccupancyTest {
    static int checks;
    static void check(boolean ok,String message){checks++;if(!ok)throw new AssertionError(message);}
    static void await(BooleanSupplier ready,String message)throws Exception {
        long until=System.nanoTime()+3_000_000_000L;
        while(!ready.getAsBoolean() && System.nanoTime()<until)Thread.sleep(5);
        check(ready.getAsBoolean(),message);
    }
    static Socket request(int port)throws Exception {
        Socket socket=new Socket(InetAddress.getLoopbackAddress(),port);socket.setSoTimeout(3000);
        ByteBuffer packet=ByteBuffer.allocate(40).putShort((short)0x111).putShort((short)0x8003).putInt(0);
        packet.put("99-1".getBytes(StandardCharsets.US_ASCII));socket.getOutputStream().write(packet.array());return socket;
    }
    static int response(Socket socket)throws Exception {
        DataInputStream in=new DataInputStream(socket.getInputStream());in.readInt();int status=in.readInt();
        if(status==0)in.readFully(new byte[312]);return status;
    }
    public static void main(String[] args)throws Exception {
        InetAddress local=InetAddress.getLoopbackAddress();
        AtomicInteger admissions=new AtomicInteger(),backendCalls=new AtomicInteger();
        AtomicReference<String> currentId=new AtomicReference<>("a".repeat(64)),currentName=new AtomicReference<>("工作电脑");
        CountDownLatch starting=new CountDownLatch(1),release=new CountDownLatch(1);
        try(ServerSocket backend=new ServerSocket(0,4,local);
            UsbIpServer server=new UsbIpServer(local,0,peer->true,new AdbUsbDevice("test","Test",UUID.randomUUID().toString()),()->{
                backendCalls.incrementAndGet();starting.countDown();
                try{if(!release.await(3,TimeUnit.SECONDS))throw new IOException("test setup timeout");}catch(InterruptedException e){throw new IOException(e);}
                return new Socket(local,backend.getLocalPort());
            },message->{},event->{},peer->bytes->{},(peer,source,cp,sp)->null,socket->{
                admissions.incrementAndGet();String id=currentId.get(),name=currentName.get();
                return new UsbIpServer.NamedPermission(){public boolean getAsBoolean(){return true;}public String computerId(){return id;}public String computerName(){return name;}};
            })) {
            check("free".equals(server.occupancy().get("state")),"New source starts free");
            try(Socket first=request(server.port())) {
                check(starting.await(2,TimeUnit.SECONDS),"First import owns gate before backend connection");
                check("connecting".equals(server.occupancy().get("state")),"Setup is already occupied");
                check("工作电脑".equals(server.occupancy().get("computerName")),"Name comes from this admission");
                currentId.set("b".repeat(64));currentName.set("笔记本");
                try(Socket second=request(server.port())) {check(response(second)!=0,"Concurrent second computer is rejected");}
                check("a".repeat(64).equals(server.occupancy().get("computerId")),"Rejected contender cannot overwrite owner identity");
                check(backendCalls.get()==1,"Second import never opens another adbd connection");
                release.countDown();check(response(first)==0,"Original computer connects once");
                try(Socket target=backend.accept()) {
                    await(()->"connected".equals(server.occupancy().get("state")),"Connected state is observed");
                    int calls=admissions.get();for(int i=0;i<20;i++)server.occupancy();
                    check(admissions.get()==calls,"Occupancy reads do not reauthenticate or mutate sessions");
                    first.shutdownOutput();
                    await(()->"free".equals(server.occupancy().get("state")),"Disconnect releases source occupancy");
                    check(!server.occupancy().containsKey("computerName"),"Old name disappears on release");
                }
            }finally{release.countDown();}
            try(Socket next=request(server.port())) {
                check(response(next)==0,"Other computer may connect after release");
                try(Socket target=backend.accept()) {
                    await(()->"connected".equals(server.occupancy().get("state")),"New owner is connected");
                    check("笔记本".equals(server.occupancy().get("computerName")),"Only the new session names the owner");
                }
            }
        }finally{release.countDown();}
        System.out.println("PASS: "+checks+" source occupancy checks");
    }
}

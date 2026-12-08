package io.usblink.mobile;

import java.io.*;
import java.net.*;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.*;

/** Confirms the named admission survives the transport adapter and signed metadata. */
public final class OccupancyModuleTest {
    public static void main(String[] args)throws Exception {
        Platform phone=new Platform(){
            public Map<String,Object> device(){return Json.map("serial","test","model","Test Phone");}
            public void requireUsbDebugging(){} public void recoverTcp(){} public void startTcp(){}
            public int tcpPort(){return 0;} public void stopTcp(){} public void openDebugSettings(){}
        };
        byte[] key=new byte[32];Arrays.fill(key,(byte)7);
        try(ServerSocket backend=new ServerSocket(0,4,InetAddress.getLoopbackAddress());UsbTransport usb=new UsbTransport(phone);PresenceServer presence=new PresenceServer(0)) {
            usb.admission(socket->new SharingTransport.Permission(new ComputerIdentity("a".repeat(64),"测试电脑","127.0.0.1"),()->true));
            usb.configure("adb","127.0.0.1",0,backend.getLocalPort());
            presence.configure("127.0.0.1",key,PresenceServer.USB_READY);
            presence.metadata(socket->Json.map("occupancy",usb.occupancy()));
            try(Socket client=new Socket("127.0.0.1",usb.boundPort("adb"))) {
                client.setSoTimeout(3000);
                ByteBuffer request=ByteBuffer.allocate(40).putShort((short)0x111).putShort((short)0x8003).putInt(0);
                request.put("99-1".getBytes(StandardCharsets.US_ASCII));client.getOutputStream().write(request.array());
                DataInputStream input=new DataInputStream(client.getInputStream());input.readInt();
                if(input.readInt()!=0)throw new AssertionError("Single import denied");input.readFully(new byte[312]);
                try(Socket target=backend.accept()) {
                    long until=System.nanoTime()+2_000_000_000L;
                    while(!"connected".equals(usb.occupancy().get("state")) && System.nanoTime()<until)Thread.sleep(5);
                    try(Socket query=new Socket("127.0.0.1",presence.boundPort())) {
                        query.setSoTimeout(3000);byte[] nonce=new byte[16];new java.security.SecureRandom().nextBytes(nonce);
                        DataOutputStream output=new DataOutputStream(query.getOutputStream());
                        output.write("USBLINK8".getBytes(StandardCharsets.US_ASCII));output.write(nonce);
                        output.write(PresenceServer.tag(key,"USBLink sharing info request v1\0".getBytes(StandardCharsets.US_ASCII),nonce,new byte[0]));
                        DataInputStream response=new DataInputStream(query.getInputStream());int size=response.readInt();
                        if(size<1 || size>2048)throw new AssertionError("Metadata size");
                        byte[] payload=new byte[size],tag=new byte[32];response.readFully(payload);response.readFully(tag);
                        if(!java.security.MessageDigest.isEqual(tag,PresenceServer.tag(key,"USBLink sharing info response v1\0".getBytes(StandardCharsets.US_ASCII),nonce,payload)))throw new AssertionError("Metadata not authenticated");
                        Map<String,Object> occupancy=Json.object(Json.object(Json.parse(new String(payload,StandardCharsets.UTF_8))).get("occupancy"));
                        if(!"connected".equals(occupancy.get("state")) || !"测试电脑".equals(occupancy.get("computerName")) || !"a".repeat(64).equals(occupancy.get("computerId")))throw new AssertionError("Owner identity lost between admission and metadata");
                    }
                }
            }
        }
        System.out.println("PASS: named USB admission and authenticated occupancy metadata");
    }
}

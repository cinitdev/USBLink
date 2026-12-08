package io.usblink.mobile.usbip;
import java.io.*;
import java.net.*;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.UUID;
import java.util.concurrent.atomic.*;

/** Socket-level policy checks; no phone, ADB process or USB driver. */
public final class AccessAdmissionTest {
    static int checks;
    static void check(boolean value,String why){checks++;if(!value)throw new AssertionError(why);}
    static Socket request(int port,int expected)throws Exception {
        Socket socket=new Socket(InetAddress.getLoopbackAddress(),port);socket.setSoTimeout(2000);
        ByteBuffer request=ByteBuffer.allocate(40).putShort((short)0x111).putShort((short)0x8003).putInt(0);request.put("99-1".getBytes(StandardCharsets.US_ASCII));socket.getOutputStream().write(request.array());
        DataInputStream in=new DataInputStream(socket.getInputStream());in.readInt();check(in.readInt()==expected,"import result");if(expected==0)in.readFully(new byte[312]);return socket;
    }
    public static void main(String[] args)throws Exception {
        AtomicBoolean allowed=new AtomicBoolean(false);AtomicInteger backendCalls=new AtomicInteger();AtomicReference<String> reason=new AtomicReference<>();
        InetAddress local=InetAddress.getLoopbackAddress();
        try(ServerSocket backend=new ServerSocket(0,4,local);
            UsbIpServer server=new UsbIpServer(local,0,p->true,new AdbUsbDevice("test","Test",UUID.randomUUID().toString()),()->{backendCalls.incrementAndGet();return new Socket(local,backend.getLocalPort());},m->{},e->reason.set(e.get("code").toString()),peer->bytes->{},(peer,source,cp,sp)->null,socket->allowed::get)) {
            try(Socket denied=request(server.port(),1)){check(backendCalls.get()==0,"denial occurs before touching adbd");}
            allowed.set(true);
            try(Socket client=request(server.port(),0);Socket target=backend.accept()) {
                long until=System.nanoTime()+1000000000L;while(server.sessions().isEmpty()&&System.nanoTime()<until)Thread.sleep(5);
                allowed.set(false);server.enforceAccess();check(client.getInputStream().read()==-1,"idle USB socket revoked immediately");
                target.setSoTimeout(2000);check(target.getInputStream().read()==-1,"adbd connection revoked too");
                until=System.nanoTime()+1000000000L;while(reason.get()==null&&System.nanoTime()<until)Thread.sleep(5);
                check("ACCESS_REVOKED".equals(reason.get()),"explicit revocation event");
            }
            try(Socket denied=request(server.port(),1)){check(backendCalls.get()==1,"raw imports cannot bypass block");}
        }
        System.out.println("PASS: "+checks+" USB access admission checks");
    }
}

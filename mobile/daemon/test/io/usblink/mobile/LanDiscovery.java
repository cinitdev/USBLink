package io.usblink.mobile;

// Previous protocol fixture for the 0.3 upgrade and compatibility tests only.

import java.io.Closeable;
import java.io.IOException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.InterfaceAddress;
import java.net.NetworkInterface;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.security.MessageDigest;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Map;
import javax.crypto.Mac;
import javax.crypto.spec.SecretKeySpec;

/** Authenticated discovery only. USB/adbd remain inside the encrypted mesh. */
interface LocalDiscovery extends Closeable {
    void configure(MeshProfile profile,String address);
    Map<String,Object> status();
    List<LanDiscovery.Subnet> networks()throws IOException;
    void close();
}
final class LanDiscovery implements LocalDiscovery {
    static final int PORT=11012, MESH_PORT=11010, PACKET_SIZE=79, BODY_SIZE=47;
    private static final byte[] MAGIC="USBLAN01".getBytes(StandardCharsets.US_ASCII);
    private final byte[] identity=new byte[16];
    private volatile Session current;
    private String problem;
    LanDiscovery(){new SecureRandom().nextBytes(identity);}

    private static final class Session {
        final DatagramSocket socket;final byte[] key,address;
        volatile long confirmedAt=System.nanoTime();
        Session(DatagramSocket socket,byte[] key,byte[] address){this.socket=socket;this.key=key;this.address=address;}
    }
    public synchronized void configure(MeshProfile profile,String address) {
        try {
            byte[] key=key(profile.name,profile.secret), ip=address==null?new byte[4]:InetAddress.getByName(address).getAddress();
            if(ip.length!=4)throw new IOException("IPv4 required");
            if(current!=null && !current.socket.isClosed() && Arrays.equals(current.key,key) && Arrays.equals(current.address,ip)) {
                current.confirmedAt=System.nanoTime();return;
            }
            close();
            DatagramSocket socket=new DatagramSocket(null);
            try {socket.bind(new InetSocketAddress(PORT));}
            catch(IOException e){socket.close();throw e;}
            Session session=new Session(socket,key,ip);current=session;problem=null;
            Thread listener=new Thread(()->serve(session),"usblink-lan-discovery");listener.setDaemon(true);listener.start();
        }catch(IOException e){problem="局域网发现未启动，请检查 UDP 11012 是否被占用；异地共享不受影响";}
    }
    public synchronized Map<String,Object> status(){return Json.map("listening",current!=null && !current.socket.isClosed(),"problem",problem);}
    public List<Subnet> networks()throws IOException{return subnets();}
    @Override public synchronized void close(){Session old=current;current=null;problem=null;if(old!=null)old.socket.close();}

    private void serve(Session session) {
        List<Subnet> networks=Collections.emptyList();long refreshAt=0,window=0;int replies=0;
        byte[] buffer=new byte[PACKET_SIZE+1];
        try {
            while(current==session) {
                DatagramPacket request=new DatagramPacket(buffer,buffer.length);
                // close() wakes this blocking receive; an idle phone needs no polling timer.
                session.socket.receive(request);
                long now=System.nanoTime();
                if(current!=session || now-session.confirmedAt>15_000_000_000L || request.getLength()!=PACKET_SIZE)continue;
                if(now>=refreshAt){networks=subnets();refreshAt=now+10_000_000_000L;}
                InetAddress source=request.getAddress();
                Subnet link=networks.stream().filter(net->net.accepts(source.getAddress())).findFirst().orElse(null);
                if(!(source instanceof Inet4Address) || link==null)continue;
                if(now-window>=1_000_000_000L){window=now;replies=0;}
                // Bound unauthenticated work; a burst never limits the saved device list.
                if(replies++>=64)continue;
                byte[] response=reply(Arrays.copyOf(buffer,PACKET_SIZE),session.key,identity,session.address);
                if(response!=null && current==session) {
                    // Select the observed LAN source address even when a VPN owns the default route.
                    try(DatagramSocket replySocket=new DatagramSocket(new InetSocketAddress(InetAddress.getByAddress(link.address),0))) {
                        replySocket.send(new DatagramPacket(response,response.length,request.getSocketAddress()));
                    }catch(IOException ignored){ /* A disappearing interface is re-enumerated; sharing is not restarted. */ }
                }
            }
        }catch(IOException e){synchronized(this){if(current==session){current=null;problem="局域网发现已停止，请重新开启共享后检查";}}}
        finally{session.socket.close();}
    }
    static byte[] key(String name,String secret)throws IOException {
        try{return MessageDigest.getInstance("SHA-256").digest(("USBLink LAN discovery v1\0"+name+"\0"+secret).getBytes(StandardCharsets.UTF_8));}
        catch(Exception e){throw new IOException("局域网认证不可用",e);}
    }
    static byte[] packet(int kind,byte[] id,byte[] nonce,byte[] address,byte[] key)throws IOException {
        if(id.length!=16 || nonce.length!=16 || address.length!=4)throw new IllegalArgumentException("Invalid discovery fields");
        byte[] result=new byte[PACKET_SIZE];
        ByteBuffer.wrap(result).put(MAGIC).put((byte)kind).put(id).put(nonce).put(address).putShort((short)MESH_PORT);
        System.arraycopy(tag(result,key),0,result,BODY_SIZE,32);return result;
    }
    static byte[] reply(byte[] request,byte[] key,byte[] id,byte[] address)throws IOException {
        if(request.length!=PACKET_SIZE || request[8]!=1 || !Arrays.equals(MAGIC,Arrays.copyOf(request,8)) ||
            ByteBuffer.wrap(request,45,2).getShort()!=MESH_PORT || !MessageDigest.isEqual(tag(request,key),Arrays.copyOfRange(request,BODY_SIZE,PACKET_SIZE)))return null;
        return packet(2,id,Arrays.copyOfRange(request,25,41),address,key);
    }
    private static byte[] tag(byte[] packet,byte[] key)throws IOException {
        try {Mac mac=Mac.getInstance("HmacSHA256");mac.init(new SecretKeySpec(key,"HmacSHA256"));mac.update(packet,0,BODY_SIZE);return mac.doFinal();}
        catch(Exception e){throw new IOException("局域网认证不可用",e);}
    }
    static final class Subnet {
        final int local,mask;final byte[] address;
        Subnet(byte[] address,int prefix){this.address=address.clone();local=ByteBuffer.wrap(address).getInt();mask=-1<<(32-prefix);}
        boolean accepts(byte[] address){
            if(address.length!=4)return false;int value=ByteBuffer.wrap(address).getInt();
            return privateAddress(address) && value!=local && (value&mask)==(local&mask) && (value&~mask)!=0 && (value|mask)!=-1;
        }
    }
    static boolean privateAddress(byte[] address){
        if(address.length!=4)return false;int a=address[0]&255,b=address[1]&255;
        return a==10 || a==172 && b>=16 && b<=31 || a==192 && b==168 || a==169 && b==254;
    }
    static List<Subnet> subnets()throws IOException {
        List<Subnet> result=new ArrayList<>();
        for(NetworkInterface net:Collections.list(NetworkInterface.getNetworkInterfaces())) {
            if(!net.isUp() || net.isLoopback() || net.isPointToPoint() || net.getName().equals("usblink0"))continue;
            // WLAN/hotspot/ethernet expose ARPHRD_ETHER; TUN and cellular raw-IP do not.
            String type;
            try{type=new String(Files.readAllBytes(Paths.get("/sys/class/net",net.getName(),"type")),StandardCharsets.US_ASCII).trim();}
            catch(IOException absent){continue;}
            if(!type.equals("1"))continue;
            for(InterfaceAddress link:net.getInterfaceAddresses())if(link.getAddress() instanceof Inet4Address && link.getBroadcast()!=null &&
                link.getNetworkPrefixLength()>=8 && link.getNetworkPrefixLength()<=30 && privateAddress(link.getAddress().getAddress()))
                result.add(new Subnet(link.getAddress().getAddress(),link.getNetworkPrefixLength()));
        }
        return result;
    }
}

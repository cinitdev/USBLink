package io.usblink.mobile;

import io.usblink.mobile.usbip.AdbUsbDevice;
import io.usblink.mobile.usbip.UsbIpServer;
import java.io.IOException;
import java.net.*;
import java.util.*;

/** Module lifecycle for the tested ADB-only USB device. No desktop ADB and no re-imports. */
final class UsbTransport implements SharingTransport {
    private final Platform platform;
    private final AdbHistory history;
    private UsbIpServer server;
    private AdbUsbDevice device;
    private String ip,model;
    private int port,targetPort;
    private boolean closed;
    private volatile Map<String,Object> lastDisconnect;
    private volatile byte[] ownerKey;
    private volatile java.util.function.Function<Socket,java.util.function.BooleanSupplier> admission=socket->()->true;
    public synchronized void admission(java.util.function.Function<Socket,java.util.function.BooleanSupplier> gate){admission=gate;if(server!=null)server.admission(this::permission);}
    private java.util.function.BooleanSupplier permission(Socket socket){
        java.util.function.BooleanSupplier allowed=admission.apply(socket);
        if(!(allowed instanceof SharingTransport.Permission))return allowed;
        SharingTransport.Permission named=(SharingTransport.Permission)allowed;
        return new UsbIpServer.NamedPermission(){
            public boolean getAsBoolean(){return named.getAsBoolean();}
            public String computerId(){return named.computerId;}
            public String computerName(){return named.computerName;}
        };
    }
    public synchronized void enforceAccess(){if(server!=null)server.enforceAccess();}
    private volatile java.util.function.Consumer<Map<String,Object>> events=event->{};
    public void events(java.util.function.Consumer<Map<String,Object>> listener){events=listener;}
    UsbTransport(Platform platform){this(platform,null);}
    UsbTransport(Platform platform,AdbHistory history){this.platform=platform;this.history=history;}
    public AdbHistory history(){return history;}
    public boolean usb(){return true;}
    public void presenceKey(byte[] key){ownerKey=key==null?null:key.clone();}
    public synchronized void configure(String kind,String bindIp,int bindPort,int target)throws IOException {
        if(closed)throw new IOException("USB 共享服务已关闭");
        if(!kind.equals("adb"))throw new IOException("不支持的 USB 接口");
        if(server!=null && bindIp.equals(ip) && bindPort==port && target==targetPort) {
            if(!server.active())throw new IOException("USB 共享监听已中断，请关闭后重新开启共享");
            return;
        }
        stopAll("listener_changed");
        Map<String,Object> info=platform.device();
        String serial=String.valueOf(info.getOrDefault("serial",""));
        if(!serial.matches("[A-Za-z0-9_-]{1,64}") || serial.equalsIgnoreCase("unknown"))throw new IOException("无法读取本机 USB 序列号，未启动 USB 共享");
        model=String.valueOf(info.getOrDefault("model","Android"));
        device=new AdbUsbDevice(serial,model,UUID.randomUUID().toString());
        InetAddress address=InetAddress.getByName(bindIp);
        byte[] subnet=address.getAddress();
        server=new UsbIpServer(address,bindPort,peer->{
            if(address.isLoopbackAddress())return peer.isLoopbackAddress();
            byte[] p=peer.getAddress();return p.length==4 && p[0]==subnet[0] && p[1]==subnet[1] && p[2]==subnet[2];
        },device,()->{
            Socket socket=new Socket();
            try{socket.connect(new InetSocketAddress("127.0.0.1",target),3000);return socket;}
            catch(IOException e){socket.close();throw e;}
        },message->{},event->{
            events.accept(event);
            // Keep the peer address in the connection journal only.
            Map<String,Object> diagnostic=Json.map("at",event.get("at"),"code",event.get("code"),
                "message",event.get("message"),"intentional",event.get("intentional"),"bytes",event.get("bytes"));
            if(!Boolean.TRUE.equals(diagnostic.get("intentional")))lastDisconnect=diagnostic;
            System.out.println("USB 会话结束 "+Json.stringify(diagnostic));
        },peer->{
            events.accept(Json.map("code","CONNECTED","peer",peer));
            if(history==null)return bytes->{};
            AdbCommandObserver parser=history.parser(peer);
            return new UsbIpServer.TrafficObserver() {
                public void accept(byte[] bytes){parser.accept(bytes,0,bytes.length);}
                public void returned(byte[] bytes){parser.returned(bytes,0,bytes.length);}
                public void close(){parser.close();}
            };
        },
            (peer,local,clientPort,serverPort)->DesktopOwner.query(peer,local,3241,ownerKey,clientPort,serverPort),this::permission);
        ip=bindIp;port=bindPort;targetPort=target;
    }
    public synchronized boolean active(String kind){return server!=null && server.active();}
    public synchronized int boundPort(String kind){return server==null?0:server.port();}
    public synchronized Map<String,Object> export(){
        return !active("adb")?null:Json.map("bus_id",AdbUsbDevice.BUS_ID,"vid_pid","18d1:4ee7","path",device.path(),"name",model);
    }
    public synchronized List<Map<String,Object>> snapshot(){return server==null?Collections.emptyList():server.sessions();}
    public synchronized Map<String,Object> occupancy(){return server==null?null:server.occupancy();}
    public Map<String,Object> lastDisconnect(){return lastDisconnect;}
    public synchronized void disconnect(String id)throws IOException {
        if(server==null)throw new IOException("该连接已经结束，请刷新列表");server.disconnect(id);
    }
    public void stopAll(){stopAll("sharing_stopped");}
    public synchronized void stopAll(String reason){
        UsbIpServer.EndReason ended;
        switch(reason) {
            case "sharing_mode_changed":ended=UsbIpServer.EndReason.SHARING_MODE_CHANGED;break;
            case "adb_root_changed":ended=UsbIpServer.EndReason.ADB_ROOT_CHANGED;break;
            case "sharing_expired":ended=UsbIpServer.EndReason.ACCESS_REVOKED;break;
            case "adbd_permission_change":ended=UsbIpServer.EndReason.ADB_ROOT_CHANGED;break;
            case "network_unavailable":ended=UsbIpServer.EndReason.NETWORK_UNAVAILABLE;break;
            case "network_process_exited":ended=UsbIpServer.EndReason.NETWORK_PROCESS_EXITED;break;
            case "network_interface_lost":ended=UsbIpServer.EndReason.NETWORK_INTERFACE_LOST;break;
            case "network_route_unavailable":ended=UsbIpServer.EndReason.NETWORK_ROUTE_UNAVAILABLE;break;
            case "network_route_query_failed":ended=UsbIpServer.EndReason.NETWORK_ROUTE_QUERY_FAILED;break;
            case "network_route_missing":ended=UsbIpServer.EndReason.NETWORK_ROUTE_MISSING;break;
            case "network_route_conflict":ended=UsbIpServer.EndReason.NETWORK_ROUTE_CONFLICT;break;
            case "network_status_unconfirmed":ended=UsbIpServer.EndReason.NETWORK_STATUS_UNCONFIRMED;break;
            case "adbd_unavailable":ended=UsbIpServer.EndReason.ADB_UNAVAILABLE;break;
            case "sharing_error":ended=UsbIpServer.EndReason.SHARING_ERROR;break;
            case "listener_changed":ended=UsbIpServer.EndReason.LISTENER_CHANGED;break;
            default:ended=UsbIpServer.EndReason.SHARING_STOPPED;
        }
        if(server!=null)server.close(ended);server=null;device=null;
    }
    public synchronized void close(){closed=true;stopAll();}
}

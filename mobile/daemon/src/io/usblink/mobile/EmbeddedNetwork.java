package io.usblink.mobile;

import java.io.*;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.nio.file.attribute.PosixFilePermissions;
import java.util.*;

/** The network child receives the group key only through its private stdin.
 * Its stdout is a live observation stream, never a file or a log. */
final class EmbeddedNetwork implements MeshNetwork {
    interface Starter {Process start()throws IOException;}
    private final Path state;
    private final String hostname;
    private final Starter starter;
    private MeshProfile profile;
    private SharingMode sharingMode=SharingMode.AUTO;
    private String engine="vnt";
    private boolean enabled;
    private volatile boolean modeBlocked;
    private volatile Process process;
    private volatile Report current;
    private String problem;
    private long nextStart;
    private static final class Report {
        final long received=System.nanoTime();
        final String ip,backend,address;
        final boolean lan;
        final List<Object> peers=new ArrayList<>();
        final Set<String> allowed=new HashSet<>();
        Report(String line,boolean onlyLan) {
            Map<String,Object> row=Json.object(Json.parse(line));
            ip=Json.string(row,"ip");backend=Json.string(row,"backend");address=Json.string(row,"address");
            if(!alias(ip) || onlyLan && !"LAN".equals(backend))throw new IllegalArgumentException();
            lan=Boolean.TRUE.equals(row.get("lan"));
            for(Object value:(List<?>)row.get("peers")){
                Map<String,Object> peer=Json.object(value);
                String host=Json.string(peer,"ip"),path=Json.string(peer,"path");
                if(!alias(host) || ip.equals(host) || onlyLan && !"lan".equals(path))continue;
                allowed.add(host);
                Object sample=peer.get("latencyMs");
                double ms=sample instanceof Number?((Number)sample).doubleValue():Double.NaN;
                peers.add(Json.map("ip",host,"name",Json.string(peer,"name"),"peerId",Json.string(peer,"id"),
                    "path",path,"latency",Double.isFinite(ms) && ms>0?ms:null));
            }
        }
    }
    static boolean alias(String ip){
        if(ip==null || !ip.matches("127[.][0-9]{1,3}[.][0-9]{1,3}[.][0-9]{1,3}"))return false;
        String[] p=ip.split("[.]");
        return Integer.parseInt(p[1])>=32 && Integer.parseInt(p[1])<=223 && Integer.parseInt(p[2])<=255 && Integer.parseInt(p[3])<=255;
    }
    EmbeddedNetwork(Path stateDir,Path module,String name)throws IOException {
        this(stateDir,name,()->new ProcessBuilder("/system/bin/sh",module.resolve("bin/mesh-run.sh").toString(),module.toString())
            .redirectError(new File("/dev/null")).start());
    }
    EmbeddedNetwork(Path stateDir,String name,Starter starter)throws IOException {
        this.starter=starter;
        String clean=DeviceNames.clean(name);
        this.hostname=clean.isEmpty()?"USBLink Android":clean;
        state=stateDir;
        Files.createDirectories(state);
        privateMode(state,true);
        Path modeFile=StateLayout.file(state,"network-mode.json");
        if(Files.exists(modeFile)){
            if(Files.size(modeFile)>256)throw new IOException("共享方式配置无效");
            Map<String,Object> config=Json.object(Json.parse(new String(Files.readAllBytes(modeFile),StandardCharsets.UTF_8)));
            sharingMode=SharingMode.parse(config.get("mode"));
            // A saved engine from 0.4.1/2 may have been retired. Preserve LAN mode and pairing.
            if(config.containsKey("engine") && !"tailscale".equals(config.get("engine")))
                engine=validateEngine(Json.string(config,"engine"));
        }
        Path saved=StateLayout.file(state,"mesh.json");
        if(Files.exists(saved)) {
            if(Files.size(saved)>4096)throw new IOException("网络配置文件无效");
            privateMode(saved,false);
            profile=MeshProfile.parse(new String(Files.readAllBytes(saved),StandardCharsets.UTF_8));
            problem=null;
        }
    }

    private Report fresh(){
        Report r=current;Process p=process;
        return !modeBlocked && r!=null && p!=null && p.isAlive() && System.nanoTime()-r.received<8_000_000_000L?r:null;
    }
    @Override public synchronized Map<String,Object> status(){
        Report r=fresh();
        return Json.map("engine",engine,"configured",profile!=null,"running",r!=null,"paused",!enabled,"localIp",r==null?null:r.address,
            "networkName",profile==null?null:profile.name,"peers",r==null?Collections.emptyList():r.peers,"problem",problem,
            "lan",Json.map("listening",r!=null && r.lan),"sharingMode",sharingMode.value,"modeBlocked",modeBlocked,
            "statusDegraded",enabled && profile!=null && r==null,"backend",r==null?"Stopped":r.backend,
            "observedAt",System.currentTimeMillis());
    }
    @Override public String sharingMode(){return sharingMode.value;}
    private static String validateEngine(String value)throws IOException{
        if("vnt".equals(value) || "easytier".equals(value))return value;
        throw new IOException("不支持的组网核心");
    }
    @Override public synchronized void setEngine(String value)throws IOException {
        validateEngine(value);
        if(engine.equals(value))return;
        if(enabled)throw new IOException("请先关闭共享，再切换组网核心");
        stopChild();
        writePrivate(StateLayout.file(state,"network-mode.json"),Json.stringify(Json.map("mode",sharingMode.value,"engine",value)));
        engine=value;
    }
    @Override public boolean allowsPeer(String address){Report r=fresh();return r!=null && r.allowed.contains(address);}
    @Override public synchronized void setSharingMode(String value)throws IOException {
        SharingMode next=SharingMode.parse(value);
        if(next==sharingMode && !modeBlocked)return;
        writePrivate(StateLayout.file(state,"network-mode.json"),Json.stringify(Json.map("mode",next.value,"engine",engine)));
        modeBlocked=true;sharingMode=next;
        stopChild();modeBlocked=false;
    }
    @Override public synchronized String create() throws IOException {replace(MeshProfile.create());return profile.encode();}
    @Override public synchronized void join(String code) throws IOException {replace(MeshProfile.decode(code));}
    @Override public synchronized String pairingCode() throws IOException {
        if(profile==null)throw new IOException("请先创建或加入连接");return profile.encode();
    }

    private void replace(MeshProfile replacement)throws IOException {
        stopChild();
        writePrivate(StateLayout.file(state,"mesh.json"),Json.stringify(replacement.json()));
        profile=replacement;
    }
    @Override public synchronized void setEnabled(boolean next)throws IOException {
        enabled=next;
        if(!next)stopChild();
    }
    @Override public synchronized void leave()throws IOException {
        enabled=false;stopChild();
        Files.deleteIfExists(StateLayout.file(state,"mesh.json"));
        profile=null;
    }
    @Override public synchronized void tick()throws IOException {
        if(!enabled || profile==null || modeBlocked)return;
        if(process!=null && process.isAlive()){
            problem=fresh()==null?"正在等待内置网络核心响应":null;return;
        }
        if(System.nanoTime()<nextStart)return;
        current=null;nextStart=System.nanoTime()+10_000_000_000L;
        problem="正在启动局域网和内置网络核心";
        try{
            startChild();
        }catch(IOException failure){
            problem="内置网络核心启动失败，请检查模块文件";
        }
    }
    private static void send(Process child,Map<String,Object> message)throws IOException {
        OutputStream out=child.getOutputStream();
        out.write((Json.stringify(message)+"\n").getBytes(StandardCharsets.UTF_8));out.flush();
    }
    private void startChild()throws IOException {
        Path netDir=state.resolve("config/network");
        Path oldKey=state.resolve("config/tailscale/bridge.key");
        // Only reuse the USBLink bridge identity. Never import any account state.
        if(!Files.exists(netDir.resolve("bridge.key")) && Files.isRegularFile(oldKey,LinkOption.NOFOLLOW_LINKS)){
            Files.createDirectories(netDir);
            privateMode(netDir,true);
            Files.copy(oldKey,netDir.resolve("bridge.key"));
            privateMode(netDir.resolve("bridge.key"),false);
        }
        boolean onlyLan=sharingMode==SharingMode.LAN;
        Map<String,Object> config=Json.map("dir",netDir.toAbsolutePath().toString(),
            "mobile",true,"lanOnly",onlyLan,"name",hostname,"engine",engine);
        config.put("key",Base64.getEncoder().encodeToString(presenceKey()));
        Process child=starter.start();
        current=null;process=child;
        try{send(child,config);}catch(IOException e){child.destroy();throw e;}
        Thread reader=new Thread(()->read(child,onlyLan),"usblink-network-state");
        reader.setDaemon(true);reader.start();
    }
    private void read(Process child,boolean onlyLan){
        try(BufferedReader in=new BufferedReader(new InputStreamReader(child.getInputStream(),StandardCharsets.UTF_8))){
            String line;
            while((line=in.readLine())!=null){
                Report report=new Report(line,onlyLan);
                synchronized(this){if(process!=child)return;current=report;}
            }
        }catch(IOException | RuntimeException failure){child.destroy();}
        finally{synchronized(this){if(process==child){current=null;problem="内置网络核心已退出，请检查模块状态";}}}
    }
    @Override public String localIp(){Report r=fresh();return r==null?null:r.ip;}
    @Override public synchronized byte[] presenceKey()throws IOException{return profile==null?null:PresenceServer.key(profile.secret);}
    @Override public String relay(){return "";}
    @Override public void setRelay(String value)throws IOException{throw new IOException("组网核心自动选择中继");}
    @Override public synchronized void stop(){
        enabled=false;
        try{stopChild();}catch(IOException e){problem=e.getMessage();}
    }
    private void stopChild()throws IOException{
        current=null;nextStart=0;problem=null;
        if(process==null)return;
        try { process.getOutputStream().close(); } catch (IOException ignored) { process.destroy(); }
        try{
            if(!process.waitFor(1800,java.util.concurrent.TimeUnit.MILLISECONDS)){
                process.destroyForcibly();process.waitFor(1,java.util.concurrent.TimeUnit.SECONDS);
            }
        }catch(InterruptedException e){Thread.currentThread().interrupt();}
        if(process.isAlive())throw new IOException("内置网络核心尚未停止");
        process=null;
    }
    private static void privateMode(Path path,boolean directory) throws IOException {
        try {Files.setPosixFilePermissions(path,PosixFilePermissions.fromString(directory?"rwx------":"rw-------"));}
        catch(UnsupportedOperationException e) {if(File.separatorChar!='/')return;throw new IOException("无法保护网络配置权限");}
    }
    private static void writePrivate(Path target,String text) throws IOException {
        Path temporary=target.resolveSibling(target.getFileName()+".new");
        if(!Files.exists(temporary))Files.createFile(temporary);
        privateMode(temporary,false);
        // A rename alone can publish the right file length but zero-filled data after power loss.
        try(FileChannel out=FileChannel.open(temporary,StandardOpenOption.WRITE,StandardOpenOption.TRUNCATE_EXISTING)) {
            ByteBuffer bytes=ByteBuffer.wrap(text.getBytes(StandardCharsets.UTF_8));
            while(bytes.hasRemaining())out.write(bytes);
            out.force(true);
        }
        try {Files.move(temporary,target,StandardCopyOption.ATOMIC_MOVE,StandardCopyOption.REPLACE_EXISTING);}
        catch(AtomicMoveNotSupportedException e) {Files.move(temporary,target,StandardCopyOption.REPLACE_EXISTING);}
    }

}

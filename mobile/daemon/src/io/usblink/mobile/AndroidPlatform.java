package io.usblink.mobile;

import android.os.Build;
import android.os.Process;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.TimeUnit;

final class AndroidPlatform implements Platform {
    public long elapsedMillis(){return android.os.SystemClock.elapsedRealtime();}
    private String scheduleBoot;
    public synchronized String bootIdentity(){
        if(scheduleBoot==null)try{scheduleBoot=new String(java.nio.file.Files.readAllBytes(java.nio.file.Paths.get("/proc/sys/kernel/random/boot_id")),java.nio.charset.StandardCharsets.US_ASCII).trim();}catch(IOException e){scheduleBoot="";}
        return scheduleBoot;
    }
    private final TcpAdb tcp;
    private final String serial;
    private final DeviceNames names;
    private final SharingStartup startup;
    private final AdbdRoot adbRoot;
    AndroidPlatform(Path state) {
        this(state,Paths.get("/data/adb/modules/usblink-mobile"));
    }
    AndroidPlatform(Path state,Path module) {
        adbRoot=new AdbdRoot(state,new AndroidAdbdRootAccess(module));
        String id="";
        if(TransportFactory.USB)try{id=command("/system/bin/getprop","ro.serialno").trim();}catch(IOException ignored){}
        serial=id;
        Map<String,String> properties=new java.util.LinkedHashMap<>();
        for(String key:DeviceNames.MARKET_PROPERTIES) {
            try{String value=command("/system/bin/getprop",key).trim();properties.put(key,value);if(!DeviceNames.clean(value).isEmpty())break;}
            catch(IOException ignored){ /* Read-only naming must not prevent service startup. */ }
        }
        String configured="";
        try{configured=command("/system/bin/settings","get","global","device_name").trim();}catch(IOException ignored){}
        names=new DeviceNames(properties,configured,Build.MODEL);
        TcpFirewall firewall=new TcpFirewall(AndroidPlatform::command,android.os.SystemClock::elapsedRealtime);
        startup=new SharingStartup(new SharingStartup.SystemState(){
            public boolean bootCompleted()throws IOException{return command("/system/bin/getprop","sys.boot_completed").trim().equals("1");}
            public String firewallSnapshot()throws IOException{return firewall.snapshot();}
            public long elapsed(){return android.os.SystemClock.elapsedRealtime();}
        });
        tcp=new TcpAdb(state,new TcpAdb.SystemAccess() {
            public String property(String name)throws IOException{return command("/system/bin/getprop",name).trim();}
            public void tcpProperty(String value)throws IOException{command("/system/bin/setprop","service.adb.tcp.port",value);}
            public void restart()throws IOException{adbRoot.beforeSystemRestart();command("/system/bin/setprop","ctl.restart","adbd");adbRoot.afterSystemRestart();}
            public void stop()throws IOException{adbRoot.beforeSystemStop();command("/system/bin/setprop","ctl.stop","adbd");adbRoot.afterSystemStop();}
            public boolean listening(int port)throws IOException{return !listenerInodes(port).isEmpty();}
            public boolean ownedListener(int port)throws IOException{return systemOwnsListener(port);}
            public void protect()throws IOException{try{firewall.install();}catch(IOException e){throw new IOException("无法建立 IPv4 / IPv6 调试端口防护，已取消共享");}}
            public void verifyProtection()throws IOException{try{firewall.verify();}catch(IOException e){throw new IOException("调试端口防护已丢失，共享已暂停，请关闭共享重试");}}
            public void maintainProtection()throws IOException {
                try{firewall.maintain();}
                catch(IOException e){throw new IOException(e.getMessage()+"，共享已暂停，请关闭共享后检查系统网络组件",e);}
            }
            public void unprotect()throws IOException{firewall.remove();}
            public void requireAuthorization()throws IOException {
                if(!property("ro.adb.secure").equals("1"))throw new IOException("系统未启用 ADB 身份认证，无法安全共享；模块不会关闭认证");
                if(!command("/system/bin/settings","get","global","adb_enabled").trim().equals("1"))throw new IOException("请在开发者选项开启 USB 调试，用于电脑 RSA 授权");
            }
            public String bootId()throws IOException{return new String(Files.readAllBytes(Paths.get("/proc/sys/kernel/random/boot_id")),StandardCharsets.US_ASCII).trim();}
            public long elapsed(){return android.os.SystemClock.elapsedRealtime();}
            public void pause()throws IOException{try{Thread.sleep(100);}catch(InterruptedException e){Thread.currentThread().interrupt();throw new IOException("等待调试服务恢复已中断");}}
        });
    }
    @Override public Map<String,Object> device() {
        return Json.map("model",names.model,"name",names.deviceName,"modelCode",names.modelCode,"serial",serial,"androidVersion",Build.VERSION.RELEASE,"sdk",Build.VERSION.SDK_INT,"root",Process.myUid()==0);
    }
    public void recoverTcp()throws IOException{tcp.restore();}
    public void startTcp()throws IOException{tcp.start();}
    public int tcpPort()throws IOException{return tcp.port();}
    public String sharingStartupProblem()throws IOException{return startup.pending();}
    public int maintainTcpPort()throws IOException{return tcp.maintainPort();}
    public void stopTcp()throws IOException{tcp.restore();}
    @Override public Map<String,Object> adbRoot(boolean refresh) { return refresh?adbRoot.status():adbRoot.cached(); }
    @Override public void setAdbdRoot(boolean enabled)throws IOException {
        try{adbRoot.set(enabled);}finally{tcp.observeRestart();}
    }
    @Override public void restoreAdbdRoot()throws IOException {adbRoot.restoreOwned();}
    @Override public Map<String,Object> diagnostics() {
        Boolean usb=null,authentication=null;String selinux=null;Object uid=null;
        try{String value=command("/system/bin/toybox","timeout","3","/system/bin/settings","get","global","adb_enabled").trim();usb=value.equals("1")?Boolean.TRUE:value.equals("0")?Boolean.FALSE:null;}catch(IOException ignored){}
        try{String value=command("/system/bin/getprop","ro.adb.secure").trim();authentication=value.equals("1")?Boolean.TRUE:value.equals("0")?Boolean.FALSE:null;}catch(IOException ignored){}
        try{String value=new String(Files.readAllBytes(Paths.get("/sys/fs/selinux/enforce")),StandardCharsets.US_ASCII).trim();selinux=value.equals("1")?"enforcing":value.equals("0")?"permissive":null;}catch(IOException ignored){}
        Map<String,Object> observed=adbRoot(true);Object value=observed.get("uid");
        if(value instanceof Number && ((Number)value).intValue()>=0)uid=value;
        return Json.map("usbDebugging",usb,"authentication",authentication,"selinux",selinux,"adbdUid",uid);
    }
    @Override public String exportDiagnostics(String text)throws IOException {
        byte[] bytes=text.getBytes(StandardCharsets.UTF_8);if(bytes.length>65536)throw new IOException("报告过大，请复制内容");
        try {
            Path dir=Paths.get("/sdcard/Download");Files.createDirectories(dir);
            Path output=Files.createTempFile(dir,"USBLink-diagnostics-",".txt");
            try{Files.write(output,bytes);}catch(IOException e){Files.deleteIfExists(output);throw e;}
            return output.toString();
        }catch(IOException e){throw new IOException("无法保存到 Download，请使用复制报告");}
    }
    // Confirm that the private TCP listener belongs to system adbd, regardless of
    // whether the ROM or another tool supplies its privileges. Never change them.
    private static boolean isSystemAdbd(Path process)throws IOException {
        String name=new String(Files.readAllBytes(process.resolve("comm")),StandardCharsets.UTF_8).trim();
        if(!name.equals("adbd") && !name.equals("adbd_real") && !name.equals("usblink_adbd_re"))return false;
        if(!AndroidAdbdRootAccess.systemExecutable(process))return false;
        String context=new String(Files.readAllBytes(process.resolve("attr/current")),StandardCharsets.UTF_8).trim();
        String status=new String(Files.readAllBytes(process.resolve("status")),StandardCharsets.UTF_8);
        String stat=new String(Files.readAllBytes(process.resolve("stat")),StandardCharsets.US_ASCII);
        if(!java.util.regex.Pattern.compile("(?m)^PPid:\\s+1\\s*$").matcher(status).find())return false;
        return AdbdIdentity.matches(process.getFileName().toString(),status,stat,context);
    }
    @Override public void openDebugSettings() throws IOException {
        String output=command("/system/bin/am","start","--user","0","-a","android.settings.APPLICATION_DEVELOPMENT_SETTINGS");
        if(output.contains("Error:") || output.contains("Exception"))throw new IOException("无法打开开发者选项，请在系统设置中手动进入 USB 调试");
    }
    @Override public void requireUsbDebugging() throws IOException {
        String value;
        try { value=command("/system/bin/toybox","timeout","3","/system/bin/settings","get","global","adb_enabled").trim(); }
        catch(IOException error) { throw new IOException("无法确认 USB 调试状态，未开启共享；请检查系统设置后重试"); }
        if(value.equals("1"))return;
        if(value.equals("0"))throw new IOException("请先在开发者选项开启 USB 调试，再开启共享");
        throw new IOException("USB 调试状态未知，未开启共享；请确认系统设置后重试");
    }
    static String command(String... args) throws IOException {
        java.lang.Process child=new ProcessBuilder(args).redirectErrorStream(true).start();
        boolean listing=args.length==5 && args[3].equals("-S");
        int limit=listing?65536:8192;
        ByteArrayOutputStream out=new ByteArrayOutputStream();
        boolean[] complete={false};
        Thread reader=new Thread(() -> {
            try(java.io.InputStream stream=child.getInputStream()) {
                byte[] b=new byte[1024];int n;boolean truncated=false;
                while((n=stream.read(b))!=-1) {
                    if(out.size()+n>limit)truncated=true;
                    if(!truncated)out.write(b,0,n);
                }
                complete[0]=!truncated;
            }catch(IOException ignored){ /* An incomplete listing cannot confirm rule order. */ }
        },"usblink-command-output"); reader.setDaemon(true);reader.start();
        try {
            if(!child.waitFor(5,TimeUnit.SECONDS)) {child.destroyForcibly();throw new IOException("系统命令超时，操作结果需重新核验");}
            reader.join(500);
            if(child.exitValue()!=0)throw new IOException("系统拒绝了操作，请检查模块 Root 权限");
            if(listing && (reader.isAlive() || !complete[0] || out.size()==0))
                throw new IOException("系统未返回完整的防护规则");
            return new String(out.toByteArray(),StandardCharsets.UTF_8);
        }catch(InterruptedException e) {Thread.currentThread().interrupt();child.destroyForcibly();throw new IOException("操作已取消");}
    }
    private static Set<String> listenerInodes(int port) throws IOException {
        Set<String> inodes=new HashSet<>();
        for(String table:new String[]{"/proc/net/tcp","/proc/net/tcp6"}) {
            Path path=Paths.get(table);if(!Files.exists(path))continue;
            for(String line:Files.readAllLines(path,StandardCharsets.US_ASCII)) {
                String[] columns=line.trim().split("\\s+");
                if(columns.length<10 || !columns[3].equals("0A"))continue;
                String local=columns[1];int colon=local.lastIndexOf(':');if(colon<0)continue;
                try {if(Integer.parseInt(local.substring(colon+1),16)==port)inodes.add("socket:["+columns[9]+"]");}
                catch(NumberFormatException ignored){}
            }
        }
        return inodes;
    }
    private static boolean systemOwnsListener(int port) throws IOException {
        Set<String> inodes=listenerInodes(port);
        if(inodes.isEmpty())return false;
        try(DirectoryStream<Path> processes=Files.newDirectoryStream(Paths.get("/proc"))) {
            for(Path process:processes) {
                if(!process.getFileName().toString().matches("[0-9]+"))continue;
                try {
                    if(!isSystemAdbd(process))continue;
                    try(DirectoryStream<Path> descriptors=Files.newDirectoryStream(process.resolve("fd"))) {
                        for(Path descriptor:descriptors) {
                            try {inodes.remove(Files.readSymbolicLink(descriptor).toString());}
                            catch(IOException ignored){}
                        }
                    }
                }catch(IOException ignored) { /* Processes can exit while enumerating /proc. Fail closed below. */ }
            }
        }
        // Do not accept one adbd socket if a different process owns another address on this port.
        return inodes.isEmpty();
    }
}

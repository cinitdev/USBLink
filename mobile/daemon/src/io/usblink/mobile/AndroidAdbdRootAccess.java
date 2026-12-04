package io.usblink.mobile;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.Map;
import java.util.concurrent.TimeUnit;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Uses manager capabilities only during explicit local Root operations. */
final class AndroidAdbdRootAccess implements AdbdRoot.Access {
    private static final String KSU="/data/adb/ksud";
    private static final String KSU_LIBRARY="/data/adb/ksu/lib/libadbroot.so";
    private final Path module;
    AndroidAdbdRootAccess(Path module) { this.module=module; }
    public String bootId() throws IOException { return read(Paths.get("/proc/sys/kernel/random/boot_id")); }
    public long elapsed() { return android.os.SystemClock.elapsedRealtime(); }
    public void pause() throws IOException {
        try { Thread.sleep(100); }
        catch(InterruptedException e) { Thread.currentThread().interrupt();throw new IOException("权限切换观察已中断"); }
    }
    static String read(Path path) throws IOException {
        return new String(Files.readAllBytes(path),StandardCharsets.UTF_8).replace("\0","").trim();
    }
    static boolean systemExecutable(Path process) {
        for(String executable:new String[]{"/apex/com.android.adbd/bin/adbd","/system/bin/adbd","/apex/com.android.adbd/bin/adbd_real","/system/bin/adbd_real"}) {
            try { if(Files.isSameFile(process.resolve("exe"),process.resolve("root"+executable)))return true; }
            catch(IOException ignored) {}
        }
        // Own runtime records also cover the two deliberate transition windows:
        // prepared binds over the old executable, and detached binds before restart.
        try {
            Path root=Paths.get("/dev/usblink-adbd-v3");
            if(!Files.isDirectory(root) || !trustedDirectory(root))return false;
            String boot=read(Paths.get("/proc/sys/kernel/random/boot_id"));
            try(DirectoryStream<Path> directories=Files.newDirectoryStream(root)) {
                for(Path dir:directories) {
                    if(!dir.getFileName().toString().matches("[a-f0-9]{32}") || !trustedDirectory(dir) || !read(dir.resolve("boot")).equals(boot))continue;
                    if(Files.isSameFile(process.resolve("exe"),dir.resolve("bin/usblink_adbd_real")))return true;
                    String identity=process.getFileName()+":"+statIdentity(read(process.resolve("stat")));
                    if(identity.equals(read(dir.resolve("before.identity")))) {
                        android.system.StructStat inode=android.system.Os.stat(process.resolve("exe").toString());
                        if((inode.st_dev+":"+inode.st_ino).equals(read(dir.resolve("before.inode"))))return true;
                    }
                }
            }
        }catch(Exception ignored) {}
        return false;
    }
    private static boolean trustedDirectory(Path dir)throws android.system.ErrnoException {
        android.system.StructStat stat=android.system.Os.lstat(dir.toString());
        return android.system.OsConstants.S_ISDIR(stat.st_mode) && stat.st_uid==0 && (stat.st_mode&0077)==0;
    }
    public AdbdRoot.Observation observe() throws IOException {
        AdbdRoot.Observation found=null;
        try(DirectoryStream<Path> processes=Files.newDirectoryStream(Paths.get("/proc"))) {
            for(Path process:processes) {
                String pid=process.getFileName().toString();if(!pid.matches("[0-9]+"))continue;
                try {
                    String name=read(process.resolve("comm"));
                    if(!name.equals("adbd") && !name.equals("adbd_real") && !name.equals("usblink_adbd_re"))continue;
                    String status=read(process.resolve("status"));
                    if(!Pattern.compile("(?m)^PPid:\\s+1\\s*$").matcher(status).find())continue;
                    String stat=read(process.resolve("stat")),context=read(process.resolve("attr/current"));
                    if(!AdbdIdentity.matches(pid,status,stat,context) || !systemExecutable(process))
                        throw new IOException("发现无法核验身份的 adbd，未接管其权限");
                    Matcher uid=Pattern.compile("(?m)^Uid:\\s+(\\d+)").matcher(status);if(!uid.find())throw new IOException("无法确认 adbd UID");
                    String[] fields=stat.substring(stat.lastIndexOf(") ")+2).split("\\s+");
                    String maps=read(process.resolve("maps")),injection="";
                    Matcher portable=Pattern.compile("(?:/dev/usblink-adbd-v3/[a-f0-9]{32}|/apex/com.android.adbd)/lib64/libusblink_adbd_([a-f0-9]{32})\\.so").matcher(maps);
                    if(portable.find())injection="portable:"+portable.group(1);
                    else if(maps.contains(KSU_LIBRARY))injection="ksu";
                    AdbdRoot.Observation current=new AdbdRoot.Observation(pid+":"+fields[19],Integer.parseInt(uid.group(1)),context,injection);
                    // Re-read start ticks before accepting a /proc snapshot across a restart.
                    if(!statIdentity(read(process.resolve("stat"))).equals(fields[19]))throw new IOException("adbd 正在切换，请稍后重新检测");
                    if(found!=null)throw new IOException("检测到多个系统 adbd，未接管其权限");
                    found=current;
                }catch(java.nio.file.NoSuchFileException ignored) { /* Exited during the read. */ }
            }
        }
        return found;
    }
    private static String statIdentity(String stat)throws IOException {
        int at=stat.lastIndexOf(") ");if(at<0)throw new IOException("无法确认 adbd 进程身份");
        String[] fields=stat.substring(at+2).split("\\s+");if(fields.length<20)throw new IOException("无法确认 adbd 进程身份");
        return fields[19];
    }
    private String manager() throws IOException {
        String version=execute("/system/bin/su","-v").trim().toLowerCase(java.util.Locale.ROOT);
        String domain=read(Paths.get("/proc/self/attr/current"));
        if(domain.equals("u:r:ksu:s0") && Files.isExecutable(Paths.get(KSU)))return "ksu";
        if(version.contains("apatch") && domain.equals("u:r:magisk:s0") && Files.isExecutable(Paths.get("/data/adb/apd")))return "apatch";
        if(version.contains("magisk") && domain.equals("u:r:magisk:s0"))return "magisk";
        throw new IOException("无法核验当前 Root 管理器，暂不支持权限切换");
    }
    private String ksuCheck()throws IOException { return execute(KSU,"feature","check","adb_root").trim(); }
    private int ksuValue()throws IOException {
        String value=execute(KSU,"feature","get","adb_root");
        Matcher matcher=Pattern.compile("(?m)^Value: (0|1)\\s*$").matcher(value);
        if(!matcher.find())throw new IOException("无法读取 KernelSU 当前内核功能状态");
        return Integer.parseInt(matcher.group(1));
    }
    public String provider(AdbdRoot.Observation observation) throws IOException {
        if(observation==null || observation.uid!=2000)throw new IOException("请先确认系统 adbd 正在以普通 Shell 身份运行");
        String manager=manager();
        if(manager.equals("ksu")) {
            String state=ksuCheck();
            if(state.equals("managed") || state.equals("forced"))throw new IOException("KernelSU 的 ADB Root 由其他配置管理，USBLink 不会接管");
            if(state.equals("supported")) {
                if(ksuValue()!=0)throw new IOException("KernelSU 已由外部开启 ADB Root，尚未确认实际生效，USBLink 不会接管");
                if(!Files.isRegularFile(Paths.get(KSU_LIBRARY)))throw new IOException("KernelSU 缺少原生 ADB Root 库，请先在管理器修复安装");
                return "ksu";
            }
            if(!state.equals("unsupported"))throw new IOException("无法确认 KernelSU 的 ADB Root 支持状态");
        }
        nativeCall("probe",observation.identity,manager);
        return "portable";
    }
    public void enable(String provider,String token,AdbdRoot.Observation before) throws IOException {
        try {
            if(!execute("/system/bin/getprop","ro.adb.secure").trim().equals("1"))throw new IOException("系统未启用 ADB 身份认证，未开启 Root 模式");
            if(!execute("/system/bin/settings","get","global","adb_enabled").trim().equals("1"))throw new IOException("请先开启系统 USB 调试");
            AdbdRoot.Observation current=observe();
            if(current==null || current.uid!=2000 || !current.identity.equals(before.identity))throw new IOException("调试服务身份已变化，未切换权限");
            if(!provider.equals(provider(current)))throw new IOException("Root 能力已变化，未切换权限");
        }catch(IOException error){throw new AdbdRoot.NoChangeException(error.getMessage(),error);}
        if(provider.equals("ksu")) {
            execute(KSU,"feature","set","adb_root","1");
            if(ksuValue()!=1)throw new IOException("KernelSU 未接受 ADB Root 设置");
        } else {
            nativeCall("prepare",token,before.identity,manager());
            nativeCall("enable",token,before.identity);
        }
    }
    public void disable(String provider,String token) throws IOException {
        if(provider.equals("ksu")) {
            if(!ksuCheck().equals("supported"))throw new IOException("KernelSU 的 ADB Root 已被其他配置管理，未覆盖");
            if(ksuValue()!=0)execute(KSU,"feature","set","adb_root","0");
            if(ksuValue()!=0)throw new IOException("KernelSU 未关闭 ADB Root 功能");
        } else {
            nativeCall("disable",token);
            nativeCall("detach",token);
        }
    }
    public void restart() throws IOException { execute("/system/bin/setprop","ctl.restart","adbd"); }
    public void cleanup(String provider,String token) throws IOException {
        if(provider.equals("portable"))nativeCall("remove",token);
    }
    public boolean owns(String provider,String token,AdbdRoot.Observation observation) throws IOException {
        if(observation==null)return false;
        // A disabled feature does not unload the library from a still-running daemon.
        // AdbdRoot additionally verifies our recorded PID/start ticks before cleanup.
        if(provider.equals("ksu"))return observation.injection.equals("ksu") && ksuCheck().equals("supported");
        Map<String,Object> nativeState=nativeCall("status",token);
        return Boolean.TRUE.equals(nativeState.get("owned")) && Boolean.TRUE.equals(nativeState.get("injected"))
                && Boolean.TRUE.equals(nativeState.get("privateExe")) && observation.identity.equals(nativeState.get("identity"))
                && observation.context.equals("u:r:"+nativeState.get("domain")+":s0")
                && observation.injection.equals("portable:"+token);
    }
    private Map<String,Object> nativeCall(String... arguments)throws IOException {
        String[] command=new String[arguments.length+1];command[0]=module.resolve("bin/adbd-root-bridge").toString();
        System.arraycopy(arguments,0,command,1,arguments.length);
        try {
            Map<String,Object> result=Json.object(Json.parse(execute(command)));
            if(!Boolean.TRUE.equals(result.get("ok")))throw new IOException("原生 adbd Root 适配拒绝了操作");
            return result;
        }catch(IllegalArgumentException error){throw new IOException("原生 adbd Root 状态格式无效");}
    }
    private static String execute(String... args)throws IOException {
        java.lang.Process process=new ProcessBuilder(args).redirectErrorStream(true).start();
        ByteArrayOutputStream output=new ByteArrayOutputStream();
        Thread reader=new Thread(()->{try {byte[] bytes=new byte[1024];int count;while((count=process.getInputStream().read(bytes))!=-1) {if(output.size()+count<=16384)output.write(bytes,0,count);}}catch(IOException ignored){}},"usblink-root-output");
        reader.setDaemon(true);reader.start();
        try {
            if(!process.waitFor(12,TimeUnit.SECONDS)){process.destroyForcibly();throw new IOException("调试服务 Root 系统操作超时，需重新核验状态");}
            reader.join(500);
            String text=new String(output.toByteArray(),StandardCharsets.UTF_8);
            if(process.exitValue()!=0) {
                String code="";
                try {Object value=Json.object(Json.parse(text.trim())).get("error");if(value instanceof String && ((String)value).matches("[A-Z0-9_]{1,64}"))code="（"+value+"）";}catch(Exception ignored){}
                throw new IOException("系统拒绝 adbd Root 操作"+code+"，请检查管理器与 ROM 支持情况");
            }
            return text;
        } catch(InterruptedException e) {Thread.currentThread().interrupt();process.destroyForcibly();throw new IOException("调试服务 Root 操作已中断，需重新核验状态");}
    }
}

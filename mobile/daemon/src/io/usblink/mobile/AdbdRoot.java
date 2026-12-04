package io.usblink.mobile;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.AtomicMoveNotSupportedException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.PosixFilePermissions;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.UUID;

/** Explicit, boot-scoped adbd privilege operations; observation never repairs state. */
public final class AdbdRoot {
    /** Access preflight rejected before its first system mutation. */
    public static final class NoChangeException extends IOException {
        public NoChangeException(String message,Throwable cause){super(message,cause);}
    }
    public static final class Observation {
        public final String identity,context,injection;
        public final int uid;
        public Observation(String identity,int uid,String context,String injection) {
            this.identity=identity;this.uid=uid;this.context=context;this.injection=injection;
        }
    }
    public interface Access {
        Observation observe() throws IOException;
        String provider(Observation before) throws IOException;
        String bootId() throws IOException;
        void enable(String provider,String token,Observation before) throws IOException;
        void disable(String provider,String token) throws IOException;
        void restart() throws IOException;
        void cleanup(String provider,String token) throws IOException;
        boolean owns(String provider,String token,Observation observation) throws IOException;
        long elapsed();
        void pause() throws IOException;
    }
    private static final long WAIT_MS=8_000;
    private final Path file;
    private final Access access;
    private Map<String,Object> cached=Json.map("state","unknown","enabled",false,"active",null,
            "owned",false,"supported",false,"provider",null,"problem","尚未检测 adbd 权限");
    private String problem="";

    public AdbdRoot(Path directory,Access access) {
        this.file=directory.resolve("runtime").resolve("adbd-root-owner-v3.json");this.access=access;
    }
    public synchronized Map<String,Object> cached(){return new LinkedHashMap<>(cached);}
    public synchronized Map<String,Object> status() {
        Observation observation=null;Journal journal=null;String provider=null,state="unknown",error=problem;
        Boolean active=null;boolean owned=false,supported=false,enabled=false;
        try {
            journal=load();
            if(journal!=null) {provider=journal.provider;enabled=true;if(error.isEmpty())error=journal.problem;}
            observation=access.observe();
            if(valid(observation)) {
                active=observation.uid==0;
                owned=journal!=null && mayRestore(journal,observation);
                if(observation.uid==0) {
                    state=owned?(journal.phase.equals("active")?"on":"error"):"external";
                    supported=owned;enabled=owned;
                    if(journal!=null && !owned && error.isEmpty())error="adbd 权限来源已变化，保留恢复记录，不接管外部 Root";
                } else if(journal!=null) {
                    state="error";supported=owned;
                    if(error.isEmpty())error="上次权限操作尚未清理，请关闭本模块的 Root 模式以恢复";
                } else {
                    try {provider=checkedProvider(access.provider(observation));supported=true;state="off";}
                    catch(IOException e) {state="unsupported";error=message(e);}
                }
            } else if(observation==null && journal!=null && journal.phase.equals("system-stopped")) {
                active=false;owned=true;supported=true;state="off";
                if(error.isEmpty())error="adbd 已停止，可关闭本模块保留的 Root 配置";
            } else {
                if(journal!=null){owned=true;supported=true;}
                if(error.isEmpty())error="尚未确认运行中 adbd 的实际权限";
            }
        } catch(IOException|RuntimeException e) {
            state="unknown";error=message(e);
            if(journal!=null){owned=true;supported=true;}
        }
        cached=Json.map("state",state,"enabled",enabled,"active",active,"owned",owned,
                "supported",supported,"external",Boolean.TRUE.equals(active)&&!owned,
                "canToggle",supported,"provider",provider,"problem",error,
                "pidIdentity",observation==null?"":observation.identity,
                "uid",observation==null?-1:observation.uid,"context",observation==null?"":observation.context,
                "observedAt",access.elapsed());
        return cached();
    }
    public synchronized Map<String,Object> set(boolean enabled)throws IOException {
        problem="";
        try {
            Journal journal=load();
            if(!enabled) {
                if(journal==null) {
                    Observation current=access.observe();
                    if(current!=null && current.uid==0)throw new IOException("调试服务已由其他工具提供 Root，不能由 USBLink 关闭");
                    return status();
                }
                restore(journal);return status();
            }
            Observation before=access.observe();
            if(journal!=null) {
                if(journal.phase.equals("active") && valid(before) && before.uid==0 && mayRestore(journal,before))return status();
                throw new IOException("上次 Root 操作仍有恢复记录，请先关闭并完成清理");
            }
            if(!valid(before))throw new IOException("无法确认运行中 adbd 权限，未执行切换");
            if(before.uid==0)throw new IOException("调试服务已有外部 Root 权限，USBLink 不接管");
            if(!before.injection.isEmpty())throw new IOException("调试服务已有其他权限注入，USBLink 不覆盖");
            journal=new Journal(access.bootId(),checkedProvider(access.provider(before)),UUID.randomUUID().toString().replace("-",""),before.identity);
            save(journal); // Durable intent before any privilege mutation.
            try {
                journal.phase="enabling";save(journal);
                access.enable(journal.provider,journal.token,before);
                journal.phase="restarting";save(journal);
                access.restart();
                Observation after=waitFor(before.identity,0,journal);
                journal.identity=after.identity;journal.phase="active";journal.problem="";save(journal);
                return status();
            } catch(IOException|RuntimeException failure) {
                if(failure instanceof NoChangeException) {
                    Files.deleteIfExists(file);
                    throw new IOException(shortError("调试服务 Root 条件已变化，未修改权限："+message(failure)),failure);
                }
                journal.problem=message(failure);
                try {save(journal);}catch(IOException recordFailure){failure.addSuppressed(recordFailure);}
                try {restore(journal);}catch(IOException|RuntimeException restoreFailure){
                    journal.problem=message(failure)+"；恢复未完成："+message(restoreFailure);
                    try {save(journal);}catch(IOException ignored){ }
                    failure.addSuppressed(restoreFailure);
                }
                throw new IOException(shortError("调试服务 Root 开启失败："+message(failure)+
                        (Files.exists(file)?"；恢复记录已保留，请检查状态后关闭恢复":"；已恢复普通调试")),failure);
            }
        } catch(IOException e) {problem=message(e);status();throw e;}
    }
    /** Best effort caller must still run independent TCP cleanup if this throws. */
    public synchronized void restoreOwned()throws IOException {
        Journal journal=load();if(journal==null)return;
        try {restore(journal);problem="";status();}
        catch(IOException e){problem=message(e);status();throw e;}
    }
    /** Called only around a system-adbd restart explicitly owned by TCP sharing. */
    public synchronized void beforeSystemRestart()throws IOException {beforeSystemChange(false);}
    public synchronized void beforeSystemStop()throws IOException {beforeSystemChange(true);}
    private void beforeSystemChange(boolean stop)throws IOException {
        Journal journal=load();if(journal==null)return;
        Observation current=access.observe();
        boolean stopped=current==null && journal.phase.equals("system-stopped");
        if(!stopped && (!valid(current) || current.uid!=0 || !mayRestore(journal,current)))
            throw new IOException("共享切换前无法证明 adbd Root 来源，未重启服务");
        if(current!=null)journal.identity=current.identity;
        journal.phase=stop?"system-stopping":"system-restarting";
        journal.deadline=access.elapsed()+WAIT_MS;save(journal);
    }
    public synchronized void afterSystemRestart()throws IOException {
        Journal journal=load();if(journal==null)return;
        if(!journal.phase.equals("system-restarting") || access.elapsed()>journal.deadline)
            throw new IOException("本次共享重启的 adbd 身份确认已过期");
        Observation current=waitFor(journal.identity,0,journal);
        if(access.elapsed()>journal.deadline)throw new IOException("共享重启后的 adbd 身份确认超时");
        journal.identity=current.identity;journal.phase="active";journal.deadline=0;save(journal);
    }
    public synchronized void afterSystemStop()throws IOException {
        Journal journal=load();if(journal==null)return;
        if(!journal.phase.equals("system-stopping"))throw new IOException("没有本模块发起的 adbd 停止操作");
        for(int attempts=0;attempts<100;attempts++) {
            if(access.observe()==null) {journal.phase="system-stopped";journal.deadline=0;save(journal);return;}
            if(access.elapsed()>=journal.deadline)break;
            access.pause();
        }
        throw new IOException("共享关闭后尚未确认 adbd 停止");
    }
    private void restore(Journal journal)throws IOException {
        Observation before=access.observe();
        boolean missingDuringAttempt=before==null && (journal.phase.equals("enabling") || journal.phase.equals("restarting"));
        boolean intentionallyStopped=before==null && (journal.phase.equals("system-stopped") || journal.phase.equals("system-stopping"));
        if(!missingDuringAttempt && !intentionallyStopped && (!valid(before) || !mayRestore(journal,before)))
            throw new IOException("无法证明当前 adbd 属于本模块，未修改其权限");
        if(before!=null && before.uid==2000 && before.injection.isEmpty() && journal.provider.equals("ksu") &&
                !(journal.phase.equals("enabling") || journal.phase.equals("restarting") || journal.phase.equals("restoring") || journal.phase.equals("cleanup")))
            access.provider(before); // A different plain daemon plus external enabled flag is not ours to revoke.
        boolean needsRestart=!intentionallyStopped && (before==null || before.uid==0 || !before.injection.isEmpty());
        String previous=before==null?journal.before:before.identity;
        if(before!=null && before.uid==0)journal.identity=before.identity;
        journal.phase="disabling";save(journal);
        access.disable(journal.provider,journal.token);
        if(needsRestart) {
            journal.phase="restoring";save(journal);
            access.restart();
            waitFor(previous,2000,journal);
        }
        journal.phase="cleanup";save(journal);
        access.cleanup(journal.provider,journal.token);
        Files.deleteIfExists(file);
    }
    private Observation waitFor(String previous,int expectedUid,Journal journal)throws IOException {
        long deadline=access.elapsed()+WAIT_MS;IOException last=null;
        for(int attempts=0;attempts<100;attempts++) {
            try {
                Observation current=access.observe();
                if(valid(current) && !previous.equals(current.identity) && current.uid==expectedUid) {
                    if(expectedUid==0 && access.owns(journal.provider,journal.token,current))return current;
                    if(expectedUid==2000 && current.injection.isEmpty())return current;
                }
            }catch(IOException e){last=e;}
            if(access.elapsed()>=deadline)break;
            access.pause();
        }
        throw new IOException(expectedUid==0?"未确认新的 adbd 已获得本模块 Root 权限":"未确认新的 adbd 已恢复普通 Shell 权限",last);
    }
    private boolean mayRestore(Journal journal,Observation current)throws IOException {
        if(!valid(current))return false;
        // A plain shell daemon needs only owned-provider cleanup, never another restart.
        if(current.uid==2000 && current.injection.isEmpty()) {
            if(journal.provider.equals("ksu") && journal.phase.equals("active") && !current.identity.equals(journal.identity)) {
                try{access.provider(current);}catch(IOException unavailable){return false;}
            }
            return true;
        }
        if(!access.owns(journal.provider,journal.token,current))return false;
        if(journal.provider.equals("portable"))return true; // Unique loaded token is stronger than PID.
        if(!journal.identity.isEmpty())return journal.identity.equals(current.identity);
        // Before activation has been committed, only our one new daemon may be accepted.
        return (journal.phase.equals("enabling") || journal.phase.equals("restarting"))
                && !journal.before.equals(current.identity);
    }
    private static boolean valid(Observation o) {
        return o!=null && o.identity!=null && !o.identity.isEmpty() && o.context!=null && !o.context.isEmpty()
                && o.injection!=null && (o.uid==0 || o.uid==2000);
    }
    private static String checkedProvider(String p)throws IOException {
        if(!"ksu".equals(p) && !"portable".equals(p))throw new IOException("当前 Root 管理器不支持可核验的 adbd Root 切换");
        return p;
    }
    private Journal load()throws IOException {
        if(!Files.exists(file,LinkOption.NOFOLLOW_LINKS))return null;
        if(!Files.isRegularFile(file,LinkOption.NOFOLLOW_LINKS) || Files.size(file)>4096)
            throw new IOException("调试服务 Root 恢复记录不可读取，未执行切换");
        try {
            Map<String,Object> value=Json.object(Json.parse(new String(Files.readAllBytes(file),StandardCharsets.UTF_8)));
            if(Json.integer(value,"version")!=3)throw new IllegalArgumentException();
            String boot=Json.string(value,"boot");
            if(!boot.equals(access.bootId()))return null; // Never restore privileges across a reboot.
            Journal j=new Journal(boot,checkedProvider(Json.string(value,"provider")),Json.string(value,"token"),Json.string(value,"before"));
            j.phase=Json.string(value,"phase");j.identity=Json.string(value,"identity");j.problem=Json.string(value,"problem");
            Object deadline=value.get("deadline");if(deadline instanceof Number)j.deadline=((Number)deadline).longValue();
            if(!j.token.matches("[0-9a-f]{32}") || j.before.length()>128 || j.identity.length()>128 ||
                    !j.phase.matches("prepared|enabling|restarting|active|disabling|restoring|cleanup|system-restarting|system-stopping|system-stopped"))throw new IllegalArgumentException();
            return j;
        }catch(IllegalArgumentException e){throw new IOException("调试服务 Root 恢复记录损坏，未执行切换",e);}
    }
    private void save(Journal j)throws IOException {
        Files.createDirectories(file.getParent());
        byte[] bytes=Json.stringify(Json.map("version",3,"boot",j.boot,"provider",j.provider,"token",j.token,
                "before",j.before,"identity",j.identity,"phase",j.phase,"deadline",j.deadline,"problem",shorten(j.problem))).getBytes(StandardCharsets.UTF_8);
        if(bytes.length>4096)throw new IOException("调试服务 Root 恢复记录超出限制");
        Path temporary=file.resolveSibling(file.getFileName()+".new");
        if(Files.isSymbolicLink(temporary) || Files.isSymbolicLink(file))throw new IOException("拒绝符号链接恢复记录");
        try(FileChannel channel=FileChannel.open(temporary,StandardOpenOption.CREATE,StandardOpenOption.TRUNCATE_EXISTING,StandardOpenOption.WRITE)){
            try{Files.setPosixFilePermissions(temporary,PosixFilePermissions.fromString("rw-------"));}catch(UnsupportedOperationException ignored){ }
            ByteBuffer b=ByteBuffer.wrap(bytes);while(b.hasRemaining())channel.write(b);channel.force(true);
        }
        try{Files.move(temporary,file,StandardCopyOption.ATOMIC_MOVE,StandardCopyOption.REPLACE_EXISTING);}
        catch(AtomicMoveNotSupportedException e){Files.move(temporary,file,StandardCopyOption.REPLACE_EXISTING);}
    }
    private static String message(Throwable e){return shorten(e.getMessage()==null?e.getClass().getSimpleName():e.getMessage());}
    private static String shortError(String value){return value.length()>170?value.substring(0,170):value;}
    private static String shorten(String value){return value.length()>512?value.substring(0,512):value;}
    private static final class Journal {
        final String boot,provider,token,before;
        String phase="prepared",identity="",problem="";
        long deadline;
        Journal(String boot,String provider,String token,String before){this.boot=boot;this.provider=provider;this.token=token;this.before=before;}
    }
}

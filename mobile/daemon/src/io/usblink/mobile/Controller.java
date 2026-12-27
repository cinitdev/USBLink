package io.usblink.mobile;

import java.io.Closeable;
import java.io.IOException;
import java.util.Map;

/** Serialized state: preference, system adbd readiness and mesh listener are distinct. */
public final class Controller implements Closeable {
    private final Platform platform;
    private final MeshNetwork mesh;
    private final SharingStore store;
    private final SharingTransport proxy;
    private final int listenPort;
    private final String version;
    private final PresenceServer presence;
    private String presenceProblem;
    private volatile boolean enabled;
    private boolean recovered,startAttempted,blocked,closed,offClean;
    private int connectPort;
    private String state="off",problem,storeProblem;
    private ConnectionEvents events;
    private String eventState,eventNetwork;
    private Map<String,Object> lastDiagnosis;
    private volatile SharingSchedule schedule;
    private volatile ComputerAccess access;
    synchronized void access(ComputerAccess value){access=value;}
    // Never acquire the controller lock from transport admission or the expiry guard.
    void enforceDeadline(){proxy.enforceAccess();}
    long deadlineDelayMillis(){long left=schedule.remaining();return left<0?0:Math.max(1,Math.min(1000,left));}
    synchronized void events(ConnectionEvents journal){events=journal;proxy.events(event->journal.record("connection",String.valueOf(event.get("code")),String.valueOf(event.getOrDefault("peer",""))));journal.record("service","SERVICE_STARTED","");}
    private void record(String kind,String code){if(events!=null)events.record(kind,code,"");}
    private void observeEvents(){
        if(events==null)return;
        if(!state.equals(eventState)){record("sharing","SHARING_"+state.toUpperCase(java.util.Locale.ROOT));eventState=state;}
        try {
            Map<String,Object> net=mesh.status();
            String reason=mesh.unavailableReason();
            String unavailable=reason!=null && reason.matches("network_[a-z_]{1,50}")?reason.toUpperCase(java.util.Locale.ROOT):"NETWORK_UNAVAILABLE";
            String value=!enabled?"NETWORK_PAUSED":Boolean.TRUE.equals(net.get("statusDegraded"))?"NETWORK_UNCONFIRMED":Boolean.TRUE.equals(net.get("running"))?"NETWORK_READY":mesh.localIp()!=null?"RELAY_UNAVAILABLE":unavailable;
            // Same-state address changes are significant too; addresses never enter the message/code.
            String identity=value+":"+mesh.localIp();
            if(!identity.equals(eventNetwork)){record("network",value);eventNetwork=identity;}
        }catch(IOException ignored){}
    }
    public Controller(Platform platform,MeshNetwork mesh,SharingStore store,SharingTransport proxy) {this(platform,mesh,store,proxy,proxy.usb()?3240:3242,"0.0.0");}
    public Controller(Platform platform,MeshNetwork mesh,SharingStore store,SharingTransport proxy,String version) {this(platform,mesh,store,proxy,proxy.usb()?3240:3242,version);}
    Controller(Platform platform,MeshNetwork mesh,SharingStore store,SharingTransport proxy,int listenPort) {this(platform,mesh,store,proxy,listenPort,"0.0.0");}
    private Controller(Platform platform,MeshNetwork mesh,SharingStore store,SharingTransport proxy,int listenPort,String version) {
        this.platform=platform;this.mesh=mesh;this.store=store;this.proxy=proxy;this.listenPort=listenPort;this.version=version;
        presence=new PresenceServer(listenPort==0?0:3241);
        try{enabled=store.load();}catch(IOException e){storeProblem=e.getMessage();}
        try{schedule=new SharingSchedule(platform,store.timing(),enabled);}catch(IOException e){storeProblem=e.getMessage();enabled=false;try{schedule=new SharingSchedule(platform,Json.map(),false);}catch(IOException impossible){throw new IllegalStateException(impossible);}}
        proxy.admission(socket->{
            if(!schedule.permits() || !mesh.allowsPeer(socket.getInetAddress().getHostAddress()))return ()->false;
            try{
                ComputerIdentity identity=ComputerIdentity.query(socket,mesh.presenceKey());
                java.util.function.BooleanSupplier permission=access==null?()->true:access.permit(identity);
                return new SharingTransport.Permission(identity,()->schedule.permits() && mesh.allowsPeer(socket.getInetAddress().getHostAddress()) && permission.getAsBoolean());
            }catch(IOException e){return ()->false;}
        });
    }
    public synchronized void tick() {
        if(closed)return;
        try{
            expireSharing();
            if(enabled && recovered && !blocked){mesh.setEnabled(true);mesh.tick();}
            proxy.enforceAccess();
            reconcile();
        }catch(Exception e){if(!blocked)fail("组网检查失败，共享已暂停，请检查网络状态");}
        finally{updatePresence();observeEvents();}
    }
    private void updatePresence() {
        try {
            if(closed || !enabled){presence.stop();presenceProblem=null;return;}
            String ip=mesh.localIp();byte[] key=mesh.presenceKey();
            if(closed || ip==null || ip.isEmpty() || key==null){presence.stop();presenceProblem=null;return;}
            int phase=state.equals("error")?PresenceServer.FAILED:!recovered?PresenceServer.PREPARING:
                !enabled?PresenceServer.OFF:proxy.active("adb")?PresenceServer.READY:PresenceServer.PREPARING;
            presence.configure(ip,key,phase+(proxy.usb()?4:0));
            presence.export(proxy.export());
            String observedState=state;
            String preparation=state.equals("waiting_system") || state.equals("starting")?problem:null;
            presence.metadata(peer->{
                ComputerIdentity identity=ComputerIdentity.query(peer,key);
                String decision=access==null?"unrestricted":access.observe(identity);
                Map<String,Object> value=schedule.status();value.put("enabled",schedule.permits());value.put("access",decision);value.put("sharingMode",mesh.sharingMode());value.put("pathAllowed",mesh.allowsPeer(peer.getInetAddress().getHostAddress()));
                value.put("sharingState",observedState);value.put("preparation",preparation);
                value.put("occupancy",proxy.occupancy());return value;
            });presenceProblem=null;
        }catch(IOException e){presence.stop();presenceProblem=e.getMessage();}
    }
    private void block(String message){
        presence.phase(PresenceServer.FAILED+(proxy.usb()?4:0));
        proxy.stopAll("sharing_error");connectPort=0;state="error";problem=message;blocked=true;
    }
    private void fail(String message){
        block(message);
        try{platform.stopTcp();}catch(IOException cleanup){problem=message+"；"+cleanup.getMessage();}
    }
    private void stopSharingAndNetwork()throws IOException {
        presence.stop();proxy.stopAll();connectPort=0;
        IOException failure=null;
        try{platform.stopTcp();}catch(IOException e){failure=e;}
        // Network shutdown is required even if restoring adbd fails; retain its protection journal.
        try{mesh.setEnabled(false);}catch(IOException e){failure=new IOException(failure==null?e.getMessage():failure.getMessage()+"；"+e.getMessage());}
        if(failure!=null)throw failure;
        startAttempted=false;offClean=true;
    }
    private void reconcile() {
        if(blocked && !recovered)return;
        boolean restoring=false;
        try {
            if(!recovered){restoring=true;platform.recoverTcp();recovered=true;restoring=false;}
            if(blocked)return;
            if(!enabled) {
                restoring=true;if(!offClean)stopSharingAndNetwork();
                state=storeProblem==null?"off":"error";problem=storeProblem;return;
            }
            if(schedule.expired()){expireSharing();return;}
            if(storeProblem!=null){fail(storeProblem);return;}
            mesh.setEnabled(true);
            if(startAttempted)connectPort=platform.maintainTcpPort();
            // Observe boot/firewall stability while the embedded bridge starts.
            // This never changes adbd or opens a listener before network readiness.
            String preparation=startAttempted?null:platform.sharingStartupProblem();
            String ip=mesh.localIp();
            // A network outage revokes the proxy but does not repeatedly restart system adbd.
            if(ip==null || ip.isEmpty()){proxy.stopAll(mesh.unavailableReason());state="waiting_network";problem="等待设备网络就绪";return;}
            if(!startAttempted){
                if(preparation!=null){state="waiting_system";problem=preparation;return;}
                startAttempted=true;platform.startTcp();connectPort=platform.tcpPort();
            }
            if(connectPort==0){proxy.stopAll("adbd_unavailable");state="starting";problem="正在等待系统调试服务监听";return;}
            proxy.presenceKey(mesh.presenceKey());
            proxy.configure("adb",ip,listenPort,connectPort);state="sharing";problem=null;
        }catch(IOException e){if(restoring)block(e.getMessage());else fail(e.getMessage());}
    }
    private void changeSharing(boolean next)throws IOException {
        if(next && blocked)throw new IOException("上次共享未完成，请先关闭共享，确认恢复后再开启");
        if(next)platform.requireUsbDebugging();
        offClean=false;
        if(!next){enabled=false;blocked=false;presence.stop();proxy.stopAll();connectPort=0;}
        SharingSchedule changed=schedule.copy();changed.toggle(next);
        if(!next)schedule=changed;
        try{store.save(next,changed.data());schedule=changed;storeProblem=null;enabled=next;}
        catch(IOException e){enabled=false;schedule.toggle(false);proxy.stopAll();storeProblem="共享已撤销，但开关保存失败；重启后可能恢复，请检查模块数据目录";reconcile();throw new IOException(storeProblem);}
        reconcile();if(state.equals("error"))throw new IOException(problem);
    }
    private void expireSharing()throws IOException {
        if(!schedule.expired())return;
        schedule.expire();enabled=false;blocked=false;offClean=false;presence.stop();proxy.stopAll("sharing_expired");
        record("sharing","SHARING_EXPIRED");
        try{store.save(false,schedule.data());storeProblem=null;}catch(IOException e){storeProblem="限时共享已停止，但关闭状态保存失败；保存的截止时间仍会阻止恢复共享";}
        reconcile();
    }
    public synchronized Map<String,Object> handle(String action,Map<String,Object> input)throws IOException {
        if(action.equals("set-sharing"))presence.phase(PresenceServer.PREPARING+(proxy.usb()?4:0));
        if(action.equals("create-mesh") || action.equals("join-mesh") || action.equals("leave-mesh") || action.equals("set-relay"))presence.stop();
        Map<String,Object> result;
        try { result=perform(action,input); }
        finally { if(!readOnly(action)){updatePresence();observeEvents();} }
        return action.equals("computer-access") || action.equals("pairing-code") || action.equals("history") || action.equals("get-adbd-root") || action.equals("diagnostics") || action.equals("export-diagnostics")?result:status();
    }
    // Export writes only a user-requested report; it must not wake sharing reconciliation.
    static boolean readOnly(String action){return action.equals("computer-access") || action.equals("status") || action.equals("pairing-code") || action.equals("history") || action.equals("get-adbd-root") || action.equals("diagnostics") || action.equals("export-diagnostics") || action.equals("connection-events");}
    private Map<String,Object> perform(String action,Map<String,Object> input)throws IOException {
        switch(action) {
            case "set-sharing-mode":
                String mode=SharingMode.parse(input.get("mode")).value;
                if(!mode.equals(mesh.sharingMode()) || Boolean.TRUE.equals(mesh.status().get("modeBlocked"))){
                    presence.stop();proxy.stopAll("sharing_mode_changed");
                    try{mesh.setSharingMode(mode);}finally{state="waiting_network";problem="正在按共享方式准备网络，电脑需手动连接";}
                    record("network","SHARING_MODE_CHANGED");reconcile();
                }
                return status();
            case "computer-access":if(access==null)throw new IOException("当前模块不支持电脑访问管理");return access.page(input);
            case "set-computer-access":
                if(access==null || !(input.get("enabled") instanceof Boolean))throw new IllegalArgumentException("访问管理开关无效");
                access.setEnabled((Boolean)input.get("enabled"));proxy.enforceAccess();return status();
            case "edit-computer-access":
                if(access==null)throw new IOException("当前模块不支持电脑访问管理");access.edit(input);proxy.enforceAccess();return status();
            case "set-sharing-limit":
                expireSharing();SharingSchedule changed=schedule.copy();changed.limit(Json.integer(input,"minutes"));
                store.save(enabled,changed.data());schedule=changed;updatePresence();return status();
            case "status":return status();
            case "get-adbd-root":return platform.adbRoot(true);
            case "diagnostics":lastDiagnosis=Diagnostics.report(status(),platform.diagnostics(),events==null?null:events.page(java.util.Collections.emptyMap()));return lastDiagnosis;
            case "export-diagnostics":
                if(lastDiagnosis==null || !String.valueOf(lastDiagnosis.get("generatedAt")).equals(String.valueOf(input.get("generatedAt"))))throw new IOException("诊断报告已更新，请重新诊断后导出");
                return Json.map("path",platform.exportDiagnostics(Diagnostics.text(lastDiagnosis)));
            case "set-adbd-root":
                if(!(input.get("enabled") instanceof Boolean))throw new IllegalArgumentException("Root 开关值无效");
                boolean nextRoot=(Boolean)input.get("enabled");
                Map<String,Object> rootState=platform.adbRoot(true);
                if(nextRoot && (Boolean.TRUE.equals(rootState.get("active")) || !Boolean.TRUE.equals(rootState.get("supported"))))
                    throw new IOException("当前 adbd 权限状态不允许接管，请先重新检测");
                if(!nextRoot && !Boolean.TRUE.equals(rootState.get("owned")))
                    throw new IOException("当前 adbd Root 不由本模块提供，未更改权限");
                if(nextRoot)platform.requireUsbDebugging();
                presence.phase(PresenceServer.PREPARING+(proxy.usb()?4:0));
                proxy.stopAll("adbd_permission_change");connectPort=0;
                // Never route Root errors through fail(), changeSharing(), or store.save().
                // Existing network and sharing intent survive; TCP observation resumes later.
                record("root",nextRoot?"ROOT_ENABLE_REQUESTED":"ROOT_DISABLE_REQUESTED");
                try{platform.setAdbdRoot(nextRoot);record("root",nextRoot?"ROOT_ENABLED":"ROOT_DISABLED");}
                catch(IOException e){record("root","ROOT_SWITCH_FAILED");throw e;}
                finally{if(enabled){state="starting";problem="正在确认调试服务恢复；电脑需手动连接";}}
                return status();
            case "history":
                if(proxy.history()==null)throw new IOException("当前模块不支持历史记录");
                return proxy.history().page(input);
            case "clear-history":
                if(proxy.history()==null)throw new IOException("当前模块不支持历史记录");
                proxy.history().clear();return status();
            case "set-sharing":
                if(!(input.get("enabled") instanceof Boolean))throw new IllegalArgumentException("共享开关值无效");
                record("sharing",Boolean.TRUE.equals(input.get("enabled"))?"SHARING_ENABLE_REQUESTED":"SHARING_DISABLE_REQUESTED");
                try{changeSharing((Boolean)input.get("enabled"));}catch(IOException e){record("sharing","SHARING_SWITCH_FAILED");throw e;}return status();
            case "create-mesh":proxy.stopAll();mesh.create();reconcile();return status();
            case "join-mesh":proxy.stopAll();mesh.join(Json.string(input,"code"));reconcile();return status();
            case "leave-mesh":
                IOException failure=null;
                try{changeSharing(false);}catch(IOException e){failure=e;}
                try{mesh.leave();}catch(IOException e){if(failure==null)failure=e;}
                if(failure!=null)throw failure;return status();
            case "set-network-engine":
                if(enabled)throw new IOException("请先关闭共享，切换组网核心后再手动开启");
                mesh.setEngine(Json.string(input,"engine"));return status();
            case "pairing-code":return Json.map("code",mesh.pairingCode());
            case "open-debug-settings":platform.openDebugSettings();return status();
            case "set-relay":proxy.stopAll();mesh.setRelay(Json.string(input,"relay"));reconcile();return status();
            case "disconnect":proxy.disconnect(Json.string(input,"id"));return status();
            default:throw new IllegalArgumentException("不支持的操作");
        }
    }
    public synchronized Map<String,Object> status()throws IOException {
        boolean active=enabled && proxy.active("adb");
        return Json.map("version",version,"device",platform.device(),"adbRoot",platform.adbRoot(false),
            "sharing",Json.map("enabled",enabled,"active",active,"state",state,"problem",problem,"timing",schedule.status()),"access",access==null?null:access.summary(),
            "debug",Json.map("mode",proxy.usb()?"usb-adb-experimental":"system-tcp","enabled",connectPort>0,"connectAddress",active?mesh.localIp()+":"+proxy.boundPort("adb"):null),
            "appSession",Json.map("ready",presence.active(),"problem",presenceProblem),
            "mesh",mesh.status(),"sessions",proxy.snapshot(),"sampleMs",System.nanoTime()/1_000_000,"observedAt",System.currentTimeMillis(),"events",events==null?null:events.summary(),"lastDisconnect",proxy.lastDisconnect(),"history",proxy.history()==null?null:proxy.history().page(0),"settings",Json.map("relay",mesh.relay()),"features",Json.map("externalUsb",false));
    }
    synchronized int observationDelaySeconds(){return !enabled && offClean && state.equals("off")?5:2;}
    @Override public synchronized void close() {
        if(closed)return;closed=true;record("service","SERVICE_STOPPED");presence.close();proxy.close();
        try{platform.restoreAdbdRoot();}catch(IOException e){problem=e.getMessage();}
        try{platform.stopTcp();}catch(IOException e){problem=e.getMessage();}finally{mesh.stop();}
        // The supervisor separately verifies recovery after this process has exited.
    }
}

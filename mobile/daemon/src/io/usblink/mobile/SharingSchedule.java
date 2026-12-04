package io.usblink.mobile;
import java.io.IOException;
import java.util.Map;

/** Persisted deadline plus suspend-aware same-boot clock. Never renewed by observation. */
final class SharingSchedule {
    private final Platform clock;
    private long minutes,start,deadline,anchorWall,anchorElapsed,elapsedBase;
    private String boot="";
    private boolean enabled,expired;
    SharingSchedule(Platform clock,Map<String,Object> saved,boolean enabled)throws IOException {
        this.clock=clock;this.enabled=enabled;
        try {
            minutes=number(saved,"limitMinutes");start=number(saved,"startedAt");deadline=number(saved,"deadlineAt");
            anchorWall=number(saved,"anchorWall");anchorElapsed=number(saved,"anchorElapsed");elapsedBase=number(saved,"elapsedBase");boot=String.valueOf(saved.getOrDefault("boot",""));
            if(minutes>10080 || enabled && minutes>0 && (deadline==0 || start==0))throw new IllegalArgumentException();
            expired=Boolean.TRUE.equals(saved.get("expired"));
        }catch(RuntimeException e){throw new IOException("限时共享设置损坏，请关闭共享后重新设置");}
        if(enabled && start==0){start=clock.wallMillis();anchorWall=start;anchorElapsed=clock.elapsedMillis();boot=clock.bootIdentity();}
    }
    private static long number(Map<String,Object> m,String key){if(!m.containsKey(key))return 0;Object value=m.get(key);if(!(value instanceof Long) && !(value instanceof Integer))throw new IllegalArgumentException();long n=((Number)value).longValue();if(n<0 || n>Long.MAX_VALUE-604800000)throw new IllegalArgumentException();return n;}
    synchronized SharingSchedule copy()throws IOException{return new SharingSchedule(clock,data(),enabled);}
    synchronized void toggle(boolean next){
        if(next && !enabled){start=clock.wallMillis();anchorWall=start;anchorElapsed=clock.elapsedMillis();elapsedBase=0;boot=clock.bootIdentity();deadline=minutes==0?0:start+minutes*60000;expired=false;}
        if(!next){elapsedBase=elapsed();anchorWall=clock.wallMillis();anchorElapsed=clock.elapsedMillis();boot=clock.bootIdentity();deadline=0;}
        enabled=next;
    }
    synchronized void limit(long value){
        if(value<0 || value>10080)throw new IllegalArgumentException("共享时长须为 0 至 10080 分钟，0 表示不限时");
        elapsedBase=elapsed();anchorWall=clock.wallMillis();anchorElapsed=clock.elapsedMillis();boot=clock.bootIdentity();minutes=value;deadline=enabled && value>0?anchorWall+value*60000:0;
    }
    private boolean sameBoot(){return !boot.isEmpty() && boot.equals(clock.bootIdentity()) && clock.elapsedMillis()>=anchorElapsed;}
    synchronized long elapsed(){return start==0?0:!enabled?elapsedBase:Math.max(0,elapsedBase+(sameBoot()?clock.elapsedMillis()-anchorElapsed:Math.max(0,clock.wallMillis()-anchorWall)));}
    synchronized long remaining(){
        if(!enabled || deadline==0)return -1;
        if(clock.wallMillis()<anchorWall-5000)return 0;
        long wall=deadline-clock.wallMillis();
        return Math.max(0,sameBoot()?Math.min(wall,deadline-anchorWall-(clock.elapsedMillis()-anchorElapsed)):wall);
    }
    synchronized boolean expired(){return enabled && deadline>0 && remaining()==0;}
    synchronized void expire(){toggle(false);expired=true;}
    synchronized boolean permits(){return enabled && !expired();}
    synchronized Map<String,Object> status(){return Json.map("limitMinutes",minutes,"startedAt",start,"deadlineAt",deadline,"elapsedMs",elapsed(),"remainingMs",remaining(),"expired",expired);}
    synchronized Map<String,Object> data(){return Json.map("limitMinutes",minutes,"startedAt",start,"deadlineAt",deadline,"anchorWall",anchorWall,"anchorElapsed",anchorElapsed,"elapsedBase",elapsedBase,"boot",boot,"expired",expired);}
}

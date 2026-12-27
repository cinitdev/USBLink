package io.usblink.mobile;

import java.io.Closeable;
import java.nio.file.*;
import java.util.*;
import java.util.concurrent.*;

/** Bounded event journal. Transport callbacks only enqueue fixed, payload-free fields. */
final class ConnectionEvents implements Closeable {
    static final int LIMIT=200, PAGE=50;
    private final List<Map<String,Object>> entries=new ArrayList<>();
    private final Map<Long,Map<String,Object>> dirty=new LinkedHashMap<>();
    private final ScheduledExecutorService writer=Executors.newSingleThreadScheduledExecutor(r->{Thread t=new Thread(r,"usblink-events");t.setDaemon(true);return t;});
    private HistoryDatabase db;
    private long next=1,revision;
    private String epoch=UUID.randomUUID().toString(),problem="";
    private boolean scheduled,closed,clearPending;
    ConnectionEvents(Path state,HistoryDatabase.Factory factory) {
        try {
            Path dir=state.resolve("logs");Files.createDirectories(dir);
            db=factory.open(dir.resolve("connection-events.db"));
            db.exec("CREATE TABLE IF NOT EXISTS events (id INTEGER PRIMARY KEY, at INTEGER NOT NULL, kind TEXT NOT NULL, code TEXT NOT NULL, peer TEXT NOT NULL)");
            db.exec("DELETE FROM events WHERE id NOT IN (SELECT id FROM events ORDER BY id DESC LIMIT 200)");
            entries.addAll(db.query("SELECT id,at,kind,code,peer FROM events ORDER BY id"));
            for(Map<String,Object> entry:entries)next=Math.max(next,((Number)entry.get("id")).longValue()+1);
        } catch(Exception e) {
            if(db!=null)try{db.close();}catch(Exception ignored){}db=null;
            problem="事件数据库不可用，当前仅保留本次运行记录";
        }
    }
    synchronized void record(String kind,String code,String peer) {
        if(closed || !kind.matches("connection|sharing|network|root|service") || !code.matches("[A-Z0-9_]{1,64}"))return;
        String address=peer!=null && (EmbeddedNetwork.alias(peer) || validLegacyPeer(peer))?peer:"";
        Map<String,Object> entry=Json.map("id",next++,"at",System.currentTimeMillis(),"kind",kind,"code",code,"peer",address);
        entries.add(entry);dirty.put(((Number)entry.get("id")).longValue(),entry);
        if(entries.size()>LIMIT)dirty.remove(entries.remove(0).get("id"));
        revision++;schedule();
    }
    private static boolean validLegacyPeer(String value) {
        if(!value.matches("[0-9]{1,3}([.][0-9]{1,3}){3}"))return false;
        String[] parts=value.split("[.]");
        for(String part:parts)if(Integer.parseInt(part)>255)return false;
        return !parts[0].equals("0") && !parts[0].equals("127") && Integer.parseInt(parts[0])<224;
    }
    private void schedule(){if(db!=null && !scheduled && !closed){scheduled=true;writer.schedule(this::persist,300,TimeUnit.MILLISECONDS);}}
    synchronized Map<String,Object> summary(){return Json.map("revision",revision,"epoch",epoch,"count",entries.size(),"problem",problem);}
    synchronized Map<String,Object> page(Map<String,Object> input) {
        Object cursor=input.getOrDefault("before",0L);
        if(!(cursor instanceof Number) || ((Number)cursor).longValue()<0)throw new IllegalArgumentException("事件游标无效");
        long before=((Number)cursor).longValue();
        if(before>0 && !epoch.equals(input.get("epoch")))throw new IllegalArgumentException("事件记录已更新，请返回最新记录");
        String filter=String.valueOf(input.getOrDefault("filter","all"));
        if(!filter.matches("all|connection|sharing|network|root|service"))throw new IllegalArgumentException("事件分类无效");
        List<Object> rows=new ArrayList<>();boolean more=false;
        for(int i=entries.size()-1;i>=0;i--){Map<String,Object> entry=entries.get(i);if(before>0 && ((Number)entry.get("id")).longValue()>=before)continue;
            if(!filter.equals("all") && !filter.equals(entry.get("kind")))continue;
            if(rows.size()==PAGE){more=true;break;}rows.add(new LinkedHashMap<>(entry));}
        Map<String,Object> result=summary();result.put("entries",rows);result.put("hasMore",more);result.put("filter",filter);return result;
    }
    synchronized Map<String,Object> clear(){entries.clear();dirty.clear();epoch=UUID.randomUUID().toString();revision++;clearPending=true;schedule();return page(Collections.emptyMap());}
    private void persist() {
        Map<Long,Map<String,Object>> batch;boolean clear;String generation;
        synchronized(this){batch=new LinkedHashMap<>(dirty);dirty.clear();clear=clearPending;clearPending=false;generation=epoch;}
        boolean ok=false;
        try {
            db.begin();
            try {
                if(clear)db.exec("DELETE FROM events");
                for(Map<String,Object> row:batch.values())db.exec("INSERT OR REPLACE INTO events (id,at,kind,code,peer) VALUES (?,?,?,?,?)",row.get("id"),row.get("at"),row.get("kind"),row.get("code"),row.get("peer"));
                db.exec("DELETE FROM events WHERE id NOT IN (SELECT id FROM events ORDER BY id DESC LIMIT 200)");ok=true;
            }finally{db.end(ok);}
            synchronized(this){if(!problem.isEmpty()){problem="";revision++;}}
        }catch(Exception e){ok=false;synchronized(this){problem="事件写入失败，当前记录可能未保存";revision++;
            if(epoch.equals(generation)){clearPending|=clear;for(Map<String,Object> row:entries){Long id=((Number)row.get("id")).longValue();if(batch.containsKey(id))dirty.putIfAbsent(id,row);}}
        }}
        finally{synchronized(this){scheduled=false;if(ok && (!dirty.isEmpty() || clearPending))schedule();}}
    }
    @Override public void close(){synchronized(this){if(closed)return;closed=true;if(db!=null)writer.execute(this::persist);}writer.shutdown();try{writer.awaitTermination(2,TimeUnit.SECONDS);}catch(InterruptedException e){Thread.currentThread().interrupt();}if(writer.isTerminated() && db!=null)try{db.close();}catch(Exception ignored){}}
}

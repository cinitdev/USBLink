package io.usblink.mobile;

import java.io.*;
import java.nio.file.*;
import java.util.*;
import java.util.concurrent.ConcurrentHashMap;
import java.util.function.BooleanSupplier;

/** Local-only approval store. Address/name is display data, never an access key. */
final class ComputerAccess implements Closeable {
    private HistoryDatabase db;
    private final Map<String,String> decisions=new ConcurrentHashMap<>();
    private volatile boolean enabled,available;
    private volatile long revision;
    private String problem="";
    ComputerAccess(Path root,HistoryDatabase.Factory factory) {
        try {
            Path dir=root.resolve("config");Files.createDirectories(dir);db=factory.open(dir.resolve("computer-access.db"));
            db.exec("CREATE TABLE IF NOT EXISTS settings (id INTEGER PRIMARY KEY CHECK(id=1), enabled INTEGER NOT NULL)");
            db.exec("CREATE TABLE IF NOT EXISTS computers (seq INTEGER PRIMARY KEY AUTOINCREMENT, identity TEXT UNIQUE NOT NULL, name TEXT NOT NULL, remark TEXT NOT NULL DEFAULT '', decision TEXT NOT NULL, peer TEXT NOT NULL, seen INTEGER NOT NULL)");
            db.exec("INSERT OR IGNORE INTO settings(id,enabled) VALUES(1,0)");
            enabled=((Number)db.query("SELECT enabled FROM settings WHERE id=1").get(0).get("enabled")).intValue()==1;
            for(Map<String,Object> row:db.query("SELECT identity,decision FROM computers"))decisions.put((String)row.get("identity"),(String)row.get("decision"));
            available=true;
        }catch(Exception e){problem="电脑访问设置不可用，已拒绝新连接，请检查模块数据目录";}
    }
    synchronized String observe(ComputerIdentity computer)throws IOException {
        if(!available)throw new IOException(problem);
        if(computer==null)return enabled?"unverified":"unrestricted";
        long now=System.currentTimeMillis();String decision=decisions.get(computer.id);
        if(decision==null) {
            // Resource bound applies only to unsolicited pending requests, not approved computers.
            if(decisions.values().stream().filter("pending"::equals).count()>=256)return enabled?"pending":"unrestricted";
            db.exec("INSERT INTO computers(identity,name,decision,peer,seen) VALUES(?,?,?,?,?)",computer.id,computer.name,"pending",computer.peer,now);
            decisions.put(computer.id,"pending");decision="pending";revision++;
        } else {
            db.exec("UPDATE computers SET name=?,peer=?,seen=? WHERE identity=? AND (seen<? OR peer<>? OR name<>?)",computer.name,computer.peer,now,computer.id,now-60000,computer.peer,computer.name);
        }
        return enabled?decision:"unrestricted";
    }
    BooleanSupplier permit(ComputerIdentity computer)throws IOException {
        observe(computer);String id=computer==null?null:computer.id;
        return ()->available && (!enabled || id!=null && "allowed".equals(decisions.get(id)));
    }
    synchronized Map<String,Object> summary(){return Json.map("enabled",enabled,"available",available,"revision",revision,"pending",decisions.values().stream().filter("pending"::equals).count(),"problem",problem);}
    synchronized Map<String,Object> page(Map<String,Object> input)throws IOException {
        if(!available)throw new IOException(problem);
        Object cursor=input.getOrDefault("after",0L);if(!(cursor instanceof Long) && !(cursor instanceof Integer))throw new IllegalArgumentException("查询游标无效");
        long after=((Number)cursor).longValue();
        String query=String.valueOf(input.getOrDefault("query","")).trim();if(after<0 || query.length()>80)throw new IllegalArgumentException("查询参数无效");
        String pattern="%"+query.replace("\\","\\\\").replace("%","\\%").replace("_","\\_")+"%";
        List<Map<String,Object>> rows=db.query("SELECT seq,identity,name,remark,decision,peer,seen FROM computers WHERE seq>? AND (name LIKE ? ESCAPE '\\' OR remark LIKE ? ESCAPE '\\' OR peer LIKE ? ESCAPE '\\') ORDER BY seq LIMIT 51",after,pattern,pattern,pattern);
        boolean more=rows.size()>50;if(more)rows.remove(50);
        Map<String,Object> result=summary();result.put("entries",rows);result.put("hasMore",more);return result;
    }
    synchronized void setEnabled(boolean next)throws IOException {if(!available)throw new IOException(problem);db.exec("UPDATE settings SET enabled=? WHERE id=1",next?1:0);enabled=next;revision++;}
    synchronized void edit(Map<String,Object> input)throws IOException {
        if(!available)throw new IOException(problem);
        String id=Json.string(input,"identity");if(!decisions.containsKey(id))throw new IOException("该电脑记录已经更新，请刷新");
        String decision=Json.string(input,"decision"),remark=Json.string(input,"remark").trim();
        if(!decision.matches("allowed|blocked|pending") || remark.length()>80 || remark.matches("(?s).*[\\p{Cntrl}].*"))throw new IllegalArgumentException("电脑访问设置无效");
        db.exec("UPDATE computers SET decision=?,remark=? WHERE identity=?",decision,remark,id);decisions.put(id,decision);revision++;
    }
    public synchronized void close(){available=false;if(db!=null)try{db.close();}catch(IOException ignored){}}
}

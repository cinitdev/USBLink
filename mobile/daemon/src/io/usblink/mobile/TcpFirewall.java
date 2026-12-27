package io.usblink.mobile;
import java.io.IOException;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.function.LongSupplier;

/** Exact tagged rules only: never flush tables or weaken authentication. */
final class TcpFirewall {
    interface Runner {String run(String... command) throws IOException;}
    private static final String[] BINARIES={"/system/bin/iptables","/system/bin/ip6tables"};
    private static final String[] CHAINS={"INPUT","OUTPUT"};
    private static final long REPAIR_WINDOW_MS=60_000;
    private final Runner runner;
    private final LongSupplier elapsed;
    private final ArrayDeque<Long> repairs=new ArrayDeque<>();
    TcpFirewall(Runner runner){this(runner,()->System.nanoTime()/1_000_000);}
    TcpFirewall(Runner runner,LongSupplier elapsed){this.runner=runner;this.elapsed=elapsed;}
    private static final String[][] RULES={
        {"INPUT","!","-i","lo","-p","tcp","--dport","15558","-m","comment","--comment","usblink-adbd-private","-j","DROP"},
        {"OUTPUT","-o","lo","-p","tcp","--dport","15558","-m","owner","!","--uid-owner","0","-m","comment","--comment","usblink-adbd-local","-j","REJECT"},
        {"INPUT","!","-i","lo","-p","tcp","--dport","3240:3242","-m","comment","--comment","usblink-bridge-in","-j","DROP"},
        {"OUTPUT","-o","lo","-p","tcp","--dport","3240:3242","-m","owner","!","--uid-owner","0","-m","comment","--comment","usblink-bridge-local","-j","REJECT"}
    };
    private String execute(String binary,String op,String[] rule)throws IOException {
        List<String> args=new ArrayList<>(Arrays.asList(binary,"-w","2",op,rule[0]));
        if(op.equals("-I"))args.add("1");
        args.addAll(Arrays.asList(rule).subList(1,rule.length));
        return runner.run(args.toArray(new String[0]));
    }
    // An exact -D deletes the FIRST match. Distinguish the replacement so it
    // stays in force while we retire the old rules, without using line numbers.
    private static final String[][] ALTERNATE=alternate();
    private static String[][] alternate() {
        String[][] copy=new String[RULES.length][];
        for(int i=0;i<RULES.length;i++) {
            copy[i]=RULES[i].clone();
            copy[i][Arrays.asList(copy[i]).indexOf("--comment")+1]+="-alt";
        }
        return copy;
    }
    private String[][] active=RULES;
    void install()throws IOException {
        try{verify();return;}catch(IOException absentOrMoved){ /* Guard before enabling or restoring adbd. */ }
        prepend(active);
    }
    private void prepend(String[][] rules)throws IOException {
        for(String binary:BINARIES)for(String[] rule:rules)execute(binary,"-I",rule);
        verify(rules);
    }
    private static final class OrderChanged extends IOException {
        OrderChanged(){super("调试防护规则优先级发生变化");}
    }
    private static final class QueryFailed extends IOException {
        QueryFailed(String location,IOException cause){super(location+" 防护规则读取失败",cause);}
    }
    private String list(String binary,String chain)throws QueryFailed {
        try{return runner.run(binary,"-w","2","-S",chain);}
        catch(IOException e){throw new QueryFailed(location(binary,chain),e);}
    }
    private static String location(String binary,String chain){
        return (binary.endsWith("ip6tables")?"IPv6 ":"IPv4 ")+chain;
    }
    // A failed read can be xtables lock contention. Re-read once, without
    // replaying a mutation or trusting a previous tick. Missing rules are final.
    private void observe()throws IOException {
        try{inspect(active);}
        catch(QueryFailed busy){
            if(Thread.currentThread().isInterrupted())throw busy;
            inspect(active);
        }
    }
    void maintain()throws IOException {
        try{observe();return;}catch(OrderChanged moved){ /* Verify ownership before changing order. */ }
        try{verify();return;}catch(OrderChanged stillMoved){ /* Both families still complete. */ }
        long now=elapsed.getAsLong();
        while(!repairs.isEmpty() && now-repairs.getFirst()>=REPAIR_WINDOW_MS)repairs.removeFirst();
        if(repairs.size()>=3)throw new IOException("一分钟内防护规则顺序被反复改写");
        repairs.addLast(now);
        String[][] old=active,next=active==RULES?ALTERNATE:RULES;
        try {
            prepend(next);
            active=next;
            for(String binary:BINARIES)for(String[] rule:old)execute(binary,"-D",rule);
            verify();
        }catch(IOException failure){throw new IOException("无法完成调试端口防护顺序修复",failure);}
    }
    String snapshot()throws IOException {
        StringBuilder state=new StringBuilder();
        for(String binary:BINARIES)for(String chain:CHAINS)
            state.append(binary).append('/').append(chain).append('\n').append(list(binary,chain)).append('\n');
        return state.toString();
    }
    void verify()throws IOException {verify(active);}
    private void verify(String[][] rules)throws IOException {
        for(String binary:BINARIES)for(String[] rule:rules){
            try{execute(binary,"-C",rule);}
            catch(IOException failure){throw new IOException(location(binary,rule[0])+" 防护规则核验失败",failure);}
        }
        inspect(rules);
    }
    private void inspect(String[][] rules)throws IOException {
        boolean displaced=false;
        for(String binary:BINARIES)for(String chain:CHAINS) {
            List<String> entries=new ArrayList<>();
            for(String line:list(binary,chain).split("\\r?\\n"))
                if(line.startsWith("-A "+chain+" "))entries.add(canonical(line));
            // Compare every selector, owner, port and target. A matching tag
            // alone is not evidence. Check all four chains before any repair.
            int position=0;
            for(int i=rules.length-1;i>=0;i--) {
                if(!chain.equals(rules[i][0]))continue;
                int index=entries.indexOf("-A "+String.join(" ",rules[i]));
                if(index<0)throw new IOException(location(binary,chain)+" 防护规则缺失或已被修改");
                if(index!=position++)displaced=true;
            }
        }
        if(displaced)throw new OrderChanged();
    }
    private static String canonical(String line) {
        return line.replace(" -m tcp","")
            .replaceAll("--comment [\"'](usblink-[a-z-]+)[\"']","--comment $1")
            .replaceAll(" --reject-with (icmp-port-unreachable|icmp6-port-unreachable)$","");
    }
    void remove()throws IOException {
        // On interruption either set may survive. Only remove exact owned
        // entries, after TcpAdb has confirmed the internal listener is gone.
        for(String binary:BINARIES)for(String chain:CHAINS) {
            String listing=list(binary,chain);
            for(String[][] group:new String[][][]{ALTERNATE,RULES})for(String[] rule:group){
                if(!chain.equals(rule[0]))continue;
                String tag=rule[Arrays.asList(rule).indexOf("--comment")+1];
                for(int count=0;listing.contains(tag);count++){
                    if(count>=12)throw new IOException("模块防护规则尚未清理，请重试关闭");
                    execute(binary,"-C",rule);execute(binary,"-D",rule);
                    listing=list(binary,chain);
                }
            }
        }
        repairs.clear();active=RULES;
    }
}

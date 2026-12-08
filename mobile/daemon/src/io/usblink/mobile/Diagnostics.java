package io.usblink.mobile;

import java.util.*;

/** Allow-list report: never copy raw status, config, serials, commands, paths or credentials. */
final class Diagnostics {
    private static Map<String,Object> object(Object value){return value instanceof Map?Json.object(value):Collections.emptyMap();}
    private static boolean yes(Map<String,Object> map,String key){return Boolean.TRUE.equals(map.get(key));}
    private static void check(List<Object> out,String title,String state,String detail){out.add(Json.map("title",title,"state",state,"detail",detail));}
    private static void bool(List<Object> out,String title,Object value,String pass,String failure){check(out,title,value==null?"unknown":Boolean.TRUE.equals(value)?"pass":"issue",value==null?"未能读取实际状态，请稍后重新诊断":Boolean.TRUE.equals(value)?pass:failure);}
    static Map<String,Object> report(Map<String,Object> snapshot,Map<String,Object> environment,Map<String,Object> journal) {
        List<Object> checks=new ArrayList<>();Map<String,Object> sharing=object(snapshot.get("sharing")),mesh=object(snapshot.get("mesh")),debug=object(snapshot.get("debug"));
        check(checks,"模块服务","pass","本地控制服务可响应");
        bool(checks,"USB 调试",environment.get("usbDebugging"),"系统 USB 调试已开启","请在开发者选项开启 USB 调试");
        bool(checks,"ADB 身份认证",environment.get("authentication"),"系统 RSA 身份认证已启用","系统未启用 RSA 认证，模块不会绕过认证要求");
        Object selinux=environment.get("selinux");check(checks,"SELinux",selinux==null?"unknown":"enforcing".equals(selinux)?"pass":"issue",selinux==null?"无法读取 SELinux 状态":"enforcing".equals(selinux)?"Enforcing":"当前不是 Enforcing，请检查系统配置");
        Object uid=environment.get("adbdUid");boolean known=uid instanceof Number && ((Number)uid).intValue()>=0;
        check(checks,"adbd 进程",known?"pass":"unknown",known?"已确认运行身份 · UID "+uid:"尚未确认实际 adbd 身份，可能未运行或观察失败");
        if(!yes(sharing,"enabled")) {
            check(checks,"设备网络","info","共享已关闭，网络暂停属于正常状态");
            check(checks,"共享服务","info","共享已关闭");
        } else {
            long age=System.currentTimeMillis()-number(mesh.get("observedAt"));
            boolean fresh=number(mesh.get("observedAt"))>0 && age>=0 && age<=15000 && !yes(mesh,"statusDegraded");
            check(checks,"设备网络",!yes(mesh,"configured")?"issue":!fresh?"unknown":yes(mesh,"running")?"pass":"issue",
                !yes(mesh,"configured")?"请先创建或加入设备网络":!fresh?"网络观察已过期或尚未完成，不能确认远端路径":yes(mesh,"running")?
                    ("lan".equals(mesh.get("sharingMode"))?"仅局域网模式，本地虚拟网络已就绪，公网中继未启用":yes(mesh,"relayConnected")?"虚拟网络已就绪，公共中继已连接":"虚拟网络已就绪；公共中继未连接，已就绪的局域网通道仍可用"):
                    "本机网络尚未就绪，请检查共享开关及网络状态");
            check(checks,"共享服务",yes(sharing,"active")&&yes(debug,"enabled")?"pass":"issue",yes(sharing,"active")&&yes(debug,"enabled")?"最近状态确认共享监听与调试通道就绪":"共享尚未就绪，请查看首页状态及连接事件");
        }
        Map<String,Object> presence=object(snapshot.get("appSession"));
        if(yes(sharing,"enabled"))check(checks,"电脑发现",yes(presence,"ready")?"pass":"issue",yes(presence,"ready")?"配对应用发现服务可用":"发现服务未就绪，电脑可能暂时看不到手机");
        int sessions=snapshot.get("sessions") instanceof List?((List<?>)snapshot.get("sessions")).size():0;
        check(checks,"当前会话","info",sessions+" 个传输会话；是否已获 RSA 授权需在电脑 ADB 中确认");
        Map<String,Object> history=object(snapshot.get("history"));
        if(history.get("problem") instanceof String && !((String)history.get("problem")).isEmpty())check(checks,"ADB 历史","issue","历史存储不可用，请检查模块数据目录");
        if(journal!=null && journal.get("problem") instanceof String && !((String)journal.get("problem")).isEmpty())check(checks,"连接事件","issue","事件存储异常，部分记录可能未保存");
        List<Object> recent=new ArrayList<>();Map<String,String> peers=new LinkedHashMap<>();
        if(journal!=null && journal.get("entries") instanceof List)for(Object value:(List<?>)journal.get("entries")){
            if(recent.size()>=20)break;Map<String,Object> event=object(value);String code=String.valueOf(event.get("code"));
            if(!code.matches("[A-Z0-9_]{1,64}"))continue;
            String peer=String.valueOf(event.getOrDefault("peer",""));String alias=peer.isEmpty()?"":peers.computeIfAbsent(peer,key->"电脑 "+(peers.size()+1));
            recent.add(Json.map("at",number(event.get("at")),"code",code,"peer",alias));
        }
        String version=String.valueOf(snapshot.get("version"));if(!version.matches("[0-9]+\\.[0-9]+\\.[0-9]+"))version="未知";
        return Json.map("generatedAt",System.currentTimeMillis(),"version",version,"sdk",number(object(snapshot.get("device")).get("sdk")),"checks",checks,"events",recent,
            "note","报告仅包含状态检查和最近 20 条事件；不包含配对码、密钥、设备序列号、网络地址或 ADB 命令与返回内容。未执行测速、修复、重连或权限切换。");
    }
    private static long number(Object value){return value instanceof Number?Math.max(0,((Number)value).longValue()):0;}
    static String text(Map<String,Object> report) {
        StringBuilder out=new StringBuilder("USBLink 诊断报告\n版本：").append(report.get("version")).append(" · Android API ").append(report.get("sdk"))
            .append("\n检查时间：").append(new java.text.SimpleDateFormat("yyyy-MM-dd HH:mm:ss",Locale.ROOT).format(new Date(number(report.get("generatedAt"))))).append("\n\n");
        for(Object value:(List<?>)report.get("checks")){Map<String,Object> row=object(value);out.append('[').append(row.get("state")).append("] ").append(row.get("title")).append("：").append(row.get("detail")).append('\n');}
        out.append("\n最近连接事件\n");
        for(Object value:(List<?>)report.get("events")){Map<String,Object> row=object(value);out.append(new java.text.SimpleDateFormat("MM-dd HH:mm:ss",Locale.ROOT).format(new Date(number(row.get("at"))))).append(' ').append(row.get("code")).append(' ').append(row.get("peer")).append('\n');}
        return out.append('\n').append(report.get("note")).append('\n').toString();
    }
}

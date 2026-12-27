package io.usblink.mobile;

// Previous protocol fixture for the 0.3 upgrade and compatibility tests only.

import java.net.URI;
import java.nio.ByteBuffer;
import java.util.*;

/** Observes the chosen EasyTier route and connection, never guesses from latency. */
final class MeshPaths {
    private MeshPaths(){}
    static Map<String,String> observe(Object value,List<LanDiscovery.Subnet> networks){
        return observe(value,networks,true);
    }
    static Map<String,String> observe(Object value,List<LanDiscovery.Subnet> networks,boolean latencyFirst){
        Map<String,String> result=new HashMap<>();
        if(value instanceof Map)value=((Map<?,?>)value).get("result");
        if(!(value instanceof List))return result;
        for(Object entry:(List<?>)value){
            Map<?,?> pair=map(entry),route=map(pair.get("route")),peer=map(pair.get("peer"));
            String ip=ipv4(map(map(route.get("ipv4_addr")).get("address")).get("addr"));
            if(ip==null)continue;
            Object cost=latencyFirst && route.containsKey("cost_latency_first")?route.get("cost_latency_first"):route.get("cost");
            Object hop=latencyFirst && route.containsKey("next_hop_peer_id_latency_first")?route.get("next_hop_peer_id_latency_first"):route.get("next_hop_peer_id");
            String path="unknown";
            if(cost instanceof Number && ((Number)cost).intValue()>1){
                path="relay";
                for(Object candidate:(List<?>)value){Map<?,?> next=map(candidate);if(Objects.equals(map(next.get("route")).get("peer_id"),hop) && "internet".equals(endpoint(map(next.get("peer")),networks)))path="internet-relay";}
            }
            else if(cost instanceof Number && ((Number)cost).intValue()==1 && Objects.equals(hop,route.get("peer_id"))){
                path=endpoint(peer,networks);
            }
            result.put(ip,path);
        }
        return result;
    }
    private static String endpoint(Map<?,?> peer,List<LanDiscovery.Subnet> networks){
        Map<?,?> tunnel=map(selected(peer).get("tunnel"));
        Object url=map(tunnel.get("resolved_remote_addr")).get("url");
        if(url==null)url=map(tunnel.get("remote_addr")).get("url");
        try {
            String host=new URI(String.valueOf(url)).getHost();
            if(host!=null && MeshManager.validIpv4(host)){
                byte[] address=bytes(host);
                if(networks.stream().anyMatch(net->net.accepts(address)))return "lan";
                if(!LanDiscovery.privateAddress(address) && (address[0]&255)!=127 && (address[0]&255)<224)return "internet";
            }
        }catch(Exception ignored){ /* Unknown endpoint schemas never imply a path. */ }
        return "unknown";
    }
    private static Map<?,?> selected(Map<?,?> peer){
        Object values=peer.get("conns");if(!(values instanceof List))return Collections.emptyMap();
        String id=uuid(map(peer.get("default_conn_id")));List<Map<?,?>> live=new ArrayList<>();
        if(peer.get("default_conn_id")!=null && id==null)return Collections.emptyMap();
        for(Object value:(List<?>)values){Map<?,?> conn=map(value);if(!Boolean.FALSE.equals(conn.get("is_closed")))continue;if(id!=null && id.equals(conn.get("conn_id")))return conn;live.add(conn);}
        return id==null && live.size()==1?live.get(0):Collections.emptyMap();
    }
    static Map<String,String> identities(Object value){
        Map<String,String> result=new HashMap<>();
        if(value instanceof Map)value=((Map<?,?>)value).get("result");
        if(value instanceof List)for(Object row:(List<?>)value){Map<?,?> route=map(map(row).get("route"));String ip=ipv4(map(map(route.get("ipv4_addr")).get("address")).get("addr"));Object id=route.get("peer_id");if(ip!=null && id instanceof Number)result.put(ip,String.valueOf(id));}
        return result;
    }
    private static String uuid(Map<?,?> value){
        ByteBuffer bytes=ByteBuffer.allocate(16);
        for(int i=1;i<=4;i++){Object n=value.get("part"+i);if(!(n instanceof Number))return null;bytes.putInt(((Number)n).intValue());}
        bytes.flip();return new UUID(bytes.getLong(),bytes.getLong()).toString();
    }
    private static String ipv4(Object value){if(!(value instanceof Number))return null;long n=((Number)value).longValue();if(n<0 || n>0xffffffffL)return null;return ((n>>>24)&255)+"."+((n>>>16)&255)+"."+((n>>>8)&255)+"."+(n&255);}
    static byte[] bytes(String ip){String[] parts=ip.split("\\.");byte[] value=new byte[4];for(int i=0;i<4;i++)value[i]=(byte)Integer.parseInt(parts[i]);return value;}
    private static Map<?,?> map(Object value){return value instanceof Map?(Map<?,?>)value:Collections.emptyMap();}
}

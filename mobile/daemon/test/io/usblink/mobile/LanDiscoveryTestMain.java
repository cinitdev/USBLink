package io.usblink.mobile;

import java.nio.ByteBuffer;
import java.util.Arrays;

/** Protocol fixture shared with the desktop tests; never opens a phone/network listener. */
public final class LanDiscoveryTestMain {
    private static int checks;
    private static void check(boolean ok,String message){checks++;if(!ok)throw new AssertionError(message);}
    public static void main(String[] args)throws Exception {
        byte[] key=LanDiscovery.key("usblink-test","test-only"),id=new byte[16],nonce=new byte[16];
        Arrays.fill(id,(byte)3);Arrays.fill(nonce,(byte)7);
        byte[] request=LanDiscovery.packet(1,id,nonce,new byte[4],key);
        byte[] response=LanDiscovery.reply(request,key,id,new byte[]{10,0,0,2});
        check(response!=null && response[8]==2,"same paired network receives a reply");
        check(Arrays.equals(Arrays.copyOfRange(response,25,41),nonce),"response preserves the challenge");
        check(ByteBuffer.wrap(response,45,2).getShort()==11010,"only the encrypted mesh endpoint is advertised");
        byte[] booting=LanDiscovery.reply(request,key,id,new byte[4]);
        check(booting!=null && Arrays.equals(Arrays.copyOfRange(booting,41,45),new byte[4]),"LAN response bootstraps before virtual address allocation");
        check(LanDiscovery.reply(request,new byte[32],id,new byte[]{10,0,0,2})==null,"other pairing is rejected");
        check(LanDiscovery.reply(response,key,id,new byte[]{10,0,0,2})==null,"responses never cause a reply loop");
        for(int i=0;i<request.length;i++){byte[] bad=request.clone();bad[i]^=1;check(LanDiscovery.reply(bad,key,id,new byte[]{10,0,0,2})==null,"modified request rejected at "+i);}
        for(int size:new int[]{0,46,78,80})check(LanDiscovery.reply(Arrays.copyOf(request,size),key,id,new byte[]{10,0,0,2})==null,"invalid packet size");
        LanDiscovery.Subnet subnet=new LanDiscovery.Subnet(new byte[]{(byte)192,(byte)168,1,3},24);
        check(subnet.accepts(new byte[]{(byte)192,(byte)168,1,4}),"same subnet accepted");
        check(!subnet.accepts(new byte[]{(byte)192,(byte)168,2,4}),"other subnet rejected");
        check(!subnet.accepts(new byte[]{(byte)192,(byte)168,1,3}),"self rejected");
        check(!subnet.accepts(new byte[]{(byte)192,(byte)168,1,(byte)255}),"broadcast sender rejected");
        check(!subnet.accepts(new byte[]{8,8,8,8}),"public sender rejected");
        StringBuilder hex=new StringBuilder();for(byte b:response)hex.append(String.format("%02x",b&255));
        // Compare this fixed fixture on the desktop; keys and payload are test-only.
        System.out.println("LAN_FIXTURE="+hex);
        System.out.println("PASS: "+checks+" LAN discovery checks");
    }
}

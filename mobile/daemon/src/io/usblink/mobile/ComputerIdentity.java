package io.usblink.mobile;

import java.io.*;
import java.net.*;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.security.*;
import java.security.spec.X509EncodedKeySpec;
import java.security.interfaces.ECPublicKey;
import java.security.spec.ECGenParameterSpec;
import java.security.spec.ECParameterSpec;
import java.util.*;

/** Independent computer proof, in addition to the shared network key. */
final class ComputerIdentity {
    static final byte[] REQUEST="USBLink computer request v1\0".getBytes(StandardCharsets.US_ASCII);
    static final byte[] RESPONSE="USBLink computer response v1\0".getBytes(StandardCharsets.US_ASCII);
    private static final SecureRandom RANDOM=new SecureRandom();
    final String id,name,peer;
    ComputerIdentity(String id,String name,String peer){this.id=id;this.name=name;this.peer=peer;}
    static ComputerIdentity query(Socket connection,byte[] key) {
        if(key==null || key.length!=32)return null;
        try(Socket socket=new Socket()) {
            socket.bind(new InetSocketAddress(connection.getLocalAddress(),0));
            socket.connect(new InetSocketAddress(connection.getInetAddress(),3241),900);socket.setSoTimeout(1500);socket.setTcpNoDelay(true);
            byte[] nonce=new byte[16];RANDOM.nextBytes(nonce);
            byte[] ports=ByteBuffer.allocate(4).putShort((short)connection.getPort()).putShort((short)connection.getLocalPort()).array();
            DataOutputStream out=new DataOutputStream(socket.getOutputStream());
            out.write("USBLINK7".getBytes(StandardCharsets.US_ASCII));out.write(nonce);out.write(ports);out.write(PresenceServer.tag(key,REQUEST,nonce,ports));
            DataInputStream in=new DataInputStream(socket.getInputStream());int size=in.readInt();
            if(size<1 || size>2048)return null;
            byte[] payload=new byte[size];in.readFully(payload);size=in.readUnsignedShort();if(size<8 || size>80)return null;
            byte[] signature=new byte[size];in.readFully(signature);
            return verify(nonce,ports,payload,signature,connection.getInetAddress().getHostAddress(),connection.getLocalAddress().getHostAddress());
        }catch(Exception ignored){return null;}
    }
    static ComputerIdentity verify(byte[] nonce,byte[] ports,byte[] payload,byte[] signature,String peer,String local)throws Exception {
        Map<String,Object> value=Json.object(Json.parse(new String(payload,StandardCharsets.UTF_8)));
        if(!peer.equals(value.get("desktop")) || !local.equals(value.get("phone")) || Json.integer(value,"phase")!=1)return null;
        byte[] encoded=Base64.getDecoder().decode(Json.string(value,"key"));
        if(encoded.length>128)return null;
        PublicKey key=KeyFactory.getInstance("EC").generatePublic(new X509EncodedKeySpec(encoded));
        AlgorithmParameters parameters=AlgorithmParameters.getInstance("EC");parameters.init(new ECGenParameterSpec("secp256r1"));
        ECParameterSpec expected=parameters.getParameterSpec(ECParameterSpec.class),actual=((ECPublicKey)key).getParams();
        if(!actual.getCurve().equals(expected.getCurve()) || !actual.getGenerator().equals(expected.getGenerator()) || !actual.getOrder().equals(expected.getOrder()) || actual.getCofactor()!=expected.getCofactor())return null;
        Signature verifier=Signature.getInstance("SHA256withECDSA");verifier.initVerify(key);verifier.update(RESPONSE);verifier.update(nonce);verifier.update(ports);verifier.update(payload);
        if(!verifier.verify(signature))return null;
        StringBuilder id=new StringBuilder();for(byte b:MessageDigest.getInstance("SHA-256").digest(encoded))id.append(String.format(Locale.ROOT,"%02x",b&255));
        String name=Json.string(value,"name").replaceAll("[\\p{Cntrl}]","");if(name.length()>80)name=name.substring(0,80);
        return new ComputerIdentity(id.toString(),name,peer);
    }
}

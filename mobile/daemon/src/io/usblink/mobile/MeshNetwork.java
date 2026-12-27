package io.usblink.mobile;
import java.io.IOException;
import java.util.Map;

public interface MeshNetwork {
    Map<String,Object> status() throws IOException;
    String create() throws IOException;
    void join(String code) throws IOException;
    String pairingCode() throws IOException;
    default void setEngine(String engine)throws IOException{throw new IOException("当前模块不支持切换组网核心");}
    void leave() throws IOException;
    void setRelay(String relay) throws IOException;
    void setEnabled(boolean enabled) throws IOException;
    void tick() throws IOException;
    void stop();
    String localIp();
    default String unavailableReason(){return "network_unavailable";}
    String relay();
    byte[] presenceKey() throws IOException;
    default String sharingMode(){return "auto";}
    default void setSharingMode(String value)throws IOException {throw new IOException("当前模块不支持切换共享方式");}
    default boolean allowsPeer(String address){return true;}
}

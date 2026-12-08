package io.usblink.mobile;

import java.io.Closeable;
import java.io.IOException;
import java.util.List;
import java.util.Map;

/** Lifecycle owned by the serialized controller; implementations never initiate imports. */
public interface SharingTransport extends Closeable {
    final class Permission implements java.util.function.BooleanSupplier {
        final String computerId,computerName;
        private final java.util.function.BooleanSupplier allowed;
        Permission(ComputerIdentity identity,java.util.function.BooleanSupplier allowed){
            computerId=identity==null?null:identity.id;computerName=identity==null?null:identity.name;this.allowed=allowed;
        }
        public boolean getAsBoolean(){return allowed.getAsBoolean();}
    }
    void configure(String kind,String ip,int port,int target) throws IOException;
    boolean active(String kind);
    int boundPort(String kind);
    void stopAll();
    default void stopAll(String reason){stopAll();}
    void disconnect(String id) throws IOException;
    List<Map<String,Object>> snapshot();
    void close();
    default boolean usb(){return false;}
    default Map<String,Object> export(){return null;}
    default Map<String,Object> occupancy(){return null;}
    default Map<String,Object> lastDisconnect(){return null;}
    default AdbHistory history(){return null;}
    default void presenceKey(byte[] key){}
    default void events(java.util.function.Consumer<Map<String,Object>> listener){}
    default void admission(java.util.function.Function<java.net.Socket,java.util.function.BooleanSupplier> gate){}
    default void enforceAccess(){}
}

package io.usblink.mobile;
import java.io.IOException;
import java.util.Map;

public interface Platform {
    default long wallMillis(){return System.currentTimeMillis();}
    default long elapsedMillis(){return System.nanoTime()/1_000_000;}
    default String bootIdentity(){return "host-test";}
    Map<String,Object> device();
    void recoverTcp() throws IOException;
    void startTcp() throws IOException;
    int tcpPort() throws IOException;
    default String sharingStartupProblem() throws IOException{return null;}
    default int maintainTcpPort() throws IOException{return tcpPort();}
    void stopTcp() throws IOException;
    void openDebugSettings() throws IOException;
    default void requireUsbDebugging() throws IOException { throw new IOException("无法确认 USB 调试状态，未开启共享"); }
    default Map<String,Object> adbRoot(boolean refresh) { return Json.map("state","unsupported","active",null,"owned",false,"enabled",false,"supported",false,"provider",null,"problem","当前环境未提供 adbd Root 控制"); }
    default void setAdbdRoot(boolean enabled) throws IOException { throw new IOException("当前环境不支持 adbd Root 控制"); }
    default void restoreAdbdRoot() throws IOException {}
    default Map<String,Object> diagnostics(){return Json.map("usbDebugging",null,"authentication",null,"selinux",null,"adbdUid",null);}
    default String exportDiagnostics(String text)throws IOException{throw new IOException("当前环境不支持保存报告，请复制报告内容");}
}

package io.usblink.mobile;

import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.Map;

/** Optional explicitly approved device check, excluded from production JARs. */
public final class AdbdRootCycleMain {
    public static void main(String[] args)throws Exception {
        if(args.length!=2 || !(args[0].equals("k70-ksu-one-cycle") || args[0].equals("k70-ksu-restore-only")) || !args[1].equals("3791fc28"))
            throw new IllegalArgumentException("Explicit K70 one-cycle arguments required");
        if(android.os.Process.myUid()!=0)throw new IllegalStateException("Root local test runner required");
        if(!AndroidPlatform.command("/system/bin/getprop","ro.serialno").trim().equals(args[1]))
            throw new IllegalStateException("Target changed");
        Path state=Paths.get("/data/adb/usblink/runtime/adbd-root-device-check/state");
        Files.createDirectories(state);android.system.Os.chmod(state.toString(),0700);
        AndroidAdbdRootAccess access=new AndroidAdbdRootAccess(Paths.get("/data/adb/modules/usblink-mobile"));
        AdbdRoot root=new AdbdRoot(state,access);
        if(args[0].equals("k70-ksu-restore-only")) {
            root.restoreOwned();
            System.out.println(Json.stringify(Json.map("stage","restored","root",root.status())));
            return;
        }
        if(Files.exists(state.resolve("runtime/adbd-root-owner-v3.json")) ||
                Files.exists(Paths.get("/data/adb/usblink/runtime/adbd-root-owner-v3.json")))
            throw new IllegalStateException("Previous or module-owned cycle record exists; no automatic repeat");
        Map<String,Object> before=root.status();
        System.out.println(Json.stringify(Json.map("stage","before","root",before)));System.out.flush();
        if(!"off".equals(before.get("state")) || !"ksu".equals(before.get("provider")))
            throw new IllegalStateException("Expected ordinary adbd and supported native KSU");
        Files.createFile(state.resolve("cycle.started")); // Never silently replay a previously started cycle.
        boolean on=false;
        try {
            Map<String,Object> result=root.set(true);
            on=Boolean.TRUE.equals(result.get("active"))&&Boolean.TRUE.equals(result.get("owned"));
            System.out.println(Json.stringify(Json.map("stage","enabled","root",result)));System.out.flush();
            if(!on)throw new IllegalStateException("Root not verified");
            Thread.sleep(2000);
        } finally {
            // The same device-local process runs after the remote ADB connection ends.
            // A failed enable already attempts restoration; never replay that mutation.
            if(on) {
                System.out.println(Json.stringify(Json.map("stage","restored","root",root.set(false))));
                System.out.flush();
            }
        }
        System.out.println("PASS: native KSU on/off, process identity and UID verified");
    }
}

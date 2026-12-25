package io.usblink.mobile;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;

public final class ModuleBuildTestMain {
    public static void main(String[] args)throws Exception {
        Path dir=Files.createTempDirectory("usblink-module-build-");
        try {
            Files.write(dir.resolve("module.prop"),"version=0.3.48\n".getBytes(StandardCharsets.UTF_8));
            Files.write(dir.resolve("build.prop"),("version=0.3.47\nbuildId=0123456789abcdef0123456789abcdef\nupdateFormat=1\n").getBytes(StandardCharsets.UTF_8));
            ModuleBuild running=ModuleBuild.read(dir);
            if(!running.version.equals("0.3.47")||!running.id.equals("0123456789abcdef0123456789abcdef"))throw new AssertionError("Staged display metadata must not change actual build identity");
            Files.write(dir.resolve("build.prop"),"version=0.3.48\nbuildId=bad\n".getBytes(StandardCharsets.UTF_8));
            if(!running.version.equals("0.3.47")||!ModuleBuild.read(dir).id.isEmpty())throw new AssertionError("Runtime identity stays captured; malformed id is unconfirmed");
            Files.delete(dir.resolve("build.prop"));
            if(!ModuleBuild.read(dir).version.equals("0.3.48")||!ModuleBuild.read(dir).id.isEmpty())throw new AssertionError("Legacy metadata has no update proof");
            System.out.println("PASS: module runtime identity and staged metadata checks");
        } finally {Files.deleteIfExists(dir.resolve("build.prop"));Files.deleteIfExists(dir.resolve("module.prop"));Files.delete(dir);}
    }
}

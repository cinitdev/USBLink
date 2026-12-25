package io.usblink.mobile;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;

/** Read once at daemon startup; manager-facing module.prop may describe a staged update. */
final class ModuleBuild {
    final String version;
    final String id;
    private ModuleBuild(String version,String id){this.version=version;this.id=id;}
    static ModuleBuild read(Path module) {
        String version="0.0.0",id="";
        Path file=module.resolve("build.prop");
        if(!Files.isRegularFile(file))file=module.resolve("module.prop");
        try {
            for(String line:Files.readAllLines(file,StandardCharsets.UTF_8)) {
                if(line.matches("version=[0-9]+\\.[0-9]+\\.[0-9]+"))version=line.substring(8);
                if(line.matches("buildId=[0-9a-f]{32}"))id=line.substring(8);
            }
        }catch(Exception ignored){ /* An unconfirmed build never passes update readiness. */ }
        return new ModuleBuild(version,id);
    }
}

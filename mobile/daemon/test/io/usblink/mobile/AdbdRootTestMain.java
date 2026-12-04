package io.usblink.mobile;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Map;

public final class AdbdRootTestMain {
    static int checks;
    static void check(boolean value,String reason){checks++;if(!value)throw new AssertionError(reason);}
    interface Action {void run()throws Exception;}
    static void failure(Action action,String reason)throws Exception {
        try{action.run();throw new AssertionError(reason);}catch(IOException expected){checks++;}
    }
    static final class Fake implements AdbdRoot.Access {
        String boot="boot-one",provider="ksu",token="";long now;int generation=1,enable,disable,restart,cleanup,observe;
        boolean enabled,unsupported,enableFailure,preflightFailure,disableFailure,cleanupFailure,noRoot,disappear,externalAfterRestart;
        AdbdRoot.Observation current=new AdbdRoot.Observation("1:100",2000,"u:r:adbd:s0","");
        public AdbdRoot.Observation observe(){observe++;return current;}
        public String provider(AdbdRoot.Observation before)throws IOException {if(unsupported)throw new IOException("unsupported");return provider;}
        public String bootId(){return boot;}
        public void enable(String provider,String token,AdbdRoot.Observation before)throws IOException {
            if(preflightFailure)throw new AdbdRoot.NoChangeException("external setting changed",null);
            enable++;enabled=true;this.token=token;if(enableFailure)throw new IOException("enable failure");
        }
        public void disable(String provider,String token)throws IOException {
            disable++;if(disableFailure)throw new IOException("disable failure");enabled=false;
        }
        public void restart(){
            restart++;generation++;
            if(disappear){current=null;return;}
            int uid=enabled&&!noRoot?0:2000;
            current=new AdbdRoot.Observation(generation+":100",uid,uid==0?"u:r:ksu:s0":"u:r:adbd:s0",
                    externalAfterRestart?"external":uid==0?(provider.equals("ksu")?"ksu":"portable:"+token):"");
        }
        public void cleanup(String provider,String token)throws IOException {cleanup++;if(cleanupFailure)throw new IOException("cleanup failure");}
        public boolean owns(String provider,String token,AdbdRoot.Observation observation){return observation!=null && observation.injection.equals(provider.equals("ksu")?"ksu":"portable:"+token);}
        public long elapsed(){return now;}
        public void pause(){now+=1000;}
        int mutations(){return enable+disable+restart+cleanup;}
        void root(String injection){generation++;current=new AdbdRoot.Observation(generation+":100",0,"u:r:ksu:s0",injection);}
    }
    public static void main(String[] args)throws Exception {
        readonly();lifecycle();external();failureRecovery();identity();bootAndJournal();sharingRestart();
        System.out.println("PASS: "+checks+" adbd Root ownership and lifecycle checks");
    }
    static Path directory()throws IOException{return Files.createTempDirectory("usblink-adbd-root-");}
    static Path journal(Path dir){return dir.resolve("runtime/adbd-root-owner-v3.json");}
    static void readonly()throws Exception {
        Path dir=directory();Fake f=new Fake();AdbdRoot root=new AdbdRoot(dir,f);
        check(root.status().get("state").equals("off"),"fresh default off");
        for(int i=0;i<3;i++)root.status();int reads=f.observe;
        root.cached();root.cached();check(f.observe==reads,"cached status does not observe");
        check(f.mutations()==0 && !Files.exists(journal(dir)),"status never mutates phone or journal");
        f.unsupported=true;check(root.status().get("state").equals("unsupported"),"unsupported provider explicit");
        failure(()->root.set(true),"unsupported rejected");check(f.mutations()==0,"no mutation on unsupported");
        f.current=null;check(root.status().get("active")==null,"missing daemon not root or shell");
        failure(()->root.set(true),"unknown cannot enable");
    }
    static void lifecycle()throws Exception {
        Path dir=directory();Fake f=new Fake();AdbdRoot root=new AdbdRoot(dir,f);
        Map<String,Object> on=root.set(true);check(on.get("state").equals("on") && Boolean.TRUE.equals(on.get("owned")),"enable verified actual root");
        check(f.enable==1 && f.restart==1,"enable mutation and restart exactly once");
        root.set(true);check(f.enable==1 && f.restart==1,"already enabled not replayed");
        int mutations=f.mutations();root.status();check(f.mutations()==mutations,"enabled observation readonly");
        root=new AdbdRoot(dir,f);check(root.status().get("state").equals("on"),"same boot daemon replacement restores ownership journal");
        check(root.set(false).get("state").equals("off"),"disable confirmed ordinary daemon");
        check(f.disable==1 && f.restart==2 && f.cleanup==1,"disable once and restart once");
        check(!Files.exists(journal(dir)),"only successful restoration removes journal");
        root.restoreOwned();check(f.restart==2,"stop with absent journal readonly");
    }
    static void external()throws Exception {
        Fake f=new Fake();f.root("ksu");AdbdRoot root=new AdbdRoot(directory(),f);
        check(root.status().get("state").equals("external"),"live external root recognized without reading KSU config");
        failure(()->root.set(true),"external root cannot adopt");failure(()->root.set(false),"external root cannot disable");
        root.restoreOwned();check(f.mutations()==0,"external root untouched by set and stop");
    }
    static void failureRecovery()throws Exception {
        Path dir=directory();Fake f=new Fake();f.enableFailure=true;AdbdRoot root=new AdbdRoot(dir,f);
        AdbdRoot prepare=root;failure(()->prepare.set(true),"failed enable exposed");
        check(f.enable==1 && f.disable==1 && f.restart==0 && f.cleanup==1,"failed preparation rolls back without restarting unchanged shell");
        check(!f.enabled && !Files.exists(journal(dir)),"failed enable reverted intent");
        Path rejectedDir=directory();Fake rejected=new Fake();rejected.preflightFailure=true;
        AdbdRoot preflight=new AdbdRoot(rejectedDir,rejected);failure(()->preflight.set(true),"preflight failure exposed");
        check(rejected.mutations()==0 && !Files.exists(journal(rejectedDir)),"preflight refusal cannot undo external provider changes");
        f=new Fake();f.noRoot=true;Fake timeout=f;AdbdRoot timed=new AdbdRoot(directory(),f);
        failure(()->timed.set(true),"unconfirmed root not success");
        check(timeout.enable==1 && timeout.restart==1 && timeout.disable==1,"timeout not repeated enable or attach");
        f=new Fake();f.disappear=true;Fake absent=f;AdbdRoot missing=new AdbdRoot(directory(),f);
        failure(()->missing.set(true),"absent after restart not success");
        check(absent.enable==1 && absent.disable==1 && absent.restart==2,"one original restart plus one rollback restoration");
        dir=directory();f=new Fake();root=new AdbdRoot(dir,f);root.set(true);f.disableFailure=true;
        AdbdRoot off=root;failure(()->off.set(false),"failed disable exposed");
        check(Files.exists(journal(dir)) && f.restart==1,"failed disable retains proof and does not restart");
        f.disableFailure=false;root=new AdbdRoot(dir,f);root.set(false);
        check(!Files.exists(journal(dir)) && f.restart==2,"explicit recovery after daemon restart succeeds");
        dir=directory();f=new Fake();root=new AdbdRoot(dir,f);root.set(true);f.cleanupFailure=true;
        AdbdRoot cleanup=root;failure(()->cleanup.set(false),"cleanup failure retained");
        check(f.current.uid==2000 && Files.exists(journal(dir)),"root removed despite cleanup failure");
        f.cleanupFailure=false;root.set(false);check(f.restart==2 && !Files.exists(journal(dir)),"cleanup retry does not restart ordinary adbd");
    }
    static void identity()throws Exception {
        Path dir=directory();Fake f=new Fake();AdbdRoot root=new AdbdRoot(dir,f);root.set(true);
        f.root("ksu");int mutations=f.mutations();
        check(root.status().get("state").equals("external"),"KSU new PID alone cannot inherit ownership");
        AdbdRoot replaced=root;failure(()->replaced.set(false),"unknown KSU replacement protected");check(f.mutations()==mutations,"replacement not stopped");
        f=new Fake();f.provider="portable";root=new AdbdRoot(directory(),f);root.set(true);f.root("portable:"+f.token);
        check(Boolean.TRUE.equals(root.status().get("owned")),"unique portable loaded token survives PID restart");
        root.set(false);check(f.current.uid==2000,"token-proven replacement can be removed");
        f=new Fake();f.externalAfterRestart=true;Fake external=f;AdbdRoot changed=new AdbdRoot(directory(),f);
        failure(()->changed.set(true),"unowned root after restart rejected");
        check(external.disable==0 && external.restart==1,"failure rollback does not disable unrelated root provider");
    }
    static void bootAndJournal()throws Exception {
        Path dir=directory();Fake f=new Fake();AdbdRoot root=new AdbdRoot(dir,f);root.set(true);f.boot="boot-two";
        int mutations=f.mutations();root=new AdbdRoot(dir,f);
        check(root.status().get("state").equals("external"),"old boot ownership cannot claim new root");
        root.restoreOwned();check(f.mutations()==mutations && Files.exists(journal(dir)),"old boot journal ignored without cleanup during observation");
        dir=directory();Files.createDirectories(dir.resolve("runtime"));Files.write(journal(dir),"{bad".getBytes(StandardCharsets.UTF_8));
        f=new Fake();root=new AdbdRoot(dir,f);check(root.status().get("state").equals("unknown"),"malformed ownership visible");
        AdbdRoot broken=root;failure(()->broken.set(true),"malformed journal blocks unsafe overwrite");check(f.mutations()==0,"corrupt journal doesn't grant root");
    }
    static void sharingRestart()throws Exception {
        Path dir=directory();Fake f=new Fake();AdbdRoot root=new AdbdRoot(dir,f);
        root.beforeSystemRestart();root.afterSystemRestart();root.beforeSystemStop();root.afterSystemStop();
        check(f.mutations()==0 && f.observe==0,"no journal sharing hooks are no-op");
        root.set(true);root.beforeSystemRestart();f.restart();
        check(root.status().get("state").equals("external"),"readonly status cannot claim planned replacement");
        root.afterSystemRestart();check(root.status().get("state").equals("on"),"planned replacement proof updated after restart");
        root.set(false);check(f.current.uid==2000,"sharing restart did not strand root ownership");
        root.set(true);root.beforeSystemStop();f.current=null;root.afterSystemStop();
        check(Boolean.TRUE.equals(root.status().get("owned")),"stopped daemon provider remains removable");
        int restarts=f.restart;root.set(false);check(f.current==null && f.restart==restarts,"disable stopped daemon does not start it");
        f.current=new AdbdRoot.Observation("9:100",2000,"u:r:adbd:s0","");root.set(true);
        root.beforeSystemStop();f.current=null;root.afterSystemStop();root.beforeSystemRestart();f.restart();root.afterSystemRestart();
        check(root.status().get("state").equals("on"),"module planned start can retain root provider ownership");
        root.beforeSystemRestart();f.now+=9000;f.restart();AdbdRoot stale=root;
        failure(stale::afterSystemRestart,"expired restart plan cannot claim arbitrary later root");
        check(root.status().get("state").equals("external"),"late observation remains unowned");
    }
}

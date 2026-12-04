// SPDX-License-Identifier: GPL-3.0-or-later
// USBLink reversible implementation of the Sui wrapper/preload design.
// This helper never restarts adbd, changes a system property, or disables SELinux.
#include "config.hpp"
#include "bind_flags.hpp"
#include <cerrno>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <filesystem>
#include <fcntl.h>
#include <unistd.h>
#include <sched.h>
#include <sys/file.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <elf.h>
#include <sys/system_properties.h>
namespace fs = std::filesystem;
using namespace usblink;
static std::string read(const fs::path& path, size_t limit=8192) {
    std::ifstream in(path); require(in.good(),"READ_FAILED");
    std::string data; char buf[4096];
    while(in.read(buf,sizeof(buf)) || in.gcount()) { data.append(buf,in.gcount()); require(data.size()<=limit,"RECORD_TOO_LARGE"); }
    return data;
}
static std::string trim(std::string s) { while(!s.empty() && (s.back()=='\n' || s.back()=='\r' || s.back()=='\0'))s.pop_back(); return s; }
static std::string property(const char* key) { char value[PROP_VALUE_MAX]{}; __system_property_get(key,value); return value; }
static void write(const fs::path& path,const std::string& text,const std::string& context="") {
    auto temp=path.string()+".new";
    int fd=open(temp.c_str(),O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC|O_NOFOLLOW,0600);
    require(fd>=0,"WRITE_FAILED");
    bool ok=(context.empty() || fsetxattr(fd,"security.selinux",context.c_str(),context.size()+1,0)==0) && ::write(fd,text.data(),text.size())==static_cast<ssize_t>(text.size()) && fsync(fd)==0;
    close(fd); require(ok && rename(temp.c_str(),path.c_str())==0,"WRITE_FAILED");
    int dir=open(path.parent_path().c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC); if(dir>=0){fsync(dir);close(dir);}
}
static std::string label(const fs::path& path) { char context[256]{}; auto n=getxattr(path.c_str(),"security.selinux",context,sizeof(context)); require(n>0 && n<256,"LABEL_UNAVAILABLE"); return trim(std::string(context,n)); }
static void setlabel(const fs::path& path,const std::string& context) { require(setxattr(path.c_str(),"security.selinux",context.c_str(),context.size()+1,0)==0,"LABEL_FAILED"); }
static bool same(const fs::path& a,const fs::path& b) { struct stat x{},y{}; return stat(a.c_str(),&x)==0 && stat(b.c_str(),&y)==0 && x.st_dev==y.st_dev && x.st_ino==y.st_ino; }
static void trusted_directory(const fs::path& path) { struct stat st{}; require(lstat(path.c_str(),&st)==0 && S_ISDIR(st.st_mode) && st.st_uid==0 && !(st.st_mode&077),"UNTRUSTED_RUNTIME"); }
static void attributes(const fs::path& from,const fs::path& to) { struct stat st{}; require(stat(from.c_str(),&st)==0 && chown(to.c_str(),st.st_uid,st.st_gid)==0 && chmod(to.c_str(),st.st_mode&0777)==0,"COPY_FAILED"); setlabel(to,label(from)); }
static size_t copied;
static void copy_checked(const fs::path& from,const fs::path& to) {
    struct stat st{}; require(lstat(from.c_str(),&st)==0 && S_ISREG(st.st_mode),"UNSUPPORTED_APEX_LAYOUT");
    copied+=st.st_size; require(copied<=96*1024*1024,"APEX_TOO_LARGE"); fs::copy_file(from,to); attributes(from,to);
}
static std::string mount_id(const std::string& path) {
    std::istringstream all(read("/proc/self/mountinfo",2*1024*1024)); std::string line,result;
    while(std::getline(all,line)) { std::istringstream row(line); std::string id,parent,dev,root,point; if(row>>id>>parent>>dev>>root>>point && point==path)result=id; }
    return result;
}
struct Process { std::string identity,context; int uid=-1; bool injected=false,privateExe=false; };
static Process process(const fs::path& base,const fs::path& dir={}) {
    std::string stat=read(base/"stat"),status=read(base/"status"),context=trim(read(base/"attr/current"));
    auto end=stat.rfind(") "); require(end!=std::string::npos,"PROCESS_UNKNOWN");
    std::istringstream fields(stat.substr(end+2)); std::string value,state; fields>>state;
    for(int i=1;i<20;++i)fields>>value;
    require(bool(fields) && state!="Z","PROCESS_UNKNOWN");
    std::istringstream rows(status); std::string row; int uid=-1; bool init=false;
    while(std::getline(rows,row)) {
        if(row.rfind("Uid:",0)==0) {std::istringstream ids(row.substr(4));int r,e,s,f;if(ids>>r>>e>>s>>f && r==e && e==s && s==f && (r==0 || r==2000))uid=r;}
        if(row.rfind("PPid:",0)==0){std::istringstream ids(row.substr(5));int p;init=bool(ids>>p)&&p==1;}
    }
    require(init && uid>=0,"PROCESS_UNKNOWN");
    bool privateExe=!dir.empty() && same(base/"exe",dir/"bin/usblink_adbd_real");
    bool priorExe=false;
    if(!dir.empty() && fs::exists(dir/"before.identity") && trim(read(dir/"before.identity"))==base.filename().string()+":"+value) {
        struct stat original{};
        priorExe=::stat((base/"exe").c_str(),&original)==0 && trim(read(dir/"before.inode"))==std::to_string(original.st_dev)+":"+std::to_string(original.st_ino);
    }
    require(privateExe || priorExe || same(base/"exe",base/"root/apex/com.android.adbd/bin/adbd"),"PROCESS_UNKNOWN");
    Process result{base.filename().string()+":"+value,context,uid,false,privateExe};
    if(!dir.empty())result.injected=read(base/"maps",2*1024*1024).find("libusblink_adbd_"+dir.filename().string()+".so")!=std::string::npos;
    return result;
}
static fs::path expected(const std::string& identity,bool ordinary) {
    auto colon=identity.find(':'); require(colon!=std::string::npos,"INVALID_IDENTITY");
    auto pid=identity.substr(0,colon),ticks=identity.substr(colon+1);
    require(!pid.empty()&&!ticks.empty()&&pid.find_first_not_of("0123456789")==std::string::npos&&ticks.find_first_not_of("0123456789")==std::string::npos,"INVALID_IDENTITY");
    fs::path base=fs::path("/proc")/pid;
    Process p=process(base);
    require(p.identity==identity,"PROCESS_CHANGED");
    if(ordinary)require(p.uid==2000 && p.context=="u:r:adbd:s0","EXTERNAL_ROOT");
    require(same(base/"ns/mnt","/proc/1/ns/mnt") && same(base/"root/apex/com.android.adbd/bin/adbd",fs::path(apex)/"bin/adbd"),"NAMESPACE_UNSUPPORTED");
    return base;
}
static void dynamic_elf(const fs::path& path) {
    std::ifstream in(path,std::ios::binary); Elf64_Ehdr eh{}; in.read(reinterpret_cast<char*>(&eh),sizeof(eh));
    require(in.good()&&!memcmp(eh.e_ident,ELFMAG,SELFMAG)&&eh.e_ident[EI_CLASS]==ELFCLASS64&&eh.e_machine==EM_AARCH64&&eh.e_phnum<256&&eh.e_phentsize==sizeof(Elf64_Phdr),"UNSUPPORTED_ELF");
    in.seekg(eh.e_phoff); bool dynamic=false;
    for(int i=0;i<eh.e_phnum;++i){Elf64_Phdr ph{};in.read(reinterpret_cast<char*>(&ph),sizeof(ph));require(in.good(),"UNSUPPORTED_ELF");dynamic|=ph.p_type==PT_DYNAMIC;}
    require(dynamic,"UNSUPPORTED_ELF");
}
static std::string domain(const std::string& manager) {
    require(manager_ok(manager),"INVALID_MANAGER");
    auto context=trim(read("/proc/self/attr/current"));
    require(context.rfind("u:r:",0)==0&&context.size()>7&&context.substr(context.size()-3)==":s0","ROOT_DOMAIN_UNSUPPORTED");
    auto value=context.substr(4,context.size()-7);
    require(domain_ok(value) && (manager=="ksu"?value=="ksu":value=="magisk"||value=="su"),"ROOT_DOMAIN_UNSUPPORTED");
    return value;
}
static std::vector<std::string> policy_command(const std::string& manager) {
    std::vector<std::string> args;
    if(manager=="magisk")args={"/data/adb/magisk/magiskpolicy","--live"};
    else if(manager=="apatch")args={"/data/adb/ap/bin/magiskpolicy","--live"};
    else args={access("/data/adb/ksud",X_OK)==0?"/data/adb/ksud":"/data/adb/ksu/bin/ksud","sepolicy","patch"};
    require(access(args[0].c_str(),X_OK)==0,"POLICY_TOOL_UNAVAILABLE"); return args;
}
static void run(const std::vector<std::string>& args) {
    pid_t child=fork();require(child>=0,"POLICY_FAILED");
    if(!child) {
        int out=open("/dev/null",O_WRONLY);if(out>=0){dup2(out,STDOUT_FILENO);dup2(out,STDERR_FILENO);close(out);}
        std::vector<char*> argv;for(const auto& arg:args)argv.push_back(const_cast<char*>(arg.c_str()));argv.push_back(nullptr);execv(argv[0],argv.data());_exit(127);
    }
    int status;while(waitpid(child,&status,0)<0)require(errno==EINTR,"POLICY_FAILED");
    require(WIFEXITED(status)&&WEXITSTATUS(status)==0,"POLICY_FAILED");
}
static void policy(const std::string& manager,const std::string& target) {
    auto args=policy_command(manager);auto context=label(fs::path(apex)/"bin/adbd");
    require(context.rfind("u:object_r:",0)==0&&context.size()>14,"LABEL_UNAVAILABLE");auto type=context.substr(11,context.size()-14);
    require(!type.empty()&&type.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")==std::string::npos,"LABEL_UNAVAILABLE");
    for(const auto& rule:std::vector<std::string>{"allow adbd adbd process setcurrent","allow adbd "+target+" process dyntransition","allow system_server "+target+" unix_stream_socket { getopt getattr read write }","allow adbd "+type+" file { read open execute execute_no_trans getattr map }"}) {auto call=args;call.push_back(rule);run(call);}
}
static Config probe(const std::string& identity,const std::string& manager) {
    auto target=domain(manager);policy_command(manager);expected(identity,true);
    auto bin=fs::path(apex)/"bin",lib=fs::path(apex)/"lib64";
    require(fs::is_directory(bin)&&fs::is_directory(lib),"UNSUPPORTED_APEX_LAYOUT");
    require_executable_mount(bin.string());require_executable_mount(lib.string());
    require(!fs::exists(bin/"usblink-adbd.conf")&&!fs::exists(bin/"adbd_real"),"FOREIGN_WRAPPER");
    dynamic_elf(bin/"adbd");require(property("ro.adb.secure")=="1","AUTH_REQUIRED");
    for(const std::string leaf:{"bin","lib64"})for(const auto& item:fs::directory_iterator(fs::path(apex)/leaf))require(fs::is_regular_file(item.symlink_status()),"UNSUPPORTED_APEX_LAYOUT");
    return {target,"",manager,false};
}
static fs::path stage(const std::string& token) { require(token_ok(token),"INVALID_TOKEN");return fs::path(runtime)/token; }
static void record(const fs::path& dir) { trusted_directory(runtime);trusted_directory(dir);require(trim(read(dir/"boot"))==trim(read("/proc/sys/kernel/random/boot_id")),"OLD_BOOT"); }
static void recovery_record(const fs::path& dir) {
    trusted_directory(runtime);trusted_directory(dir);
    if(fs::exists(dir/"boot")) {record(dir);return;}
    // A crash between mkdir and the first atomic boot record cannot have mounted
    // anything: reject all later preparation files, only allow the torn first write.
    for(const auto& entry:fs::directory_iterator(dir))require(entry.path().filename()=="boot.new","INVALID_OWNER_RECORD");
}
static Config active(const std::string& token) {auto dir=stage(token);record(dir);auto c=Config::parse(read(dir/"bin/usblink-adbd.conf",256));require(c.token==token,"INVALID_OWNER_RECORD");return c;}
static bool mounted(const fs::path& dir,const std::string& leaf) {
    auto target=std::string(apex)+"/"+leaf;
    if(same(dir/leaf,target)) {
        if(fs::exists(dir/(leaf+".mount")))require(trim(read(dir/(leaf+".mount")))==mount_id(target),"FOREIGN_MOUNT");return true;
    }
    if(fs::exists(dir/(leaf+".before")))require(trim(read(dir/(leaf+".before")))==mount_id(target),"FOREIGN_MOUNT");
    return false;
}
static void detach(const fs::path& dir) {
    recovery_record(dir);
    if(fs::exists(dir/"bin/usblink-adbd.conf"))require(!Config::parse(read(dir/"bin/usblink-adbd.conf",256)).enabled,"DISABLE_REQUIRED");
    for(const std::string leaf:{"bin","lib64"})if(mounted(dir,leaf)) {
        auto path=std::string(apex)+"/"+leaf;
        require(umount2(path.c_str(),MNT_DETACH)==0,"UNMOUNT_FAILED");
        require(mount_id(path)==trim(read(dir/(leaf+".before"))),"FOREIGN_MOUNT");
    }
}
static std::vector<Process> processes(const fs::path& dir) {
    std::vector<Process> result;
    for(const auto& item:fs::directory_iterator("/proc")) {
        auto name=item.path().filename().string();if(name.empty()||name.find_first_not_of("0123456789")!=std::string::npos)continue;
        std::string comm;
        try {comm=trim(read(item.path()/"comm"));}catch(const std::exception&){if(fs::exists(item.path()/"comm"))throw;else continue;}
        if(comm=="adbd"||comm=="adbd_real"||comm=="usblink_adbd_re"||same(item.path()/"exe",dir/"bin/usblink_adbd_real")) {
            try {result.push_back(process(item.path(),dir));}
            catch(const std::exception&){if(fs::exists(item.path()/"stat"))throw;}
        }
    }
    return result;
}
static void prepare(const std::string& token,const std::string& identity,const std::string& manager) {
    Config c=probe(identity,manager);c.token=token;auto dir=stage(token);require(!fs::exists(dir),"OWNER_EXISTS");
    fs::create_directory(dir);chmod(dir.c_str(),0700);write(dir/"boot",trim(read("/proc/sys/kernel/random/boot_id"))+"\n");
    write(dir/"before.identity",identity+"\n");
    struct stat original{};require(stat((fs::path(apex)/"bin/adbd").c_str(),&original)==0,"PROCESS_UNKNOWN");
    write(dir/"before.inode",std::to_string(original.st_dev)+":"+std::to_string(original.st_ino)+"\n");
    for(const std::string leaf:{"bin","lib64"}) {
        fs::create_directory(dir/leaf);for(const auto& item:fs::directory_iterator(fs::path(apex)/leaf))copy_checked(item.path(),dir/leaf/item.path().filename());
        attributes(fs::path(apex)/leaf,dir/leaf);write(dir/(leaf+".before"),mount_id(std::string(apex)+"/"+leaf)+"\n");
    }
    fs::rename(dir/"bin/adbd",dir/"bin/usblink_adbd_real");
    copy_checked(fs::path(module)/"bin/adbd-wrapper",dir/"bin/adbd");attributes(fs::path(apex)/"bin/adbd",dir/"bin/adbd");
    auto library=dir/("lib64/libusblink_adbd_"+token+".so");copy_checked(fs::path(module)/"lib/libusblink-adbd.so",library);
    std::string library_label;for(const auto& item:fs::directory_iterator(fs::path(apex)/"lib64"))if(fs::is_regular_file(item)){library_label=label(item.path());break;}
    require(!library_label.empty(),"LABEL_UNAVAILABLE");setlabel(library,library_label);chmod(library.c_str(),0644);
    write(dir/"bin/usblink-adbd.conf",c.text(),label(fs::path(apex)/"bin/adbd"));
    policy(manager,c.domain);expected(identity,true);require(property("ro.adb.secure")=="1","AUTH_REQUIRED");
    try {
        for(const std::string leaf:{"lib64","bin"}) {
            auto target=std::string(apex)+"/"+leaf;require(mount_id(target)==trim(read(dir/(leaf+".before"))),"FOREIGN_MOUNT");
            require(mount((dir/leaf).c_str(),target.c_str(),nullptr,MS_BIND,nullptr)==0,"MOUNT_FAILED");write(dir/(leaf+".mount"),mount_id(target)+"\n");
            require(mounted(dir,leaf),"FOREIGN_MOUNT");
            configure_owned_bind(target);
            require(mounted(dir,leaf),"FOREIGN_MOUNT");
        }
    }catch(...){detach(dir);throw;}
}
int main(int argc,char** argv) {
    try {
        require(getuid()==0&&argc>=3,"INVALID_ARGUMENTS");std::string action=argv[1],token=argv[2];
        int ns=open("/proc/1/ns/mnt",O_RDONLY|O_CLOEXEC);require(ns>=0,"NAMESPACE_UNSUPPORTED");require(setns(ns,CLONE_NEWNS)==0,"NAMESPACE_UNSUPPORTED");close(ns);
        if(action=="probe") {
            require(argc==4,"INVALID_ARGUMENTS");auto c=probe(token,argv[3]);printf("{\"ok\":true,\"supported\":true,\"manager\":\"%s\",\"domain\":\"%s\",\"identity\":\"%s\"}\n",c.manager.c_str(),c.domain.c_str(),token.c_str());return 0;
        }
        stage(token);
        if((action=="disable"||action=="detach"||action=="remove")&&!fs::exists(stage(token))) {require(argc==3,"INVALID_ARGUMENTS");puts("{\"ok\":true}");return 0;}
        if(action=="status") {
            require(argc==3,"INVALID_ARGUMENTS");auto c=active(token);auto dir=stage(token);bool bin=mounted(dir,"bin"),lib=mounted(dir,"lib64");auto all=processes(dir);Process p;
            if(all.size()==1)p=all[0];
            printf("{\"ok\":true,\"owned\":true,\"mounted\":%s,\"mountComplete\":%s,\"enabled\":%s,\"uid\":%d,\"identity\":\"%s\",\"injected\":%s,\"privateExe\":%s,\"domain\":\"%s\",\"manager\":\"%s\",\"token\":\"%s\"}\n",(bin||lib)?"true":"false",(bin&&lib)?"true":"false",c.enabled?"true":"false",p.uid,p.identity.c_str(),p.injected?"true":"false",p.privateExe?"true":"false",c.domain.c_str(),c.manager.c_str(),token.c_str());return 0;
        }
        umask(077);fs::create_directories(runtime);trusted_directory(runtime);
        int lock=open((std::string(runtime)+"/lock").c_str(),O_CREAT|O_RDWR|O_NOFOLLOW|O_CLOEXEC,0600);require(lock>=0&&flock(lock,LOCK_EX|LOCK_NB)==0,"BUSY");
        if(action=="prepare") {require(argc==5,"INVALID_ARGUMENTS");prepare(token,argv[3],argv[4]);}
        else if(action=="enable"||action=="disable") {
            require(argc==(action=="enable"?4:3),"INVALID_ARGUMENTS");auto dir=stage(token);
            if(action=="disable"&&!fs::exists(dir/"bin/usblink-adbd.conf")) {
                recovery_record(dir);require(!mounted(dir,"bin")&&!mounted(dir,"lib64"),"INVALID_OWNER_RECORD");
                puts("{\"ok\":true}");return 0;
            }
            auto c=active(token);
            if(action=="enable") {
                require(mounted(dir,"bin")&&mounted(dir,"lib64"),"MOUNT_INCOMPLETE");
                require_executable_mount(std::string(apex)+"/bin");require_executable_mount(std::string(apex)+"/lib64");
                // The pre-prepare process still executes the original system inode.
                std::string id=argv[3];require(id==trim(read(dir/"before.identity")),"PROCESS_CHANGED");auto pos=id.find(':');require(pos!=std::string::npos,"INVALID_IDENTITY");auto base=fs::path("/proc")/id.substr(0,pos);
                auto stat=read(base/"stat");auto end=stat.rfind(") ");require(end!=std::string::npos,"PROCESS_UNKNOWN");std::istringstream fields(stat.substr(end+2));std::string ticks;for(int i=0;i<20;++i)fields>>ticks;
                require(base.filename().string()+":"+ticks==id,"PROCESS_CHANGED");
                auto status=read(base/"status");require(status.find("Uid:\t2000\t2000\t2000\t2000")!=std::string::npos,"EXTERNAL_ROOT");
                struct stat original{};require(::stat((base/"exe").c_str(),&original)==0&&std::to_string(original.st_dev)+":"+std::to_string(original.st_ino)==trim(read(dir/"before.inode")),"PROCESS_CHANGED");
                require(same(base/"ns/mnt","/proc/1/ns/mnt")&&trim(read(base/"attr/current"))=="u:r:adbd:s0","NAMESPACE_UNSUPPORTED");
                require(property("ro.adb.secure")=="1","AUTH_REQUIRED");
            }
            c.enabled=action=="enable";auto path=dir/"bin/usblink-adbd.conf";write(path,c.text(),label(path));
        } else if(action=="detach") {require(argc==3,"INVALID_ARGUMENTS");detach(stage(token));}
        else if(action=="remove") {
            require(argc==3,"INVALID_ARGUMENTS");auto dir=stage(token);detach(dir);
            for(const auto& p:processes(dir))require(!p.injected&&!p.privateExe,"PROCESS_STILL_OWNED");
            // The validated, root-owned, token-scoped runtime directory is the only deletion target.
            fs::remove_all(dir);
        }else require(false,"INVALID_ARGUMENTS");
        puts("{\"ok\":true}");return 0;
    }catch(const std::exception& e) {
        std::string code=e.what();if(code.empty()||code.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ_")!=std::string::npos)code="NATIVE_FAILED";
        printf("{\"ok\":false,\"error\":\"%s\"}\n",code.c_str());return 1;
    }
}

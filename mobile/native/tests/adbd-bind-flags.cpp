// SPDX-License-Identifier: GPL-3.0-or-later
// Run only with unshare --mount --propagation private, under a disposable directory.
#include "../adb-root/bind_flags.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <fcntl.h>
#include <unistd.h>
namespace fs = std::filesystem;
int main(int argc, char** argv) {
    using namespace usblink;
    try {
        require(argc == 2, "TEST_DIRECTORY_REQUIRED");
        fs::path base(argv[1]), source=base/"source", target=base/"target";
        fs::create_directory(source);fs::create_directory(target);
        require(mount("tmpfs",source.c_str(),"tmpfs",MS_NOSUID|MS_NODEV,"size=1m,mode=0700")==0,"TEST_TMPFS_FAILED");
        std::ofstream(source/"config") << "off";
        auto sourceFlags=filesystem_flags(source.string());
        require(mount(source.c_str(),target.c_str(),nullptr,MS_BIND,nullptr)==0,"TEST_BIND_FAILED");
        require(filesystem_flags(target.string())&ST_NOSUID,"TEST_DID_NOT_REPRODUCE");
        bool rejected=false;
        try{require_executable_mount(target.string());}catch(const std::exception&){rejected=true;}
        require(rejected,"TEST_UNSUPPORTED_NOT_REJECTED");
        configure_owned_bind(target.string());require_executable_mount(target.string());
        require(filesystem_flags(source.string())==sourceFlags,"TEST_SOURCE_FLAGS_CHANGED");
        // Runtime records are still updated through the protected writable source.
        std::ofstream(source/"config.new") << "on";fs::rename(source/"config.new",source/"config");
        std::string value;std::ifstream(target/"config") >> value;require(value=="on","TEST_CONFIG_UPDATE_FAILED");
        int fd=open((target/"must-not-write").c_str(),O_CREAT|O_WRONLY,0600);
        if(fd>=0)close(fd);
        require(fd<0 && errno==EROFS,"TEST_ALIAS_NOT_READONLY");
        require(umount2(target.c_str(),MNT_DETACH)==0,"TEST_DETACH_FAILED");
        require(umount2(source.c_str(),MNT_DETACH)==0,"TEST_SOURCE_UNMOUNT_FAILED");
        std::cout << "PASS: nosuid inheritance reproduced; owned bind repaired; source unchanged; alias readonly; config update and detach verified\n";
    }catch(const std::exception& error){std::cerr << error.what() << '\n';return 1;}
}

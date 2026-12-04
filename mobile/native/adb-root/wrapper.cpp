// SPDX-License-Identifier: GPL-3.0-or-later
// Derived from Sui adbd_wrapper_main.cpp (Copyright 2021 Sui Contributors).
// USBLink modifications: private launch record, per-operation library and off mode.
#include "config.hpp"
#include <fstream>
#include <cstdlib>
#include <unistd.h>
#include <sys/stat.h>
#include <cstdio>
int main(int argc, char** argv) {
    try {
        using namespace usblink;
        std::string bin = std::string(apex) + "/bin/";
        struct stat st{};
        require(getuid() == 0 && stat((bin + "usblink-adbd.conf").c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == 0 && !(st.st_mode & 022) && st.st_size <= 256, "INVALID_OWNER_RECORD");
        std::ifstream file(bin + "usblink-adbd.conf");
        Config config = Config::parse(std::string(std::istreambuf_iterator<char>(file), {}));
        std::vector<std::string> args{bin + "adbd"};
        bool label = false;
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            if (config.enabled && (arg == "--root_seclabel" || arg.rfind("--root_seclabel=", 0) == 0)) {
                if (arg == "--root_seclabel" && i + 1 < argc) ++i;
                args.emplace_back("--root_seclabel=u:r:" + config.domain + ":s0"); label = true;
            } else args.push_back(arg);
        }
        if (config.enabled) {
            if (!label) args.emplace_back("--root_seclabel=u:r:" + config.domain + ":s0");
            // Do not leak our shim into remote shell programs or APK installers.
            std::string preload = std::string(apex) + "/lib64/libusblink_adbd_" + config.token + ".so";
            if (auto previous = getenv("LD_PRELOAD")) {
                setenv("USBLINK_LD_PRELOAD_BACKUP", previous, 1); preload += ":" + std::string(previous);
            }
            setenv("LD_PRELOAD", preload.c_str(), 1);
        }
        std::vector<char*> pointers;
        for (auto& arg : args) pointers.push_back(arg.data());
        pointers.push_back(nullptr);
        execv((bin + "usblink_adbd_real").c_str(), pointers.data());
        perror("USBLink adbd exec");
    } catch (const std::exception& e) { fprintf(stderr, "USBLink adbd: %s\n", e.what()); }
    return 1;
}

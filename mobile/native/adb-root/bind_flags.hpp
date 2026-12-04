// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "config.hpp"
#include <sys/mount.h>
#include <sys/statvfs.h>
namespace usblink {
inline unsigned long filesystem_flags(const std::string& path) {
    struct statvfs state{};
    require(statvfs(path.c_str(), &state) == 0, "MOUNT_FLAGS_UNAVAILABLE");
    return state.f_flag;
}
inline void require_executable_mount(const std::string& path) {
    // An original nosuid/noexec APEX requires a different ROM-specific solution.
    require(!(filesystem_flags(path) & (ST_NOSUID | ST_NOEXEC)), "APEX_MOUNT_UNSUPPORTED");
}
inline void configure_owned_bind(const std::string& target) {
    // The caller MUST prove that target is its newly-created top-level bind.
    // Bind mounts inherit /dev's nosuid bit, blocking init -> adbd domain changes.
    // Remount this alias only; never remount /dev or relax nosuid_transition policy.
    require(mount(nullptr, target.c_str(), nullptr,
            MS_BIND | MS_REMOUNT | MS_RDONLY | MS_NODEV | MS_NOATIME, nullptr) == 0,
            "BIND_FLAGS_FAILED");
    unsigned long flags = filesystem_flags(target);
    require(!(flags & (ST_NOSUID | ST_NOEXEC)) &&
            (flags & (ST_RDONLY | ST_NODEV)) == (ST_RDONLY | ST_NODEV), "BIND_FLAGS_UNVERIFIED");
}
}

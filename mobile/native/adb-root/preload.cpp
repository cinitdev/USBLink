// SPDX-License-Identifier: GPL-3.0-or-later
// Sui wrapper/preload design (Copyright 2021 Sui Contributors).
// Property callback approach references KernelSU adbroot.cc; see NOTICE.md.
// All overrides are process-local. Authentication and global properties are untouched.
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <dlfcn.h>
#include <sys/system_properties.h>

namespace {
alignas(16) char root_marker[16], debug_marker[16];
const prop_info* marker(const char* name) {
    if (name && !strcmp(name,"service.adb.root")) return reinterpret_cast<prop_info*>(root_marker);
    if (name && !strcmp(name,"ro.debuggable")) return reinterpret_cast<prop_info*>(debug_marker);
    return nullptr;
}
const char* marker_name(const prop_info* info) {
    if (info == reinterpret_cast<prop_info*>(root_marker)) return "service.adb.root";
    if (info == reinterpret_cast<prop_info*>(debug_marker)) return "ro.debuggable";
    return nullptr;
}
}
#define EXPORTED extern "C" __attribute__((visibility("default")))
__attribute__((constructor)) static void restore_environment() {
    const char* previous = getenv("USBLINK_LD_PRELOAD_BACKUP");
    if (previous) setenv("LD_PRELOAD", previous, 1); else unsetenv("LD_PRELOAD");
    unsetenv("USBLINK_LD_PRELOAD_BACKUP");
}
EXPORTED int __android_log_is_debuggable() { return 1; }
EXPORTED const prop_info* __system_property_find(const char* name) {
    if (const prop_info* value = marker(name)) return value;
    auto original = reinterpret_cast<decltype(&__system_property_find)>(dlsym(RTLD_NEXT,"__system_property_find"));
    return original ? original(name) : nullptr;
}
EXPORTED void __system_property_read_callback(const prop_info* info, void (*callback)(void*,const char*,const char*,uint32_t), void* cookie) {
    if (const char* name = marker_name(info)) { if(callback)callback(cookie,name,"1",0); return; }
    auto original = reinterpret_cast<decltype(&__system_property_read_callback)>(dlsym(RTLD_NEXT,"__system_property_read_callback"));
    if(original)original(info,callback,cookie);
}
EXPORTED uint32_t __system_property_serial(const prop_info* info) {
    if(marker_name(info))return 0;
    auto original = reinterpret_cast<decltype(&__system_property_serial)>(dlsym(RTLD_NEXT,"__system_property_serial"));
    return original ? original(info) : 0;
}
EXPORTED int __system_property_get(const char* name, char* value) {
    if(marker(name)) { strcpy(value,"1"); return 1; }
    auto original = reinterpret_cast<decltype(&__system_property_get)>(dlsym(RTLD_NEXT,"__system_property_get"));
    return original ? original(name,value) : 0;
}
EXPORTED int __system_property_read(const prop_info* info, char* name, char* value) {
    if(const char* key = marker_name(info)) { if(name)strcpy(name,key); strcpy(value,"1"); return 1; }
    using Reader = int (*)(const prop_info*,char*,char*);
    auto original = reinterpret_cast<Reader>(dlsym(RTLD_NEXT,"__system_property_read"));
    return original ? original(info,name,value) : 0;
}
EXPORTED int property_get(const char* name,char* value,const char* fallback) {
    if(marker(name)) { strcpy(value,"1"); return 1; }
    using Getter = int (*)(const char*,char*,const char*);
    auto original = reinterpret_cast<Getter>(dlsym(RTLD_NEXT,"property_get"));
    return original ? original(name,value,fallback) : -1;
}

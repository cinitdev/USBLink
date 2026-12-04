// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <vector>
#include <sstream>
#include <stdexcept>
namespace usblink {
constexpr const char* apex = "/apex/com.android.adbd";
constexpr const char* runtime = "/dev/usblink-adbd-v3";
constexpr const char* module = "/data/adb/modules/usblink-mobile";
inline void require(bool ok, const char* error) { if (!ok) throw std::runtime_error(error); }
inline bool token_ok(const std::string& s) { return s.size() == 32 && s.find_first_not_of("0123456789abcdef") == std::string::npos; }
inline bool domain_ok(const std::string& s) { return s == "magisk" || s == "su" || s == "ksu"; }
inline bool manager_ok(const std::string& s) { return s == "magisk" || s == "apatch" || s == "ksu"; }
struct Config {
    std::string domain, token, manager; bool enabled;
    std::string text() const { return domain + "\n" + token + "\n" + manager + "\n" + (enabled ? "1\n" : "0\n"); }
    static Config parse(const std::string& s) {
        std::istringstream input(s); std::string domain, token, manager, mode, extra;
        require(bool(input >> domain >> token >> manager >> mode) && !(input >> extra) && domain_ok(domain) && token_ok(token) && manager_ok(manager) && (mode == "0" || mode == "1"), "INVALID_OWNER_RECORD");
        return {domain, token, manager, mode == "1"};
    }
};
}

#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <nlohmann/json.hpp>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ubl {
using Json = nlohmann::json;
using Path = std::filesystem::path;
using namespace std::chrono_literals;

// All inter-module strings and binary buffers are UTF-8 and raw bytes respectively.
std::wstring wide(std::string_view);
std::string utf8(std::wstring_view);
Path app_root();  // %LOCALAPPDATA%/USBLink
Path app_dir();   // directory of USBLink.exe
std::string read_file(const Path&);
void atomic_write(const Path&, std::string_view);
std::string protect(std::string_view);
std::string unprotect(std::string_view);
std::optional<Path> find_tool(std::string_view name);
struct Result {
    int code;
    std::string out, err;
    std::string text() const;
    std::string checked() const;
};
Result run(const Path&, const std::vector<std::string>&, std::chrono::milliseconds timeout = 30s);
void elevate(const Json& task);
std::mutex& operation_lock();
void ensure_lan_access();
void finish_deferred_cleanup();

// Contracts across the network, device and USB layers. Errors are UTF-8 exceptions.
Json local_devices();
Json network_command(const std::string&, const Json&);
std::string computer_identity();
void start_presence();
void stop_network();
std::string local_ip();
Json require_peer(const std::string& host, bool wait);
Json usb_export(const std::string& host);
void enrich_remote(const std::string& host, Json& devices);
Json usb_command(const std::string&, const Json&);
void usb_elevated(const Json&);
void prepare_session();
void close_session();
Json session_status();
bool usb_idle();
}

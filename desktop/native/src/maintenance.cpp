#include "system.hpp"
#include "legacy_stop.hpp"
#include "network.hpp"
#include <shellapi.h>
#include <shlobj.h>
#include <winsvc.h>
#include <algorithm>
#include <sstream>
#include <thread>
#include <memory>
#include <cwctype>

namespace ubl {
namespace {
using namespace win;
using Service = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>;
constexpr wchar_t pending_name[] = L"pending-legacy-service-removal";
Path tasks() { return app_root() / L"tasks"; }
Service legacy(DWORD access) {
    Service scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle);
    if (!scm) fail("无法查询系统服务");
    Service handle(OpenServiceW(scm.get(), L"USBLinkEasyTier", access), CloseServiceHandle);
    if (!handle) {
        auto status = GetLastError();
        if (status != ERROR_SERVICE_DOES_NOT_EXIST && status != ERROR_SERVICE_MARKED_FOR_DELETE)
            fail("无法检查 USBLink 旧服务", status);
    }
    return handle;
}
bool owned(SC_HANDLE service) {
    DWORD size = 0;
    QueryServiceConfigW(service, nullptr, 0, &size);
    if (!size) fail("无法获取旧服务配置");
    std::vector<BYTE> bytes(size);
    auto cfg = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(bytes.data());
    if (!QueryServiceConfigW(service, cfg, size, &size)) fail("无法核实旧服务归属");
    auto expected = app_root() / LR"(EasyTier\v2.6.4\easytier-core.exe)";
    return cfg->lpBinaryPathName && win::matches_legacy(cfg->lpBinaryPathName, expected.native());
}
void remove_legacy() {
    // Keep one SCM handle across the identity check, stop and deletion. Never
    // terminate an EasyTier process by filename or remove a third-party install.
    auto service = legacy(SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS | SERVICE_STOP | DELETE);
    if (!service) return;
    if (!owned(service.get())) throw std::runtime_error("旧服务归属发生变化，已保留该服务");
    SERVICE_STATUS status{};
    const auto deadline = std::chrono::steady_clock::now() + 15s;
    wait_legacy_stop([&] {
        if (!QueryServiceStatus(service.get(), &status)) fail("无法查询旧服务状态");
        return status.dwCurrentState;
    }, [&]() -> DWORD {
        if (ControlService(service.get(), SERVICE_CONTROL_STOP, &status)) return ERROR_SUCCESS;
        return GetLastError();
    }, [&] { return std::chrono::steady_clock::now() < deadline; },
       [] { std::this_thread::sleep_for(100ms); });
    if (!owned(service.get()) || !QueryServiceStatus(service.get(), &status) || status.dwCurrentState != SERVICE_STOPPED)
        throw std::runtime_error("旧服务状态发生变化，未删除");
    if (!DeleteService(service.get()) && GetLastError() != ERROR_SERVICE_MARKED_FOR_DELETE) fail("删除旧服务失败");
}

struct Rule { const char* name; const char* protocol; const char* port; };
constexpr Rule rules[] = {{"USBLink local discovery", "UDP", "43242"}, {"USBLink local TLS", "TCP", "43243"}};
Path bridge() { return app_root() / L"network" / L"usblink-net.exe"; }
void install_lan_rules() {
    if (!std::filesystem::is_regular_file(bridge())) throw std::runtime_error("内置网络组件缺失");
    for (auto r : rules) {
        auto name = std::string("name=") + r.name;
        auto program = "program=" + utf8(bridge().native());
        run(L"netsh.exe", {"advfirewall","firewall","delete","rule", name, program});
        run(L"netsh.exe", {"advfirewall","firewall","add","rule", name, "dir=in", "action=allow",
            std::string("protocol=") + r.protocol, std::string("localport=") + r.port,
            "remoteip=LocalSubnet", program, "profile=any", "enable=yes"}).checked();
    }
}
bool lan_ready() {
    auto result = run(L"reg.exe", {"query", R"(HKLM\SYSTEM\CurrentControlSet\Services\SharedAccess\Parameters\FirewallPolicy\FirewallRules)",
                                   "/s","/f","USBLink local","/d"});
    if (result.code) return false;
    for (auto rule : rules) {
        std::istringstream data(result.out);
        std::string line;
        bool matched = false;
        while (std::getline(data, line)) {
            auto field = [&](const std::string& value) { return line.find("|" + value + "|") != std::string::npos; };
            if (field(std::string("Name=") + rule.name) && field("Active=TRUE") && field("Dir=In") &&
                field("Action=Allow") && field(std::string("Protocol=") + (rule.protocol[0]=='U' ? "17":"6")) &&
                field(std::string("LPort=") + rule.port) && field("RA4=LocalSubnet") &&
                field("App=" + utf8(bridge().native()))) { matched = true; break; }
        }
        if (!matched) return false;
    }
    return true;
}
void task_dispatch(const Json& task) {
    auto kind = task.at("kind").get<std::string>();
    if (kind == "remove_legacy_service") remove_legacy();
    else if (kind == "lan_access") install_lan_rules();
    else if (kind.starts_with("usb_")) usb_elevated(task);
    else throw std::runtime_error("未知的管理员任务");
}
void notify_cleanup_error(const std::exception& e) {
    error(std::string("新版已安装，旧版网络服务清理未完成。\n") + e.what() +
          "\n可再次运行新版安装程序。配对信息会保留。");
}
}
void ensure_lan_access() {
    prepare_network_files();
    if (lan_ready()) return;
    elevate({{"kind", "lan_access"}});
    if (!lan_ready()) throw std::runtime_error("无法确认局域网发现防火墙规则生效");
}
void elevate(const Json& task) {
    if (IsUserAnAdmin()) { task_dispatch(task); return; }
    const auto taskPath = tasks() / (win::guid() + L".task");
    const auto nonce = utf8(win::guid());
    atomic_write(taskPath, protect(Json{{"request", task}, {"nonce", nonce}}.dump()));
    struct Cleanup { Path file; ~Cleanup() { DeleteFileW(file.c_str()); } } cleanup{taskPath};
    auto exe = win::program();
    std::wstring args = L"--usblink-elevated-task " + win::quote(taskPath.filename().native());
    SHELLEXECUTEINFOW info{sizeof(info)};
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.lpVerb = L"runas";
    info.lpFile = exe.c_str();
    info.lpParameters = args.c_str();
    info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&info)) {
        auto code = GetLastError();
        if (code == ERROR_CANCELLED) throw std::runtime_error("已取消管理员授权");
        win::fail("启动管理员辅助程序失败", code);
    }
    win::Handle process(info.hProcess);
    DWORD code = 1;
    if (!process || WaitForSingleObject(process.get(), INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(process.get(), &code)) win::fail("无法确认管理员操作结果");
    const auto response = Json::parse(unprotect(read_file(taskPath)));
    if (response.value("nonce","") != nonce || !response.value("completed",false))
        throw std::runtime_error("管理员操作未确认完成");
    if (code || response.contains("error"))
        throw std::runtime_error(response.value("error", "管理员操作失败"));
}
int win::elevated(const Path& name) {
    // Only consume a named, per-user DPAPI task. No executable or command line
    // is accepted from the WebView or from an arbitrary file on disk.
    const auto id = name.stem().wstring();
    GUID parsed{};
    if (!IsUserAnAdmin() || name != name.filename() || name.extension() != L".task" ||
        id.size() != 38 || FAILED(CLSIDFromString(id.c_str(), &parsed))) return 1;
    auto path = tasks() / name;
    if (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) return 1;
    auto data = Json::parse(unprotect(read_file(path)));
    Json reply{{"nonce",data.at("nonce")},{"completed",true}};
    try { task_dispatch(data.at("request")); }
    catch (const std::exception& e) { reply["error"] = e.what(); }
    atomic_write(path, protect(reply.dump(-1,' ',false,Json::error_handler_t::replace)));
    return reply.contains("error") ? 1 : 0;
}
bool win::matches_legacy(std::wstring command, std::wstring expected) {
    auto lower = [](std::wstring& value) {
        std::transform(value.begin(),value.end(),value.begin(),[](wchar_t c){ return wchar_t(std::towlower(c)); });
    };
    lower(command);
    lower(expected);
    std::wstring_view line(command);
    while (!line.empty() && iswspace(line.front())) line.remove_prefix(1);
    const bool quoted = line.starts_with(L'"');
    if (quoted) line.remove_prefix(1);
    if (line.starts_with(L"\\\\?\\")) line.remove_prefix(4);
    if (!line.starts_with(expected)) return false;
    line.remove_prefix(expected.size());
    if (quoted) {
        if (!line.starts_with(L'"')) return false;
        line.remove_prefix(1);
    }
    if (line.empty() || !iswspace(line.front())) return false;
    auto args = L"usb" + std::wstring(line);
    int count = 0;
    std::unique_ptr<LPWSTR, decltype(&LocalFree)> words(CommandLineToArgvW(args.c_str(), &count), LocalFree);
    if (!words) return false;
    auto value = [&](std::wstring_view flag) {
        std::wstring_view found;
        for (int i=1; i<count; ++i) {
            if (flag != words.get()[i]) continue;
            if (!found.empty() || i+1 >= count) return std::wstring_view{};
            found = words.get()[i+1];
            if (found.empty() || found.starts_with(L"--")) return std::wstring_view{};
        }
        return found;
    };
    return value(L"--instance-name") == L"usblink" && value(L"--network-name").starts_with(L"usblink-")
        && !value(L"--network-secret").empty();
}
int win::install_cleanup(bool silent) {
    try {
        auto service = legacy(SERVICE_QUERY_CONFIG);
        if (!service || !owned(service.get())) return 0;
        service.reset();
        auto lock = instance();
        bool idle = false;
        if (!silent || IsUserAnAdmin()) {
            try { idle = usb_idle(); }
            catch (const std::exception&) { /* Unconfirmed use is deferred. */ }
        }
        auto pending = app_root()/pending_name;
        if (!idle) {
            atomic_write(pending, "1");
            return 10;
        }
        if (std::filesystem::is_regular_file(pending)) std::filesystem::remove(pending);
        elevate({{"kind", "remove_legacy_service"}});
        return 0;
    } catch (const std::exception& e) {
        if (!silent) notify_cleanup_error(e);
        return 1;
    }
}
void finish_deferred_cleanup() {
    try {
        auto pending = app_root()/pending_name;
        if (!std::filesystem::is_regular_file(pending) || !std::filesystem::remove(pending)) return;
        auto service = legacy(SERVICE_QUERY_CONFIG);
        if (!service || !owned(service.get())) return;
        service.reset();
        elevate({{"kind", "remove_legacy_service"}});
    } catch (const std::exception& e) { notify_cleanup_error(e); }
}
}

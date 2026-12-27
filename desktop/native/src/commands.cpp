#include "system.hpp"
#include <shellapi.h>
#include <map>
#include <set>

namespace ubl::win {
namespace {
void autostart(bool enabled) {
    constexpr auto subkey = LR"(Software\Microsoft\Windows\CurrentVersion\Run)";
    LSTATUS status;
    if (enabled) {
        const auto value = quote(program().native());
        status = RegSetKeyValueW(HKEY_CURRENT_USER, subkey, L"USBLink", REG_SZ, value.c_str(),
                                 DWORD((value.size()+1) * sizeof(wchar_t)));
    } else {
        status = RegDeleteKeyValueW(HKEY_CURRENT_USER, subkey, L"USBLink");
        if (status == ERROR_FILE_NOT_FOUND) return;
    }
    if (status != ERROR_SUCCESS) fail("无法更改开机启动设置", status);
}
void download(std::string_view kind) {
    static const std::map<std::string_view, const wchar_t*> links = {
        {"usbipd", L"https://github.com/dorssel/usbipd-win/releases/latest"},
        {"usbip", L"https://github.com/vadimgrn/usbip-win2/releases/latest"},
        {"easytier", L"https://github.com/EasyTier/EasyTier"},
        {"vnt", L"https://rustvnt.com/docs/"},
    };
    auto link = links.find(kind);
    if (link == links.end()) throw std::invalid_argument("未知的安装组件");
    if (INT_PTR(ShellExecuteW(nullptr, L"open", link->second, nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        throw std::runtime_error("无法打开下载页面");
}
}

Json dispatch(const std::string& command, const Json& args) {
    if (!args.is_object()) throw std::invalid_argument("参数格式不正确");
    if (command == "set_auto_start") { autostart(args.at("enabled").get<bool>()); return nullptr; }
    if (command == "open_dependency_download") { download(args.at("kind").get<std::string>()); return nullptr; }
    if (command == "get_mesh_status" || command == "list_mesh_peers")
        return network_command(command, args);
    static const std::set<std::string_view> network_ops{
        "create_mesh", "join_mesh", "leave_mesh", "restart_mesh", "repair_mesh",
        "repair_lan_discovery", "ensure_mesh_service_current", "set_network_engine"
    };
    if (network_ops.contains(command)) {
        std::unique_lock lock(operation_lock(), std::try_to_lock);
        if (!lock) throw std::runtime_error("另一个 USB 或网络操作正在进行，请稍后重试");
        auto status = session_status();
        if (!status.value("ready",false)) throw std::runtime_error("请等待 USB 清理完成");
        if (command == "repair_lan_discovery") {
            ensure_lan_access();
            return network_command("get_mesh_status", Json::object());
        }
        if (command == "set_network_engine" && !usb_idle())
            throw std::runtime_error("请先停止本机 USB 共享并断开已挂载设备，再切换组网核心");
        return network_command(command, args);
    }
    static const std::set<std::string_view> usb_ops{
        "get_sharing_session", "retry_sharing_cleanup", "get_environment_status",
        "list_local_devices", "share_devices", "ensure_usb_sharing_ready", "repair_usb_sharing",
        "unshare_device", "list_remote_devices", "list_attached_devices", "attach_devices",
        "check_idle_usb_ports", "repair_usb_port", "detach_device", "detach_all_devices"
    };
    if (usb_ops.contains(command)) return usb_command(command, args);
    throw std::invalid_argument("未授权的客户端操作");
}
}

#include "devices_internal.hpp"
#include "usb.hpp"
#include <setupapi.h>
#include <shlobj.h>
#include <winioctl.h>
#include <initguid.h>
#include <usbioctl.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <thread>

namespace ubl::device {
namespace {
constexpr auto unknown_usb = R"(usb\vid_0000&pid_0000\)";

bool hub_error(Connection status) {
    return status == DeviceFailedEnumeration || status == DeviceGeneralFailure;
}

// A list that lacks a double terminator or holds several paths cannot
// unambiguously identify the driver's controller or root hub interface.
template<size_t N> bool single_string(const wchar_t (&list)[N]) {
    auto length = wcsnlen_s(list, N);
    return length && length + 1 < N && list[length + 1] == 0;
}

class PortReader {
    HANDLE handle = INVALID_HANDLE_VALUE;
public:
    explicit PortReader(const std::string& hub) {
        auto id = wide(hub);
        wchar_t paths[2048]{};
        if (CM_Get_Device_Interface_ListW(const_cast<GUID*>(&GUID_DEVINTERFACE_USB_HUB),
                id.data(), paths, static_cast<ULONG>(std::size(paths)),
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS && single_string(paths)) {
            handle = CreateFileW(paths, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, 0, nullptr);
        }
    }
    PortReader(const PortReader&) = delete;
    PortReader& operator=(const PortReader&) = delete;
    ~PortReader() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }

    ULONG size() const {
        USB_HUB_INFORMATION_EX info{};
        DWORD written{};
        if (handle == INVALID_HANDLE_VALUE ||
            !DeviceIoControl(handle, IOCTL_USB_GET_HUB_INFORMATION_EX, nullptr, 0,
                             &info, sizeof(info), &written, nullptr) ||
            written < offsetof(USB_HUB_INFORMATION_EX, HighestPortNumber) + sizeof(info.HighestPortNumber) ||
            !info.HighestPortNumber || info.HighestPortNumber > 255)
            throw std::runtime_error("无法确定虚拟端口数量");
        return info.HighestPortNumber;
    }
    Connection read(ULONG port) const {
        alignas(ULONG) std::byte buffer[1024]{};
        memcpy(buffer, &port, sizeof(port));
        DWORD written{};
        if (handle == INVALID_HANDLE_VALUE ||
            !DeviceIoControl(handle, IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX,
                             buffer, sizeof(buffer), buffer, sizeof(buffer), &written, nullptr)
            || written > sizeof(buffer)) return {};
        return port_response(port, {buffer, written});
    }
};

struct VirtualHub {
    std::string controller;
    std::string hub;
    std::vector<Node> nodes;

    static VirtualHub inspect() {
        wchar_t service[] = L"usbip2_ude", instances[1024]{};
        auto flags = CM_GETIDLIST_FILTER_SERVICE | CM_GETIDLIST_FILTER_PRESENT;
        DEVINST root{}, bus{}, other{};
        if (CM_Get_Device_ID_ListW(service, instances, static_cast<ULONG>(std::size(instances)), flags)
                != CR_SUCCESS || !single_string(instances) ||
            CM_Locate_DevNodeW(&root, instances, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS ||
            CM_Get_Child(&bus, root, 0) != CR_SUCCESS ||
            CM_Get_Sibling(&other, bus, 0) != CR_NO_SUCH_DEVNODE)
            throw std::runtime_error("无法唯一确认 USB/IP 虚拟集线器");
        VirtualHub result{instance_of(root), instance_of(bus), {}};
        if (!lower(result.hub).starts_with("usb\\root_hub"))
            throw std::runtime_error("无法确认 USB/IP 根集线器实例");

        // Bus relations can still contain removed nodes. Take only present
        // direct children, so physical hubs and nested interfaces never match.
        auto set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
        if (set == INVALID_HANDLE_VALUE) throw std::runtime_error("无法读取 USB 设备列表");
        std::unique_ptr<void, decltype(&SetupDiDestroyDeviceInfoList)> cleanup(set, SetupDiDestroyDeviceInfoList);
        SP_DEVINFO_DATA info{};
        info.cbSize = sizeof(info);
        for (DWORD index = 0; ; ++index) {
            if (!SetupDiEnumDeviceInfo(set, index, &info)) {
                if (GetLastError() == ERROR_NO_MORE_ITEMS) return result;
                throw std::runtime_error("无法读取完整 USB 设备列表");
            }
            DEVINST parent{};
            if (CM_Get_Parent(&parent, info.DevInst, 0) != CR_SUCCESS || parent != bus) continue;
            Node node{};
            ULONG bytes = sizeof(node.port);
            if (CM_Get_DevNode_Registry_PropertyW(info.DevInst, CM_DRP_ADDRESS, nullptr,
                                                  &node.port, &bytes, 0) != CR_SUCCESS ||
                bytes != sizeof(node.port) || node.port == 0 || node.port > 255 ||
                CM_Get_DevNode_Status(&node.flags, &node.problem, info.DevInst, 0) != CR_SUCCESS)
                throw std::runtime_error("无法读取 USB/IP 虚拟端口号或状态");
            node.id = instance_of(info.DevInst);
            result.nodes.push_back(std::move(node));
        }
    }

    void verify_identity(const std::string& expected_controller, const std::string& expected_hub) const {
        if (controller != expected_controller || hub != expected_hub ||
            !lower(controller).starts_with("root\\usb\\"))
            throw std::runtime_error("USB/IP 控制器已变化，已取消重启");
        auto id = wide(controller);
        DEVINST device{};
        wchar_t ids[512]{};
        ULONG bytes = sizeof(ids);
        if (CM_Locate_DevNodeW(&device, id.data(), CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS &&
            CM_Get_DevNode_Registry_PropertyW(device, CM_DRP_HARDWAREID, nullptr, ids, &bytes, 0)
                == CR_SUCCESS && bytes <= sizeof(ids)) {
            const auto last = ids + bytes / sizeof(wchar_t);
            for (const wchar_t* p = ids; p < last && *p; ) {
                auto n = wcsnlen_s(p, last - p);
                if (p + n == last) break;
                if (!_wcsicmp(p, LR"(ROOT\USBIP_WIN2\UDE)")) return;
                p += n + 1;
            }
        }
        throw std::runtime_error("无法核实 USBip 虚拟控制器硬件标识，已取消操作");
    }
};
}

Connection port_response(ULONG index, std::span<const std::byte> data) {
    constexpr auto status = offsetof(USB_NODE_CONNECTION_INFORMATION_EX, ConnectionStatus);
    constexpr auto length = status + sizeof(USB_CONNECTION_STATUS);
    if (data.size() < length) return {};
    // USBHUB3 sometimes zeroes even the requested index on a vacant port.
    if (data.size() == length && std::ranges::all_of(data, [](auto b) { return b == std::byte{}; }))
        return NoDeviceConnected;
    ULONG echo{};
    LONG state{};
    memcpy(&echo, data.data(), sizeof(echo));
    if (echo != index) return {};
    memcpy(&state, data.data() + status, sizeof(state));
    return state;
}

bool Node::repairable() const {
    return lower(id).starts_with(unknown_usb) && (flags & DN_HAS_PROBLEM)
        && problem == CM_PROB_FAILED_POST_START;
}

Json enumeration(const std::vector<Node>& nodes, ULONG port, const std::string& product,
                 const std::function<Connection()>& status) {
    const Node* match = nullptr;
    for (const auto& node : nodes) {
        if (node.port != port) continue;
        if (match) return {{"state", "unknown"}};
        match = &node;
    }
    if (match) {
        if (product.size() != 9 || product[4] != ':') return {{"state", "unknown"}};
        auto actual = lower(match->id);
        const bool missing_id = actual.starts_with(unknown_usb);
        auto expected = lower("usb\\vid_" + product.substr(0, 4) + "&pid_" + product.substr(5) + "\\");
        if (!missing_id && !actual.starts_with(expected)) return {{"state", "unknown"}};
        if (match->flags & DN_HAS_PROBLEM) {
            if (match->problem)
                return {{"state", "failed"}, {"code", match->problem}, {"repairable", match->repairable()}};
        } else if (!missing_id && (match->flags & DN_STARTED)) {
            return {{"state", "ready"}};
        }
    }
    return {{"state", hub_error(status()) ? "hubFailure" : "pending"}};
}

void check_idle(const std::vector<Node>& nodes, const Json& mounts) {
    if (!mounts.is_array() || !mounts.empty() || !std::ranges::all_of(nodes, &Node::repairable))
        throw std::runtime_error("虚拟控制器仍有其他设备或正在使用，已取消重启");
}

void check_single(const Json& mounts, const Json& target) {
    auto expected = usb::Selection::mounted(target);
    if (!mounts.is_array() || mounts.empty())
        throw std::runtime_error("故障挂载已改变，请刷新状态");
    if (mounts.size() != 1)
        throw std::runtime_error("重启虚拟控制器前，请先手动断开其他远程 USB，保留故障设备");
    if (!expected.matches(mounts.front()) || mounts.front().at("port") != expected.port)
        throw std::runtime_error("故障设备或端口已改变，请刷新状态");
}

bool recovered(const std::vector<Node>& nodes, ULONG port, const Json& mounts, Connection status) {
    const Json* current = nullptr;
    for (const auto& mount : mounts) {
        if (mount.at("port") != port) continue;
        if (current) return false;
        current = &mount;
    }
    if (!current)
        return status == NoDeviceConnected && std::ranges::find(nodes, port, &Node::port) == nodes.end();
    return status == DeviceConnected &&
        enumeration(nodes, port, current->at("vidPid"), [status] { return status; }).at("state") == "ready";
}
}

namespace ubl {
namespace {
Path system_folder(int id) {
    wchar_t path[MAX_PATH]{};
    if (SHGetFolderPathW(nullptr, id, nullptr, SHGFP_TYPE_CURRENT, path) != S_OK || !path[0])
        throw std::runtime_error("无法确认 Windows 程序目录");
    return Path(path);
}

// All elevated operations use fixed OS installation paths. No executable
// name, controller path or command line comes from the WebView.
class RepairContext {
    Path client = system_folder(CSIDL_PROGRAM_FILES) / L"USBip" / L"usbip.exe";

public:
    RepairContext() { require_safe_usbip(client); }

    Json mounts(usb::Millis timeout = 3s) const {
        return usb_parse_mounts(run(client, {"port"}, timeout).checked());
    }

    void no_persistent_imports() const {
        if (!device::trim(run(client, {"list", "--persistent"}, 4s).checked()).empty())
            throw std::runtime_error("驱动存在持久挂载或状态不明，重启可能自动连接设备，已取消操作");
    }

    void release(const Json& target) const {
        const auto selected = usb::Selection::mounted(target);
        usb::Reports reports;
        reports.ports = [&](usb::Millis timeout) {
            auto devices = mounts(timeout);
            if (!devices.empty()) device::check_single(devices, target);
            return devices;
        };
        reports.pause = [](usb::Millis delay) { std::this_thread::sleep_for(delay); };
        usb::disconnect(selected, reports, [&](const usb::Args& args) {
            return run(client, args).checked();
        });
    }
};

struct RepairRequest {
    ULONG port{};
    std::optional<Json> mount;

    explicit RepairRequest(const Json& target) {
        if (target.at("kind") == "mounted") {
            mount = target.at("mount");
            port = usb::Selection::mounted(*mount).port;
        } else if (target.at("kind") == "idle") {
            const auto& number = target.at("port");
            if (number.is_number_integer() && number >= 1 && number <= 255) port = number.get<ULONG>();
        }
        if (!port) throw std::runtime_error("虚拟端口号无效");
    }

    device::VirtualHub inspect(const RepairContext& context) const {
        context.no_persistent_imports();
        auto imports = context.mounts();
        auto hub = device::VirtualHub::inspect();
        if (mount) device::check_single(imports, *mount);
        else device::check_idle(hub.nodes, imports);

        auto product = mount ? mount->at("vidPid").get<std::string>() : std::string{"0000:0000"};
        auto result = device::enumeration(hub.nodes, port, product, [&] {
            return device::PortReader(hub.hub).read(port);
        });
        if (result.at("state") != "hubFailure" && !result.value("repairable", false))
            throw std::runtime_error("未确认端口仍有枚举故障，已取消修复");
        return hub;
    }
};
}

void annotate_ports(Json& mounts) {
    for (auto& row : mounts) row["enumeration"] = {{"state", "unknown"}};
    if (mounts.empty()) return;
    try {
        auto hub = device::VirtualHub::inspect();
        std::optional<device::PortReader> reader;
        for (auto& row : mounts) {
            const auto port = row.at("port").get<ULONG>();
            row["enumeration"] = device::enumeration(hub.nodes, port, row.at("vidPid"), [&] {
                if (!reader) reader.emplace(hub.hub);
                return reader->read(port);
            });
        }
    } catch (const std::exception&) {
        // Driver imports remain individually disconnectable during PnP changes.
    }
}

Json idle_failure() {
    RepairContext context;
    auto hub = device::VirtualHub::inspect();
    device::check_idle(hub.nodes, context.mounts());
    for (const auto& node : hub.nodes) if (node.repairable()) return node.port;
    device::PortReader reader(hub.hub);
    const auto count = reader.size();
    for (ULONG port = 1; port <= count; ++port) {
        auto status = reader.read(port);
        if (!status) throw std::runtime_error("无法确认虚拟端口 " + std::to_string(port) + " 的状态");
        if (device::hub_error(status)) return port;
    }
    return nullptr;
}

void repair_usb_port(const Json& target) {
    const RepairRequest request(target);
    auto hub = request.inspect(RepairContext{});
    hub.verify_identity(hub.controller, hub.hub);
    elevate({{"kind", "usb_port_repair"}, {"target", target}, {"controller", hub.controller}, {"hub", hub.hub}});
}

void repair_elevated(const Json& task) {
    const RepairRequest request(task.at("target"));
    const RepairContext context;
    const auto controller = task.at("controller").get<std::string>();
    const auto hub_id = task.at("hub").get<std::string>();
    request.inspect(context).verify_identity(controller, hub_id);
    if (request.mount) context.release(*request.mount);

    // Another client may have appeared during UAC or while the driver was
    // releasing the requested port. Revalidate everything before the restart.
    context.no_persistent_imports();
    const auto idle = device::VirtualHub::inspect();
    idle.verify_identity(controller, hub_id);
    device::check_idle(idle.nodes, context.mounts());
    auto result = run(system_folder(CSIDL_SYSTEM) / L"pnputil.exe", {"/restart-device", idle.controller});
    if (result.code == 3010) throw std::runtime_error("Windows 要求重启电脑才能恢复虚拟控制器，请先保存工作");
    result.checked();

    auto deadline = std::chrono::steady_clock::now() + 20s;
    while (std::chrono::steady_clock::now() < deadline) {
        try {
            auto current = device::VirtualHub::inspect();
            current.verify_identity(controller, hub_id);
            auto status = device::PortReader(current.hub).read(request.port);
            if (device::recovered(current.nodes, request.port, context.mounts(2s), status)) return;
        } catch (const std::exception&) {
            // PnP is allowed to be transiently absent. Only read status here.
        }
        std::this_thread::sleep_for(250ms);
    }
    throw std::runtime_error("已请求重启，但尚未确认端口恢复。请刷新状态，断开后可检查虚拟控制器。");
}
}

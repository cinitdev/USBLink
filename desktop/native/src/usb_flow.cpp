#include "usb.hpp"
#include <algorithm>
#include <charconv>

namespace ubl::usb {
namespace {
using std::runtime_error;
using std::string;
using std::to_string;

// All time budgets include the time spent running the external client.
class Window {
    const Reports& reports_;
    const Clock::time_point end_;
public:
    explicit Window(const Reports& r) : reports_(r), end_(r.now() + 15s) {}
    Millis left() const { return std::max(0ms, std::chrono::ceil<Millis>(end_ - reports_.now())); }
    void sleep(Millis step) const { reports_.pause(std::min(step, left())); }
};

int receipt(std::string_view response) {
    auto i = response.find_first_not_of(" \r\n\t");
    if (i != response.npos) {
        response = response.substr(i, response.find_last_not_of(" \r\n\t") - i + 1);
        int n{};
        auto [end, ec] = std::from_chars(response.data(), response.data()+response.size(), n);
        if (ec == std::errc{} && end == response.data()+response.size() && n > 0 && n <= 255) return n;
    }
    throw runtime_error("USB/IP 未返回有效的挂载端口，连接结果待确认，未重复提交挂载");
}

const Json* locate(const Selection& selection, const Json& ports) {
    const Json* found = nullptr;
    for (const auto& row : ports) {
        if (row.at("busId") != selection.bus ||
            _stricmp(row.at("host").get_ref<const string&>().c_str(), selection.host.c_str()) != 0) continue;
        if (found || !selection.matches(row))
            throw runtime_error("挂载端口或 USB 标识发生变化，请检查当前挂载");
        found = &row;
    }
    return found;
}

// Keep the original device path across transient gaps. A new export taking
// the same bus ID must be selected explicitly, even if its VID/PID matches.
void await_export(const Selection& device, const Reports& reports) {
    Window window(reports);
    string pinned, last_error;
    Clock::time_point since{};
    int consecutive = 0;
    while (window.left() > 0ms) {
        reports.check_session();
        Json signed_export;
        string output;
        try {
            if (reports.phone) signed_export = reports.phone();
            if (window.left() <= 0ms) break;
            output = reports.list(std::min(window.left(), 3000ms));
            last_error.clear();
        } catch (const std::exception& e) {
            last_error = e.what();
            consecutive = 0;
            window.sleep(300ms);
            continue;
        }
        if (window.left() <= 0ms) break;
        if (reports.phone && (signed_export.at("bus_id") != device.bus ||
            _stricmp(signed_export.at("vid_pid").get_ref<const string&>().c_str(), device.model.c_str()) != 0))
            throw runtime_error("手机共享设备已变化，请刷新后重新选择");
        string path;
        for (const auto& item : exports(output)) {
            if (item.bus != device.bus) continue;
            if (!path.empty() || item.path.empty() || _stricmp(item.model.c_str(), device.model.c_str()) != 0)
                throw runtime_error("设备 " + device.bus + " 的共享标识已变化或不完整，未提交挂载");
            if (reports.phone && signed_export.at("path") != item.path)
                throw runtime_error("手机 USB 记录与认证来源不一致，未提交挂载");
            path = item.path;
        }
        if (path.empty()) {
            consecutive = 0;
        } else {
            if (!pinned.empty() && path != pinned)
                throw runtime_error("设备 " + device.bus + " 在准备期间发生变化，请刷新后重新选择，未提交挂载");
            pinned = path;
            if (consecutive++ == 0) since = reports.now();
            if (consecutive >= 3 && reports.now()-since >= 1500ms) return;
        }
        window.sleep(300ms);
    }
    throw runtime_error("设备 " + device.bus + " 的共享端尚未就绪，未提交挂载。" + last_error);
}

Json await_started(const Selection& device, const Reports& reports) {
    Window window(reports);
    Json prior_failure;
    string detail;
    while (window.left() > 0ms) {
        Json snapshot;
        try {
            snapshot = reports.ports(std::min(2000ms, window.left()));
        } catch (const std::exception& e) {
            prior_failure = nullptr;
            detail = e.what();
            window.sleep(250ms);
            continue;
        }
        detail.clear();
        auto current = locate(device, snapshot);
        Json failure;
        if (current) {
            const auto& enumeration = current->at("enumeration");
            const auto state = enumeration.value("state", "unknown");
            if (state == "ready") return snapshot;
            const auto port = current->at("port").get<int>();
            detail = "端口 " + to_string(port);
            if (state == "failed" || state == "hubFailure") {
                failure = Json::array({port, enumeration});
                detail += state == "failed"
                    ? " 的 USB 设备启动失败（Windows 错误 " + to_string(enumeration.at("code").get<unsigned>()) + "）"
                    : " 的 USB 枚举失败";
                detail += enumeration.value("repairable", true)
                    ? "，请在连接页修复虚拟控制器" : "，请检查设备管理器";
                // Windows can briefly return an old devnode when reusing a port.
                if (failure == prior_failure) throw runtime_error(detail);
            } else {
                detail += " 已分配，Windows 尚未确认设备启动";
            }
        }
        prior_failure = std::move(failure);
        window.sleep(250ms);
    }
    throw runtime_error("设备 " + device.bus + " 在 15 秒内未能确认挂载并启动。" + detail +
                        "请在“已连接”中检查端口状态，未自动重试");
}
}

Json connect_selected(const std::vector<Selection>& devices, const Reports& reports,
                      const std::function<void()>& confirm_peer, const Submit& submit) {
    auto snapshot = reports.ports(5s);
    std::vector<Selection> pinned;
    for (auto item : devices) {
        reports.check_session();
        if (!locate(item, snapshot)) {
            await_export(item, reports);
            confirm_peer();
            reports.check_session();
            snapshot = reports.ports(3s);
        }
        if (auto existing = locate(item, snapshot)) {
            item.port = existing->at("port").get<int>();
            if (existing->at("enumeration").at("state") == "ready") {
                pinned.push_back(item);
                continue;
            }
        } else {
            reports.check_session();
            item.port = receipt(submit({"--tcp-port","43240","attach","--once","--terse",
                                        "-r",item.host,"-b",item.bus}));
        }
        try {
            snapshot = await_started(item, reports);
        } catch (const std::exception& e) {
            throw runtime_error(string(e.what())+"（USB "+item.bus+"，分配端口 "+to_string(item.port)+"）");
        }
        pinned.push_back(item);
    }
    for (const auto& item : pinned) {
        auto row = locate(item, snapshot);
        if (!row || row->at("enumeration").at("state") != "ready")
            throw runtime_error("部分 USB 连接已断开或 Windows 未确认设备启动，请查看本机挂载状态");
    }
    return snapshot;
}

Json disconnect(const std::optional<Selection>& device, const Reports& reports, const Submit& submit) {
    auto ports = reports.ports(5s);
    if (ports.empty()) return ports;
    Args command{"detach","--all"};
    if (device) {
        bool found = false;
        for (const auto& row : ports) {
            const bool port = row.at("port") == device->port;
            const bool identity = device->same_device(row);
            if (port != identity)
                throw runtime_error("所选 USB 的挂载端口已变化，未执行断开，请刷新后重新选择");
            found |= port;
        }
        if (!found) return ports;
        command = {"detach","--port",to_string(device->port)};
    }
    string command_error;
    try {
        submit(command);
    } catch (const std::exception& e) {
        command_error = e.what();
    }
    Window window(reports);
    string last;
    while (window.left() > 0ms) {
        try {
            ports = reports.ports(std::min(2000ms, window.left()));
            if (ports.empty() || (device && std::none_of(ports.begin(), ports.end(),
                    [&](const Json& row) { return device->same_device(row); }))) return ports;
            last = "仍有 " + to_string(ports.size()) + " 个挂载";
        } catch (const std::exception& e) {
            last = e.what();
        }
        window.sleep(250ms);
    }
    throw runtime_error("无法确认 USB 已断开。" + last + " " + command_error);
}
}

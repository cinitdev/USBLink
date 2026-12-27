#include "network.hpp"
#include "devices.hpp"
#include <algorithm>
#include <regex>

namespace ubl::net {
namespace {
std::string clean(const Json& value, size_t limit) {
    if (!value.is_string()) return {};
    const auto& text = value.get_ref<const std::string&>();
    if (text.empty() || text.size() > limit * 4) return {};
    auto chars = wide(text);
    size_t n = 0;
    for (wchar_t c : chars) {
        if (c < 32 || (c >= 127 && c <= 159)) return {};
        if (c < 0xdc00 || c > 0xdfff) ++n;
    }
    const auto start = text.find_first_not_of(' ');
    if (start == std::string::npos || n > limit) return {};
    return text.substr(start, text.find_last_not_of(' ') - start + 1);
}

std::string lower(std::string text) {
    for (auto& c : text) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return text;
}

Json sanitize_occupancy(Json raw) {
    if (!raw.is_object()) return nullptr;
    const auto state = raw["state"];
    if (state != "free" && state != "releasing" && state != "connected" && state != "connecting")
        return Json{{"state","unknown"}, {"computerId",nullptr}, {"computerName",nullptr}};
    Json result{{"state",state},{"computerId",nullptr},{"computerName",nullptr}};
    if (state == "free" || !raw["computerId"].is_string()) return result;
    const auto id = raw["computerId"].get<std::string>();
    if (id.size() != 64 || id.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        return result;
    result["computerId"] = id;
    auto name = clean(raw["computerName"], 80);
    if (!name.empty()) result["computerName"] = name;
    return result;
}
}

std::string occupied(const Json& occupancy, const std::string& fingerprint) {
    if (!occupancy.is_object()) return {};
    const auto state = occupancy.value("state", "unknown");
    if (state == "free") return {};
    if (state == "unknown") return "手机设备占用状态待确认，请刷新后再连接";
    if (!fingerprint.empty() && occupancy.at("computerId") == fingerprint) return {};
    const std::string who = occupancy.at("computerName").is_string()
        ? occupancy.at("computerName").get<std::string>() : "另一台电脑";
    if (state == "connected") return "此设备已被「" + who + "」连接，请先在该电脑断开";
    if (state == "connecting") return "「" + who + "」正在连接此设备，请等待当前操作完成";
    return "「" + who + "」正在释放设备占用，请稍后再连接";
}

Json parse_share(const std::string& payload) {
    auto raw = Json::parse(payload, nullptr, false);
    if (!raw.is_object() || !raw["enabled"].is_boolean() ||
        !raw["elapsedMs"].is_number_unsigned() || raw["elapsedMs"] > 315576000000ULL ||
        !raw["remainingMs"].is_number_integer() || raw["remainingMs"] < -1 ||
        (raw["remainingMs"].is_number_unsigned() && raw["remainingMs"] > uint64_t(INT64_MAX)) ||
        !raw["limitMinutes"].is_number_unsigned() || raw["limitMinutes"] > 10080)
        throw std::runtime_error("手机共享状态无效");
    auto access = raw["access"];
    if (access != "allowed" && access != "unrestricted" && access != "pending" &&
        access != "blocked" && access != "unverified")
        throw std::runtime_error("手机访问授权状态无效");
    if (!raw["pathAllowed"].is_null() && !raw["pathAllowed"].is_boolean())
        throw std::runtime_error("手机路径确认状态无效");
    auto now = std::chrono::system_clock::now().time_since_epoch();
    Json info{{"sampledAt",std::chrono::duration_cast<std::chrono::milliseconds>(now).count()},
              {"occupancy",sanitize_occupancy(raw["occupancy"])}};
    for (auto field : {"enabled","elapsedMs","remainingMs","limitMinutes","access","pathAllowed"})
        info[field] = raw[field];
    for (auto field : {"sharingMode","sharingState","preparation"}) {
        auto value = clean(raw[field], 160);
        if (value.empty()) info[field] = nullptr;
        else info[field] = value;
    }
    return info;
}

Json parse_export(const std::string& payload) {
    static const std::regex path(
        "^/usblink/experimental/adb/[a-fA-F0-9]{8}-[a-fA-F0-9]{4}-[a-fA-F0-9]{4}-[a-fA-F0-9]{4}-[a-fA-F0-9]{12}$");
    auto raw = Json::parse(payload, nullptr, false);
    if (!raw.is_object() || raw["bus_id"] != "99-1" || raw["vid_pid"] != "18d1:4ee7" ||
        !raw["path"].is_string() || !std::regex_match(raw["path"].get<std::string>(), path) ||
        clean(raw["name"], 160).empty()) throw std::runtime_error("手机 USB 导出信息无效");
    return raw;
}

void apply_names(Json& devices, const Json& names) {
    if (!names.is_array()) return;
    static const std::regex ids("^[a-fA-F0-9]{4}:[a-fA-F0-9]{4}$");
    for (auto& target : devices) {
        for (const auto& source : names) {
            if (!source.is_object() || !source.contains("bus_id") ||
                source.at("bus_id") != target.at("busId") || !source.contains("name") ||
                !source.contains("vid_pid") || !source["vid_pid"].is_string()) continue;
            auto id = source["vid_pid"].get<std::string>();
            auto vid = target.at("vidPid").get<std::string>();
            if (!std::regex_match(id, ids) || lower(id) != lower(vid)) continue;
            auto name = clean(source["name"], 160);
            if (name.empty()) continue;
            target.update(Json{{"name",name}, {"detail",classify(name, vid)}, {"friendlyName",true}});
            break;
        }
    }
}

Json summarize(int phase, bool transport) {
    // The bridge may accept a loopback TCP connection before the remote
    // application or its USB/IP exporter has finished starting.
    static constexpr const char* reasons[] = {
        "对方 USBLink 在线，正在清理上次的 USB 会话",
        "对方 USBLink 在线，但 USB 共享服务不可达，请对方检查共享设置",
        "对方 USBLink 正在退出，已停止接受新连接",
        "对方 USBLink 在线，但 USB 会话未就绪，请对方处理清理错误",
        nullptr, "手机模块在线，但 ADB 转发端口不可达，请检查手机共享状态",
        nullptr, "手机模块在线，但共享遇到问题，请在手机 WebUI 查看并处理错误",
        "手机在线，USB ADB 共享已关闭，请在手机 WebUI 开启",
        "手机在线，但 USB 共享端口不可达", "手机在线，正在准备 USB ADB 共享",
        "手机 USB ADB 共享遇到问题，请在手机 WebUI 查看错误"
    };
    bool verified = phase >= 0 && phase < static_cast<int>(std::size(reasons));
    bool android = verified && phase >= 4;
    bool usb = (phase == 1 || phase == 9) && transport;
    bool adb = phase == 5 && transport;
    Json problem = nullptr;
    if (!verified) problem = "对方 USBLink 未运行或不可达，请双方更新并打开 USBLink，允许会话访问规则后重试";
    else if (!usb && !adb && reasons[phase]) problem = reasons[phase];
    return Json{{"online",verified && phase != 2}, {"usbReady",usb},
                {"usbKind",android && phase >= 8 ? "android-adb-experimental" : "usbip"},
                {"os",android ? "android" : verified ? "windows" : "unknown"},
                {"adbReady",adb}, {"adbState",phase == 4 ? "off" : adb ? "ready" :
                    phase == 6 || phase == 10 ? "preparing" :
                    phase == 5 || phase == 7 ? "error" : "unavailable"},
                {"problem",problem}, {"sharingInfo",nullptr}};
}
}

#include "devices_internal.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <regex>
#include <set>

namespace ubl::device {
std::string lower(std::string value) {
    for (auto& ch : value) if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
    return value;
}

std::string trim(std::string_view value) {
    constexpr auto space = " \r\n\t\v\f";
    auto begin = value.find_first_not_of(space);
    if (begin == value.npos) return {};
    return std::string(value.substr(begin, value.find_last_not_of(space) + 1 - begin));
}

static void check_cm(CONFIGRET code) {
    if (code != CR_SUCCESS)
        throw std::runtime_error("无法确认 USB 设备来源，请刷新后重试。Windows 设备树错误 " + std::to_string(code));
}

std::string instance_of(DEVINST node) {
    wchar_t value[MAX_DEVICE_ID_LEN]{};
    check_cm(CM_Get_Device_IDW(node, value, MAX_DEVICE_ID_LEN, 0));
    return utf8(value);
}

bool physical_tree(DEVINST node, DEVINST root, const AncestryStep& step) {
    std::set<DEVINST> visited;
    while (node != root) {
        if (visited.size() >= 64 || !visited.insert(node).second)
            throw std::runtime_error("USB 父节点异常，无法确认设备来源");
        const auto [parent, service] = step(node);
        if (lower(service) == "usbip2_ude") return false;
        node = parent;
    }
    return true;
}

static std::optional<DEVINST> physical_node(const std::string& id) {
    if (id.empty() || id.find('\0') != id.npos)
        throw std::runtime_error("USB 设备实例标识无效");
    auto instance = wide(id);
    DEVINST node{}, root{};
    auto status = CM_Locate_DevNodeW(&node, instance.data(), CM_LOCATE_DEVNODE_NORMAL);
    if (status == CR_NO_SUCH_DEVNODE) return std::nullopt;
    check_cm(status);
    check_cm(CM_Locate_DevNodeW(&root, nullptr, CM_LOCATE_DEVNODE_NORMAL));
    bool local = physical_tree(node, root, [](DEVINST current) {
        wchar_t service[512]{};
        ULONG size = sizeof(service);
        auto rc = CM_Get_DevNode_Registry_PropertyW(current, CM_DRP_SERVICE, nullptr,
                                                    service, &size, 0);
        // Composite interfaces can lack services, but must have a readable parent.
        if (rc != CR_NO_SUCH_VALUE) check_cm(rc);
        DEVINST parent{};
        check_cm(CM_Get_Parent(&parent, current, 0));
        return std::pair{parent, rc == CR_SUCCESS ? utf8(service) : std::string{}};
    });
    return local ? std::optional{node} : std::nullopt;
}

static void valid_bus(const std::string& bus) {
    static const std::regex pattern(R"(^[0-9]+-[0-9]+(\.[0-9]+)*$)");
    if (!std::regex_match(bus, pattern)) throw std::runtime_error("无效的设备编号 " + bus);
}

std::vector<Source> physical_sources(const std::string& state, const ResolveNode& resolve) {
    static const std::regex product_id("VID_([a-f0-9]{4})&PID_([a-f0-9]{4})", std::regex::icase);
    std::vector<Source> result;
    std::set<std::string> slots;
    try {
        const auto snapshot = Json::parse(state);
        const auto& rows = snapshot.at("Devices").get_ref<const Json::array_t&>();
        for (const auto& item : rows) {
            auto optional_text = [&](const char* field) -> std::optional<std::string> {
                auto it = item.find(field);
                if (it == item.end() || it->is_null()) return {};
                return it->get<std::string>();
            };
            auto description = item.at("Description").get<std::string>();
            auto original = item.at("InstanceId").get<std::string>();
            auto bus = optional_text("BusId").value_or("");
            if (bus.empty()) continue;
            valid_bus(bus);
            if (!slots.insert(bus).second) throw std::runtime_error("USB 端口标识重复，请刷新后重试");
            auto stub = optional_text("StubInstanceId").value_or("");
            auto node = resolve(stub.empty() ? original : stub);
            if (!node) continue;
            std::smatch id;
            if (!std::regex_search(original, id, product_id))
                throw std::runtime_error("USB 状态缺少有效的 VID/PID");
            bool attached = optional_text("ClientIPAddress").has_value();
            bool shared = attached || optional_text("PersistedGuid").has_value();
            result.push_back({*node, bus, original, description, lower(id.str(1) + ":" + id.str(2)),
                              !stub.empty(), attached, shared});
        }
    } catch (const Json::exception&) {
        throw std::runtime_error("无法识别 usbipd-win 的 JSON 状态，请更新共享组件");
    }
    return result;
}

void check_targets(const std::vector<Source>& devices, const std::vector<std::string>& ids) {
    for (const auto& bus : ids) {
        valid_bus(bus);
        if (std::ranges::find(devices, bus, &Source::bus) == devices.end())
            throw std::runtime_error("设备 " + bus + " 不是可共享的本机 USB，可能已拔出。接收到的设备不能再次共享。");
    }
}

Json display(const Source& source, const std::string& model) {
    auto name = model.empty() ? source.description : model;
    if (trim(name).empty()) name = "USB 设备 " + source.product;
    auto detail = classify(name, source.product);
    if (detail.starts_with("USB 设备 ·")) detail = classify(source.description, source.product);
    return {{"busId", source.bus}, {"vidPid", source.product}, {"name", name}, {"detail", detail},
            {"attached", source.attached}, {"shared", source.shared}, {"friendlyName", true}};
}

using Version = std::array<unsigned, 4>;
static std::optional<Version> version_parts(std::string_view text) {
    Version parts{};
    for (size_t i = 0; i < parts.size(); ++i) {
        const auto end = text.data() + text.size();
        auto [next, ec] = std::from_chars(text.data(), end, parts[i]);
        if (ec != std::errc{}) return {};
        if (next == end) return i ? std::optional{parts} : std::nullopt;
        if (*next != '.') return {};
        text.remove_prefix(next - text.data() + 1);
    }
    return {};
}

bool safe_versions(std::string_view client, std::string_view driver) {
    // The userspace version and the loaded UDE package may differ following an update.
    const auto exe = version_parts(client), ude = version_parts(driver);
    return exe && ude && *exe >= Version{0, 9, 8, 0} && *ude > Version{1, 45, 29, 368};
}

std::string driver_ver(std::string_view inf) {
    while (!inf.empty()) {
        auto eol = inf.find_first_of("\r\n");
        auto line = inf.substr(0, eol);
        auto eq = line.find('=');
        auto comma = line.find(',');
        if (eq < comma && comma != line.npos && lower(trim(line.substr(0, eq))) == "driverver")
            return trim(line.substr(comma + 1));
        if (eol == inf.npos) break;
        inf.remove_prefix(eol + 1);
    }
    return {};
}

static std::string driver_version() {
    try {
        wchar_t path[32768]{};
        DWORD bytes = sizeof(path), type{};
        if (RegGetValueW(HKEY_LOCAL_MACHINE, LR"(SYSTEM\CurrentControlSet\Services\usbip2_ude)",
                         L"ImagePath", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                         &type, path, &bytes) != ERROR_SUCCESS) return {};
        std::wstring image = path;
        if (type == REG_EXPAND_SZ) {
            DWORD n = ExpandEnvironmentStringsW(image.c_str(), path, static_cast<DWORD>(std::size(path)));
            if (!n || n > std::size(path)) return {};
            image = path;
        }
        if (image.size() > 1 && image.front() == '"' && image.back() == '"')
            image = image.substr(1, image.size() - 2);
        if (!_wcsnicmp(image.c_str(), L"\\SystemRoot\\", 12)) {
            UINT n = GetWindowsDirectoryW(path, static_cast<UINT>(std::size(path)));
            if (!n || n >= std::size(path)) return {};
            image = std::wstring(path) + image.substr(11);
        }
        if (image.starts_with(L"\\??\\")) image.erase(0, 4);
        Path driver(image);
        if (!driver.is_absolute()) return {};
        auto inf = read_file(driver.parent_path() / "usbip2_ude.inf");
        if (inf.starts_with("\xff\xfe") && inf.size() % 2 == 0) {
            std::wstring decoded(inf.size() / 2 - 1, L'\0');
            memcpy(decoded.data(), inf.data() + 2, inf.size() - 2);
            return driver_ver(utf8(decoded));
        }
        return driver_ver(inf);
    } catch (const std::exception&) {
        return {};
    }
}

static std::string tool_version(const std::optional<Path>& path) {
    if (!path) return {};
    try {
        static const std::regex pattern(R"(\b[0-9]+(\.[0-9]+){1,3}\b)");
        auto text = run(*path, {"--version"}).text();
        std::smatch result;
        if (std::regex_search(text, result, pattern)) return result.str();
    } catch (const std::exception&) {}
    return {};
}
}

namespace ubl {
std::string classify(const std::string& name, const std::string& vid_pid) {
    const auto text = device::lower(name);
    auto contains = [&](std::initializer_list<const char*> words) {
        return std::ranges::any_of(words, [&](auto word) { return text.find(word) != text.npos; });
    };
    std::string category = "USB 设备";
    if (contains({"android", "pixel", "phone", "redmi", "xiaomi"})) category = "Android 设备";
    else if (contains({"serial", "ch340", "prolific"})) category = "USB 串行设备";
    else if (contains({"disk", "storage", "sandisk"})) category = "USB 存储设备";
    return category + " · " + vid_pid;
}

std::string safe_remote_name(const std::string& name, const std::string& vid_pid) {
    auto text = device::lower(name);
    if (device::lower(vid_pid) == "18d1:4ee7"
        && (text.find("nexus/pixel") != text.npos || text.find("charging + debug") != text.npos))
        return "Android 调试设备";
    return device::trim(name);
}

Json local_devices() {
    const auto tool = find_tool("usbipd.exe");
    if (!tool) throw std::runtime_error("未安装 usbipd-win，请先在设置中安装");
    auto local = device::physical_sources(run(*tool, {"state"}).checked(), device::physical_node);
    const auto models = device::names(local);
    Json rows = Json::array();
    for (size_t i = 0; i < local.size(); ++i) rows.push_back(device::display(local[i], models[i]));
    return rows;
}

void ensure_local_share_targets(const Path& usbipd, const std::vector<std::string>& bus_ids) {
    // No naming cache or metadata writes in the elevated worker.
    device::check_targets(device::physical_sources(run(usbipd, {"state"}).checked(), device::physical_node),
                          bus_ids);
}

Json usbip_safety(const std::optional<Path>& client) {
    const auto version = device::tool_version(client);
    const bool safe = client && device::safe_versions(version, device::driver_version());
    Json result{{"usbipVersion", nullptr}, {"usbipSafe", safe}, {"usbipProblem", nullptr}};
    if (!version.empty()) result["usbipVersion"] = version;
    if (client && !safe)
        result["usbipProblem"] = "检测到 usbip-win2 " + (version.empty() ? "未知版本" : version) +
            " 的驱动过旧或版本无法确认。为避免蓝屏，已阻止远程挂载。请更新到 0.9.8.0 或更高版本并重启 Windows。";
    return result;
}

Json usb_environment() {
    auto client = find_tool("usbip.exe"), server = find_tool("usbipd.exe");
    Json result = usbip_safety(client);
    result["usbipInstalled"] = client.has_value();
    result["usbipdInstalled"] = server.has_value();
    auto version = device::tool_version(server);
    result["usbipdVersion"] = version.empty() ? Json(nullptr) : Json(version);
    return result;
}

void require_safe_usbip(const Path& client) {
    const auto result = usbip_safety(client);
    if (!result.at("usbipSafe").get<bool>()) throw std::runtime_error(result.at("usbipProblem").get<std::string>());
}
}

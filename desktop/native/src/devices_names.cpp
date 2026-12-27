#include "devices_internal.hpp"
#include <initguid.h>
#include <devpkey.h>
#include <wincrypt.h>
#include <algorithm>
#include <array>
#include <regex>
#include <set>

namespace ubl::device {
namespace {
constexpr size_t max_names = 512, max_instances = 8;
constexpr std::uint64_t history_days = 180;

std::string digest(std::string_view text) {
    std::array<BYTE, 32> bytes{};
    DWORD count = static_cast<DWORD>(bytes.size());
    if (!CryptHashCertificate2(L"SHA256", 0, nullptr, reinterpret_cast<const BYTE*>(text.data()),
                               static_cast<DWORD>(text.size()), bytes.data(), &count) || count != bytes.size())
        throw std::runtime_error("无法计算 USB 名称索引");
    constexpr auto hex = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (auto b : bytes) {
        out += hex[b >> 4];
        out += hex[b & 15];
    }
    return out;
}

bool hash_text(const std::string& value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdefABCDEF") == value.npos;
}

std::string serial_digest(const std::string& instance) {
    // Reject location strings, interface suffixes, and dummy serials. Preserve
    // the case of the original serial when looking up a different boot mode.
    static const std::regex id(R"(^USB\\VID_[a-f0-9]{4}&PID_[a-f0-9]{4}\\([a-z0-9_-]{8,128})$)",
                               std::regex::icase);
    std::smatch match;
    if (!std::regex_match(instance, match, id)) return {};
    const auto serial = match.str(1);
    if (std::set<char>(serial.begin(), serial.end()).size() < 4) return {};
    auto normalized = lower(serial);
    for (auto dummy : {"0123456789", "123456789", "abcdef", "deadbeef", "unknown", "default",
                       "serial", "android", "fastboot", "none", "null"})
        if (normalized.find(dummy) != normalized.npos) return {};
    return digest(serial);
}

std::string devnode_model(DEVINST node) {
    constexpr size_t max_chars = 512;
    for (const auto* key : {&DEVPKEY_Device_Model, &DEVPKEY_Device_BusReportedDeviceDesc,
                            &DEVPKEY_Device_FriendlyName, &DEVPKEY_Device_DeviceDesc}) {
        wchar_t buffer[max_chars]{};
        ULONG bytes = sizeof(buffer);
        DEVPROPTYPE type{};
        if (CM_Get_DevNode_PropertyW(node, key, &type, reinterpret_cast<PBYTE>(buffer), &bytes, 0)
                != CR_SUCCESS || type != DEVPROP_TYPE_STRING || bytes < sizeof(wchar_t)
                || bytes > sizeof(buffer) || bytes % sizeof(wchar_t) || buffer[bytes / sizeof(wchar_t) - 1])
            continue;
        auto name = model_text(utf8(buffer), key == &DEVPKEY_Device_Model);
        if (!name.empty()) return name;
    }
    return {};
}

std::string interface_model(const Source& item) {
    // Phones often publish a model only through WPD. Descend into that
    // device's own interfaces, never a new physical USB device below a hub.
    auto begin = item.id.find('\\');
    auto end = begin == item.id.npos ? item.id.npos : item.id.find('\\', begin + 1);
    if (end == item.id.npos) return {};
    auto hardware = item.id.substr(begin + 1, end - begin - 1);
    std::vector<std::pair<DEVINST, unsigned>> queue{{item.node, 0}};
    std::set<DEVINST> visited{item.node};
    std::string model;
    for (size_t i = 0; i < queue.size(); ++i) {
        auto [parent, depth] = queue[i];
        if (depth == 4) continue;
        DEVINST child{};
        for (auto status = CM_Get_Child(&child, parent, 0); status == CR_SUCCESS;) {
            if (!visited.insert(child).second || visited.size() > 64) return {};
            auto id = lower(instance_of(child));
            if (!id.starts_with("usb\\") || same_interface(id, hardware)) {
                auto text = devnode_model(child);
                if (!text.empty()) {
                    if (!model.empty() && lower(model) != lower(text)) return {};
                    model = std::move(text);
                }
                queue.emplace_back(child, depth + 1);
            }
            auto current = child;
            status = CM_Get_Sibling(&child, current, 0);
        }
    }
    return model;
}

Observation observe(const Source& item) {
    auto data = observe_id(item);
    if (item.exported) return data;
    DWORD caps{};
    ULONG length = sizeof(caps);
    data.unique = CM_Get_DevNode_Registry_PropertyW(item.node, CM_DRP_CAPABILITIES,
                      nullptr, &caps, &length, 0) == CR_SUCCESS
               && length == sizeof(caps) && (caps & CM_DEVCAP_UNIQUEID);
    auto name = devnode_model(item.node);
    if (name.empty()) name = interface_model(item);
    if (!name.empty()) data.model = std::move(name);
    return data;
}
}

bool same_interface(std::string id, std::string hardware) {
    return !hardware.empty() && lower(id).starts_with("usb\\" + lower(hardware) + "&mi_");
}

std::string model_text(std::string_view value, bool explicit_model) {
    auto name = trim(value);
    if (name.size() < 2 || name.size() > 640 || name.find_first_of("\\/:#") != name.npos) return {};
    auto normalized = lower(name);
    for (auto label : {"android", "adb", "fastboot", "bootloader", "interface", "composite",
                       "mtp", "usb", "vid_", "pid_", "unknown", "设备", "接口", "驱动",
                       "调试", "便携", "未知"})
        if (normalized.find(label) != normalized.npos) return {};
    if (!explicit_model && name.find_first_of("0123456789") == name.npos) return {};
    const auto characters = wide(name);
    std::vector<WORD> types(characters.size());
    if (types.empty() || !GetStringTypeW(CT_CTYPE1, characters.data(), static_cast<int>(types.size()),
                                         types.data())) return {};
    if (std::ranges::any_of(types, [](WORD t) { return t & C1_CNTRL; }) ||
        !std::ranges::any_of(types, [](WORD t) { return t & C1_ALPHA; })) return {};
    auto length = std::ranges::count_if(name, [](unsigned char c) { return (c & 0xc0) != 0x80; });
    return length >= 2 && length <= 160 ? name : "";
}

Observation observe_id(const Source& source) {
    return {serial_digest(source.id), digest(source.id), model_text(source.description, false),
            false, source.exported};
}

NameCache NameCache::load(const Path& file) {
    NameCache history;
    try {
        if (std::filesystem::file_size(file) > 1024 * 1024) return {};
        const auto saved = Json::parse(unprotect(read_file(file)));
        const auto& rows = saved.at("entries");
        if (!rows.is_object() || rows.size() > max_names) return {};
        for (const auto& [key, row] : rows.items()) {
            if (!hash_text(key) || !row.at("day").is_number_unsigned()) return {};
            Entry entry;
            entry.day = row.at("day").get<std::uint64_t>();
            entry.instances = row.at("instances").get<std::vector<std::string>>();
            if (entry.instances.size() > max_instances || !std::ranges::all_of(entry.instances, hash_text))
                return {};
            if (!row.at("name").is_null()) {
                entry.name = model_text(row.at("name").get<std::string>(), true);
                if (entry.name.empty()) return {};
            }
            history.entries.emplace(key, std::move(entry));
        }
    } catch (const std::exception&) {
        return {};
    }
    return history;
}

void NameCache::save(const Path& file) const {
    Json rows = Json::object();
    for (const auto& [id, entry] : entries)
        rows[id] = {{"day", entry.day}, {"instances", entry.instances},
                    {"name", entry.name.empty() ? Json(nullptr) : Json(entry.name)}};
    atomic_write(file, protect(Json{{"entries", std::move(rows)}}.dump()));
}

std::vector<std::string> NameCache::update(const std::vector<Observation>& observations, std::uint64_t day) {
    std::erase_if(entries, [day](const auto& pair) {
        return pair.second.day > day || day - pair.second.day > history_days;
    });
    // Invalidate every duplicate before looking up any name in the snapshot.
    std::set<std::string> seen;
    for (const auto& item : observations)
        if (!item.serial_hash.empty() && !seen.insert(item.serial_hash).second)
            entries[item.serial_hash] = {{}, {}, day};

    std::vector<std::string> result;
    for (const auto& item : observations) {
        result.push_back(item.model);
        if (item.serial_hash.empty()) continue;
        auto it = entries.find(item.serial_hash);
        if (it == entries.end()) {
            if (item.unique && !item.model.empty())
                entries.emplace(item.serial_hash, Entry{item.model, {item.instance_hash}, day});
            continue;
        }
        auto& entry = it->second;
        auto& instances = entry.instances;
        const bool known = std::ranges::find(instances, item.instance_hash) != instances.end();
        if (!item.unique && !(item.exported && known)) continue;
        entry.day = day;
        if (!item.model.empty() && lower(item.model) != lower(entry.name)) entry.name.clear();
        if (entry.name.empty()) continue;
        if (item.unique && !known && instances.size() < max_instances) instances.push_back(item.instance_hash);
        if (item.model.empty()) result.back() = entry.name;
    }
    while (entries.size() > max_names) {
        auto oldest = std::ranges::min_element(entries, {}, [](const auto& item) { return item.second.day; });
        entries.erase(oldest);
    }
    return result;
}

std::vector<std::string> names(const std::vector<Source>& devices) {
    std::vector<Observation> rows;
    for (const auto& item : devices) {
        try {
            rows.push_back(observe(item));
        } catch (const std::exception&) {
            rows.emplace_back();
        }
    }
    static std::mutex mutex;
    std::scoped_lock guard(mutex);
    static const Path file = app_root() / "device-names.dat";
    static NameCache history = NameCache::load(file);
    const auto before = history;
    auto day = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());
    auto result = history.update(rows, day.time_since_epoch().count());
    if (before != history) {
        try {
            history.save(file);
        } catch (const std::exception&) {
            // Optional metadata still works in memory on a read-only profile.
        }
    }
    return result;
}
}

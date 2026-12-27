#include "usb.hpp"
#include "devices.hpp"
#include <algorithm>
#include <charconv>
#include <cctype>
#include <regex>

namespace ubl {
namespace {
using namespace usb;

std::string_view trim(std::string_view s) {
    constexpr auto ws = " \r\n\t";
    const auto begin = s.find_first_not_of(ws);
    if (begin == s.npos) return {};
    return s.substr(begin, s.find_last_not_of(ws) - begin + 1);
}

std::string lower(std::string_view s) {
    std::string result(s);
    for (char& c : result) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    }
    return result;
}

std::string_view next_line(std::string_view& rest) {
    auto end = rest.find('\n');
    const auto line = trim(rest.substr(0, end));
    rest.remove_prefix(end == rest.npos ? rest.size() : end + 1);
    return line;
}

bool is_bus(std::string_view text) {
    static const std::regex pattern(R"([0-9]+-[0-9]+(?:\.[0-9]+)*)");
    return !text.empty() && text.size() <= 255 && std::regex_match(text.begin(), text.end(), pattern);
}

bool is_model(std::string_view text) {
    if (text.size() != 9 || text[4] != ':') return false;
    for (size_t i = 0; i < text.size(); ++i) {
        if (i != 4 && !std::isxdigit(static_cast<unsigned char>(text[i]))) return false;
    }
    return true;
}

bool parse_product(std::string_view text, Export& device) {
    // Product descriptions can contain both colons and parentheses.
    if (text.size() < 13 || !text.ends_with(')') || text[text.size()-11] != '(') return false;
    const auto id = text.substr(text.size()-10, 9);
    auto label = trim(text.substr(0, text.size()-11));
    if (label.empty() || !is_model(id)) return false;
    device.model = lower(id);
    device.name = safe_remote_name(std::string(label), device.model);
    return true;
}

[[noreturn]] void bad_listing() {
    throw std::runtime_error("无法识别 USB/IP 已挂载端口输出，连接状态待确认");
}

int parse_positive(std::string_view text, int limit) {
    int n{};
    if (text.empty()) bad_listing();
    auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
    if (ec != std::errc{} || end != text.data()+text.size() || n < 1 || n > limit) bad_listing();
    return n;
}

struct PortBlock {
    int port = 0;
    std::string host;
    Export product;

    void source(std::string_view uri) {
        const auto slash = uri.find('/');
        const auto colon = uri.rfind(':', slash);
        if (!host.empty() || colon == uri.npos || slash == uri.npos) bad_listing();
        parse_positive(uri.substr(colon+1, slash-colon-1), 65535);
        auto node = uri.substr(0, colon);
        if (node.starts_with('[') && node.ends_with(']')) node = node.substr(1, node.size()-2);
        validate_host(node);
        host = node;
        product.bus = uri.substr(slash+1);
        validate_bus(product.bus);
    }
    void append_to(Json& rows) const {
        if (!port) return;
        if (host.empty() || product.model.empty()) bad_listing();
        Json result = product.display(true);
        result["host"] = host;
        result["port"] = port;
        result["enumeration"] = {{"state","unknown"}};
        rows.push_back(std::move(result));
    }
};
}

Json usb_parse_mounts(const std::string& content) {
    std::string_view text(content);
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    auto rows = Json::array();
    std::set<int> ports;
    PortBlock block;
    constexpr std::string_view uri = "usbip://";
    while (!text.empty()) {
        auto line = next_line(text);
        if (line.empty()) continue;
        auto folded = lower(line);
        if (folded.starts_with("port ") || folded.starts_with("port\t")) {
            block.append_to(rows);
            block = {};
            const auto colon = folded.find(':');
            if (colon == folded.npos || !trim(std::string_view(folded).substr(colon+1)).starts_with("device in use at"))
                bad_listing();
            block.port = parse_positive(trim(line.substr(4, colon-4)), 255);
            if (!ports.insert(block.port).second) bad_listing();
        } else if (!block.port) {
            if (line != "Imported USB devices" && line.find_first_not_of('=') != line.npos) bad_listing();
        } else if (line.starts_with("->")) {
            auto source = trim(line.substr(2));
            if (source.starts_with(uri)) block.source(source.substr(uri.size()));
        } else if (block.product.model.empty()) {
            parse_product(line, block.product);
        }
    }
    block.append_to(rows);
    return rows;
}

namespace usb {
void validate_host(std::string_view host) {
    if (host.empty() || host.size() > 253 || !std::isalnum(static_cast<unsigned char>(host.front())) ||
        host.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.:-") != host.npos)
        throw std::runtime_error("远程电脑地址无效");
}

void validate_bus(std::string_view bus) {
    if (!is_bus(bus)) throw std::runtime_error("无效的 USB 设备编号");
}

Json Export::display(bool attached) const {
    return {{"busId",bus}, {"name",name}, {"vidPid",model}, {"detail",classify(name, model)},
            {"friendlyName",false}, {"attached",attached}, {"shared",true}};
}

std::vector<Export> exports(std::string_view text) {
    std::vector<Export> records;
    while (!text.empty()) {
        auto line = next_line(text);
        auto colon = line.find(':');
        if (colon == line.npos) continue;
        auto bus = trim(line.substr(0, colon));
        if (!is_bus(bus)) continue;
        Export item;
        if (!parse_product(trim(line.substr(colon+1)), item)) continue;
        item.bus = bus;
        auto tail = text;
        auto path = next_line(tail);
        if (path.starts_with(':')) item.path = trim(path.substr(1));
        records.push_back(std::move(item));
    }
    return records;
}

void Selection::validate() const {
    validate_host(host);
    validate_bus(bus);
    if (!is_model(model)) throw std::runtime_error("所选 USB 缺少有效型号标识，请刷新后重新选择");
}

Selection Selection::mounted(const Json& target) {
    const auto& port = target.at("port");
    if (!port.is_number_integer() || port < 1 || port > 255)
        throw std::runtime_error("USB 挂载端口无效，请刷新后重试");
    Selection result{target.at("host").get<std::string>(), target.at("busId").get<std::string>(),
                     target.at("vidPid").get<std::string>(), port.get<int>()};
    result.validate();
    return result;
}

bool Selection::same_device(const Json& row) const {
    return row.at("busId") == bus && lower(row.at("host").get_ref<const std::string&>()) == lower(host)
        && lower(row.at("vidPid").get_ref<const std::string&>()) == lower(model);
}

bool Selection::matches(const Json& row) const {
    return same_device(row) && (!port || row.at("port") == port);
}

std::vector<Selection> selections(const Json& args) {
    const auto& host = args.at("host").get_ref<const std::string&>();
    const auto& models = args.at("expectedVidPids");
    const auto ids = args.at("busIds").get<Args>();
    if (ids.empty()) throw std::runtime_error("请先选择远程 USB 设备");
    std::set<std::string> seen;
    std::vector<Selection> result;
    for (const auto& bus : ids) {
        if (!seen.insert(bus).second) continue;
        Selection item{host, bus, lower(models.value(bus, ""))};
        item.validate();
        result.push_back(std::move(item));
    }
    return result;
}

Grants bindings(const std::string& state) {
    static const std::regex guid(R"([0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12})");
    Grants result;
    auto snapshot = Json::parse(state, nullptr, false);
    if (!snapshot.contains("Devices") || !snapshot["Devices"].is_array())
        throw std::runtime_error("无法读取 USB 共享授权，请检查 usbipd-win");
    for (const auto& device : snapshot["Devices"]) {
        if (!device.contains("InstanceId") || !device["InstanceId"].is_string() ||
            !device.contains("Description") || !device["Description"].is_string())
            throw std::runtime_error("USB 共享授权记录不完整");
        if (device.contains("PersistedGuid") && !device["PersistedGuid"].is_null()) {
            auto id = device["PersistedGuid"].get<std::string>();
            if (id.starts_with('{') && id.ends_with('}')) id = id.substr(1, id.size()-2);
            if (!std::regex_match(id, guid)) throw std::runtime_error("USB 共享授权标识无效，无法安全停止共享");
            result.insert(lower(id));
        } else if (device.contains("ClientIPAddress") && !device["ClientIPAddress"].is_null()) {
            throw std::runtime_error("发现使用中但缺少共享授权标识的 USB，请更新 usbipd-win 后重试");
        }
    }
    return result;
}
}
}

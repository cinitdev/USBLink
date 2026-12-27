#pragma once
#include "devices.hpp"
#include <cfgmgr32.h>
#include <functional>
#include <map>
#include <span>

namespace ubl::device {
std::string lower(std::string value);
std::string trim(std::string_view value);
std::string instance_of(DEVINST node);
bool safe_versions(std::string_view client, std::string_view driver);
std::string driver_ver(std::string_view inf);

// No serial, model or VID/PID is sufficient to decide if the source is local.
using ResolveNode = std::function<std::optional<DEVINST>(const std::string&)>;
using AncestryStep = std::function<std::pair<DEVINST, std::string>(DEVINST)>;
bool physical_tree(DEVINST node, DEVINST root, const AncestryStep& step);
struct Source {
    DEVINST node;
    std::string bus, id, description, product;
    bool exported, attached, shared;
};
std::vector<Source> physical_sources(const std::string& state, const ResolveNode& resolve);
void check_targets(const std::vector<Source>& devices, const std::vector<std::string>& ids);
Json display(const Source&, const std::string& model);

struct Observation {
    std::string serial_hash, instance_hash, model;
    bool unique, exported;
};
std::string model_text(std::string_view value, bool explicit_model);
bool same_interface(std::string id, std::string hardware);
Observation observe_id(const Source& source);
class NameCache {
public:
    static NameCache load(const Path& file);
    void save(const Path& file) const;
    std::vector<std::string> update(const std::vector<Observation>& observations, std::uint64_t day);
    bool operator==(const NameCache&) const = default;
    size_t size() const { return entries.size(); }

private:
    struct Entry {
        std::string name;  // Empty means that this serial is ambiguous.
        std::vector<std::string> instances;
        std::uint64_t day;
        bool operator==(const Entry&) const = default;
    };
    std::map<std::string, Entry> entries;
};
std::vector<std::string> names(const std::vector<Source>& devices);

struct Node {
    ULONG port;
    std::string id;
    ULONG flags, problem;
    bool repairable() const;
};
using Connection = std::optional<LONG>;
Connection port_response(ULONG index, std::span<const std::byte> data);
Json enumeration(const std::vector<Node>& nodes, ULONG port, const std::string& product,
                 const std::function<Connection()>& status);
bool recovered(const std::vector<Node>& nodes, ULONG port, const Json& mounts, Connection status);
void check_idle(const std::vector<Node>& nodes, const Json& mounts);
void check_single(const Json& mounts, const Json& target);
}

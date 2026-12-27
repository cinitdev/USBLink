#pragma once

#include "core.hpp"
#include <functional>

namespace ubl {
std::string occupancy_problem(const std::string& host);
void prepare_network_files();

namespace net {
// Only binary authentication tokens leave the pairing store. Never put a
// secret into an exception, process command line, environment or status log.
struct Keys {
    std::string presence;
    std::string metadata;
};
struct Profile {
    std::string name, secret, relay;
    static Profile create();
    static Profile parse(const std::string& text);
    static Profile decode(const std::string& code);
    std::string serialize() const;
    std::string encode() const;
    Keys tokens() const;
};
struct Identity {
    std::string public_der;
    std::string private_key;
    static Identity restore(std::string secret);
    static Identity generate();
    std::string sign(const std::string& text) const;
    std::string fingerprint() const;
    std::pair<std::string, std::string> proof(
        const std::string& challenge, const std::string& ports, const std::string& name,
        const std::string& desktop, const std::string& phone, int phase) const;
};
const Identity& identity();
std::string encode64(std::string_view data);
std::string nonce();
std::string mac(const std::string& key, const std::string& domain,
                const std::string& challenge, const std::string& data = {});
bool matches(const std::string& expected, const std::string& supplied);
std::string computer_name();
std::string observation_reply(const std::string& key, char kind, const std::string& challenge,
    const std::string& ports, const std::string& tag, int phase, const std::function<char()>& observe);
bool alias(const std::string& ip);
void stage_component(const Path& target, std::string_view embedded);
Json validate_snapshot(std::string_view line);
std::optional<Keys> current_keys();
void stop_presence();
Json inspect(const std::string& host, const Keys& keys);
std::string occupied(const Json& occupancy, const std::string& fingerprint);
Json summarize(int phase, bool transport);
Json parse_share(const std::string& payload);
Json parse_export(const std::string& payload);
void apply_names(Json& devices, const Json& names);
}
}

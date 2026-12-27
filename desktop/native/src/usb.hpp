#pragma once
#include "core.hpp"
#include <functional>
#include <set>

namespace ubl {
// An unrecognized port listing throws. An empty array confirms an empty driver.
Json usb_parse_mounts(const std::string& content);

namespace usb {
using Millis = std::chrono::milliseconds;
using Clock = std::chrono::steady_clock;
using Args = std::vector<std::string>;
using Grants = std::set<std::string>;

struct Export {
    std::string bus, model, name, path;
    Json display(bool attached) const;
};

struct Selection {
    std::string host, bus, model;
    int port = 0; // Unassigned for a new import.
    void validate() const;
    bool same_device(const Json& row) const;
    bool matches(const Json& row) const;
    static Selection mounted(const Json& target);
};

void validate_bus(std::string_view bus);
void validate_host(std::string_view host);
std::vector<Export> exports(std::string_view text);
std::vector<Selection> selections(const Json& args);
Grants bindings(const std::string& state);
void revoke(const Grants& targets, const std::function<Grants()>& read,
            const std::function<void(const std::string&)>& unbind);

// Device reads are deliberately distinct from commands that change the
// driver. A polling function never receives a way to reissue an import.
struct Reports {
    std::function<Json(Millis)> ports;
    std::function<std::string(Millis)> list;
    std::function<Json()> phone;
    std::function<void()> check_session;
    std::function<Clock::time_point()> now = Clock::now;
    std::function<void(Millis)> pause;
};
using Submit = std::function<std::string(const Args&)>;
Json connect_selected(const std::vector<Selection>& devices, const Reports& reports,
                      const std::function<void()>& confirm_peer, const Submit& submit);
Json disconnect(const std::optional<Selection>& device, const Reports& reports, const Submit& submit);

class Session {
public:
    Json status() const;
    void ensure_ready() const;
    bool begin(bool closing);
    void complete(bool closing, const std::string& error);
private:
    mutable std::mutex mutex_;
    std::string phase_ = "pending";
    std::string problem_;
};
}
}

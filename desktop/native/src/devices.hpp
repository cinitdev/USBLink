#pragma once
#include "core.hpp"

namespace ubl {
// USB device names and physical origin belong to the source computer.
std::string classify(const std::string& name, const std::string& vid_pid);
std::string safe_remote_name(const std::string& name, const std::string& vid_pid);
void ensure_local_share_targets(const Path& usbipd, const std::vector<std::string>& bus_ids);
Json usb_environment();
Json usbip_safety(const std::optional<Path>& client);
void require_safe_usbip(const Path& client);

// A PnP observation supplements an import, but never hides it from disconnect.
void annotate_ports(Json& mounts);
Json idle_failure();
void repair_usb_port(const Json& target);
void repair_elevated(const Json& task);
}

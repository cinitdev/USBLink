#include "network.hpp"
#include <iphlpapi.h>
#include <algorithm>
#include <array>
#include <future>
#include <thread>
#include <utility>

namespace ubl::net {
namespace {
using Steady = std::chrono::steady_clock;
constexpr unsigned short presence_port = 3241;
constexpr unsigned short usb_port = 43240;
constexpr uint32_t metadata_max = 65536;

struct Socket {
    SOCKET value;
    explicit Socket(SOCKET raw) : value(raw) {
        if (raw == INVALID_SOCKET) throw std::runtime_error("无法创建会话连接");
    }
    Socket(Socket&& other) noexcept : value(std::exchange(other.value, INVALID_SOCKET)) {}
    ~Socket() { if (value != INVALID_SOCKET) closesocket(value); }
    void configure() const {
        u_long nonblocking = 1;
        BOOL enabled = TRUE;
        if (ioctlsocket(value, FIONBIO, &nonblocking) ||
            setsockopt(value, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&enabled), sizeof(enabled)))
            throw std::runtime_error("无法配置会话超时");
    }
    bool ready(bool writing, Steady::time_point end) const {
        auto us = std::chrono::duration_cast<std::chrono::microseconds>(end - Steady::now()).count();
        if (us <= 0) return false;
        timeval timeout{static_cast<long>(us / 1000000), static_cast<long>(us % 1000000)};
        fd_set fds{}, errors{};
        FD_SET(value, &fds);
        FD_SET(value, &errors);
        int rc = select(0, writing ? nullptr : &fds, writing ? &fds : nullptr, &errors, &timeout);
        return rc > 0 && FD_ISSET(value, &fds) && !FD_ISSET(value, &errors);
    }
    std::string read(size_t size, std::chrono::milliseconds timeout = 2s) const {
        auto end = Steady::now() + timeout;
        std::string result(size, '\0');
        for (size_t used = 0; used < size;) {
            if (!ready(false, end)) throw std::runtime_error("读取会话超时");
            int n = recv(value, result.data() + used, static_cast<int>(size - used), 0);
            if (n <= 0) throw std::runtime_error("会话已断开");
            used += n;
        }
        return result;
    }
    std::string frame(uint32_t max, std::chrono::milliseconds timeout = 2s) const {
        auto bytes = read(4, timeout);
        uint32_t length;
        memcpy(&length, bytes.data(), 4);
        length = ntohl(length);
        if (!length || length > max) throw std::runtime_error("会话数据长度无效");
        return read(length, timeout);
    }
    void write(std::string_view bytes) const {
        auto end = Steady::now() + 2s;
        while (!bytes.empty()) {
            if (!ready(true, end)) throw std::runtime_error("发送会话数据超时");
            int n = send(value, bytes.data(), static_cast<int>(bytes.size()), 0);
            if (n <= 0) throw std::runtime_error("发送会话数据失败");
            bytes.remove_prefix(n);
        }
    }
    sockaddr_in address(bool remote) const {
        sockaddr_in a{};
        int length = sizeof(a);
        auto* p = reinterpret_cast<sockaddr*>(&a);
        int rc = remote ? getpeername(value, p, &length) : getsockname(value, p, &length);
        if (rc || a.sin_family != AF_INET) throw std::runtime_error("无法核对会话地址");
        return a;
    }
};

Socket dial(const std::string& ip, unsigned short port) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if (!alias(ip) || InetPtonA(AF_INET, ip.c_str(), &address.sin_addr) != 1)
        throw std::runtime_error("设备地址无效");
    Socket s(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    s.configure();
    if (connect(s.value, reinterpret_cast<const sockaddr*>(&address), sizeof(address))) {
        int err = 0, len = sizeof(err);
        if (WSAGetLastError() != WSAEWOULDBLOCK || !s.ready(true, Steady::now() + 900ms) ||
            getsockopt(s.value, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len) != 0 || err != 0)
            throw std::runtime_error("无法连接设备会话");
    }
    return s;
}

std::string packet(const std::string& data) {
    const auto n = htonl(static_cast<u_long>(data.size()));
    return std::string(reinterpret_cast<const char*>(&n), sizeof(n)) + data;
}

// The channel is restricted to locally mapped, authenticated peers. The
// nonce and per-message domain bind each response to this exact request.
std::string request(const Socket& s, const std::string& key, char kind) {
    const std::string domain = kind == '3' ? "USBLink presence" :
                               kind == '4' ? "USBLink USB export" : "USBLink sharing info";
    auto challenge = nonce();
    s.write(std::string("USBLINK") + kind + challenge + mac(key, domain + " request v1", challenge));
    auto payload = kind == '3' ? s.read(1) : s.frame(2048, kind == '8' ? 4s : 2s);
    if (!matches(mac(key, domain + " response v1", challenge, payload), s.read(32)))
        throw std::runtime_error("会话响应未通过认证");
    return payload;
}

std::string request(const std::string& ip, const std::string& key, char kind) {
    return request(dial(ip, presence_port), key, kind);
}

bool transport_ready(const std::string& ip, int phase) {
    if (phase != 1 && phase != 5 && phase != 9) return false;
    try {
        auto s = dial(ip, phase == 5 ? 3242 : usb_port);
        if (phase == 5) return true;
        // A bridge listener can accept while USB/IP is unavailable. Use
        // read-only OP_REQ_DEVLIST, never an import, to verify the exporter.
        s.write(std::string_view("\x01\x11\x80\x05\0\0\0\0", 8));
        return s.read(8, 3s) == std::string_view("\x01\x11\0\x05\0\0\0\0", 8);
    } catch (const std::exception&) {
        return false;
    }
}

int desktop_phase() {
    auto state = session_status().value("phase", "pending");
    if (state == "ready") return 1;
    if (state == "closing" || state == "closed") return 2;
    return state == "failed" ? 3 : 0;
}

// A phone may ask whether its exact USB/IP TCP session still exists. Use
// the address pair from the control connection and the authenticated ports.
char transport_state(const Socket& sock, const std::string& ports) {
    auto local = sock.address(false), remote = sock.address(true);
    uint16_t src, dst;
    memcpy(&src, ports.data(), 2);
    memcpy(&dst, ports.data() + 2, 2);
    if (!src || ntohs(dst) != 3240) return 0;
    const auto remote_octets = remote.sin_addr.S_un.S_un_b;
    if (remote_octets.s_b1 == 127 && remote_octets.s_b2 >= 32 && remote_octets.s_b2 <= 223)
        dst = htons(usb_port);
    DWORD bytes = 0;
    if (GetTcpTable(nullptr, &bytes, FALSE) != ERROR_INSUFFICIENT_BUFFER) return 0;
    for (int attempt = 0; attempt < 3; ++attempt) {
        constexpr auto offset = offsetof(MIB_TCPTABLE, table);
        if (bytes < offset || bytes > 4 * 1024 * 1024) return 0;
        std::vector<DWORD> buffer((bytes + sizeof(DWORD) - 1) / sizeof(DWORD));
        auto* table = reinterpret_cast<MIB_TCPTABLE*>(buffer.data());
        DWORD rc = GetTcpTable(table, &bytes, FALSE);
        if (rc == ERROR_INSUFFICIENT_BUFFER) continue;
        if (rc != NO_ERROR || bytes < offset || bytes > buffer.size() * sizeof(DWORD) ||
            table->dwNumEntries > (bytes - offset) / sizeof(MIB_TCPROW)) return 0;
        char result = 2;
        for (DWORD i = 0; i < table->dwNumEntries; ++i) {
            const auto& row = table->table[i];
            if (row.dwLocalAddr != local.sin_addr.s_addr || row.dwRemoteAddr != remote.sin_addr.s_addr ||
                LOWORD(row.dwLocalPort) != src || LOWORD(row.dwRemotePort) != dst) continue;
            if (row.dwState >= MIB_TCP_STATE_SYN_SENT && row.dwState <= MIB_TCP_STATE_ESTAB) return 1;
            if (!row.dwState || row.dwState == MIB_TCP_STATE_LISTEN || row.dwState > MIB_TCP_STATE_DELETE_TCB)
                result = 0;
        }
        return result;
    }
    return 0;
}

void send_identity(const Socket& s, const std::string& challenge, const std::string& ports) {
    const auto& key = identity();
    char ip[INET_ADDRSTRLEN]{};
    auto remote = s.address(true);
    if (!InetNtopA(AF_INET, &remote.sin_addr, ip, sizeof(ip)) || !alias(ip)) return;
    const auto self = local_ip();
    if (self.empty()) return;
    auto [payload, sig] = key.proof(challenge, ports, computer_name(), self, ip, desktop_phase());
    auto size = htons(static_cast<u_short>(sig.size()));
    s.write(packet(payload) + std::string(reinterpret_cast<const char*>(&size), sizeof(size)) + sig);
}

void send_names(const Socket& s) {
    static std::mutex enumerate;
    std::unique_lock lock(enumerate, std::try_to_lock);
    auto names = Json::array();
    if (lock && desktop_phase() == 1) {
        for (auto& d : local_devices()) {
            if (d["shared"] == true) names.push_back(Json{
                {"bus_id",d.at("busId")},{"vid_pid",d.at("vidPid")},{"name",d.at("name")}});
        }
    }
    auto payload = names.dump();
    if (payload.size() <= metadata_max) s.write(packet(payload));
}

void serve(const Socket& s) {
    s.configure();
    auto magic = s.read(8);
    if (!magic.starts_with("USBLINK")) return;
    auto keys = current_keys();
    if (!keys) return;
    const auto kind = magic.back();
    if (kind == '2') {
        if (matches(keys->metadata, s.read(32))) send_names(s);
        return;
    }
    if (kind != '3' && kind != '5' && kind != '6' && kind != '7') return;
    auto challenge = s.read(16);
    auto ports = kind == '6' || kind == '7' ? s.read(4) : std::string();
    auto tag = s.read(32);
    if (kind == '7') {
        if (!matches(mac(keys->presence, "USBLink computer request v1", challenge, ports), tag)) return;
        send_identity(s, challenge, ports);
        return;
    }
    s.write(observation_reply(keys->presence, kind, challenge, ports, tag, desktop_phase(),
                              [&] { return transport_state(s, ports); }));
}

std::mutex listener_mutex;
std::jthread listener;
void accept_sessions(std::stop_token stop, Socket server) {
    std::vector<std::future<void>> tasks;
    while (!stop.stop_requested()) {
        if (!server.ready(false, Steady::now() + 250ms)) continue;
        auto raw = accept(server.value, nullptr, nullptr);
        if (raw == INVALID_SOCKET) continue;
        Socket connection(raw);
        std::erase_if(tasks, [](auto& task) { return task.wait_for(0ms) == std::future_status::ready; });
        if (tasks.size() >= 16) continue;
        try {
            tasks.push_back(std::async(std::launch::async, [s = std::move(connection)] { serve(s); }));
        } catch (const std::system_error&) {
            // A saturated machine may reject a worker. Drop only this request.
        }
    }
}
}

void stop_presence() {
    std::lock_guard lock(listener_mutex);
    if (listener.joinable()) {
        listener.request_stop();
        listener.join();
    }
}

std::string observation_reply(const std::string& key, char kind, const std::string& challenge,
    const std::string& ports, const std::string& tag, int phase, const std::function<char()>& observe) {
    if ((kind != '3' && kind != '5' && kind != '6') || ports.size() != (kind == '6' ? 4u : 0u))
        return {};
    const std::string domain = kind == '3' ? "USBLink presence" :
                               kind == '5' ? "USBLink desktop owner" : "USBLink desktop transport";
    if (!matches(mac(key, domain + " request v1", challenge, ports), tag)) return {};
    static const auto instance = nonce();
    std::string payload;
    if (kind != '3') payload = instance;
    payload += static_cast<char>(phase);
    if (kind == '6') payload += observe();
    return payload + mac(key, domain + " response v1", challenge, ports + payload);
}

Json inspect(const std::string& host, const Keys& keys) {
    int phase;
    try {
        phase = static_cast<unsigned char>(request(host, keys.presence, '3').front());
    } catch (const std::exception&) {
        return summarize(-1, false);
    }
    auto report = summarize(phase, transport_ready(host, phase));
    if (report["os"] != "android") return report;
    try {
        auto info = parse_share(request(host, keys.presence, '8'));
        if (report["usbReady"] == false && info["preparation"].is_string() &&
            (info["sharingState"] == "waiting_system" || info["sharingState"] == "starting"))
            report["problem"] = info["preparation"];
        auto deny = [&](const char* reason) { report["usbReady"] = false; report["problem"] = reason; };
        if (info["pathAllowed"] == false) deny("手机仅允许局域网共享，当前未确认局域网直连");
        else if (info["access"] == "pending") deny("请在手机连接页的电脑访问管理中批准这台电脑");
        else if (info["access"] == "blocked") deny("这台电脑已被手机禁止访问");
        else if (info["access"] == "unverified") deny("手机无法验证本机身份，请检查连接");
        if (info["enabled"] == false || info["remainingMs"] == 0) deny("手机共享已结束");
        report["sharingInfo"] = std::move(info);
    } catch (const std::exception&) {
        // Older modules lack the optional details. Never infer a grant,
        // device name or ownership from absence; the phone enforces access.
    }
    return report;
}
}

namespace ubl {
void start_presence() {
    using namespace net;
    std::lock_guard lock(listener_mutex);
    if (listener.joinable()) return;
    Socket server(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(presence_port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    BOOL exclusive = TRUE;
    u_long nonblocking = 1;
    if (setsockopt(server.value, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive))
        || bind(server.value, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) ||
        listen(server.value, SOMAXCONN) || ioctlsocket(server.value, FIONBIO, &nonblocking))
        throw std::runtime_error("无法启动 USBLink 会话服务，请检查本机 TCP 3241 端口");
    listener = std::jthread(accept_sessions, std::move(server));
}

std::string occupancy_problem(const std::string& host) {
    try {
        auto keys = net::current_keys();
        if (!keys) return {};
        auto info = net::parse_share(net::request(host, keys->presence, '8'));
        return net::occupied(info["occupancy"], computer_identity());
    } catch (const std::exception&) {
        return {};
    }
}

Json usb_export(const std::string& host) {
    auto keys = net::current_keys();
    if (!keys) throw std::runtime_error("没有可用的配对认证");
    try {
        return net::parse_export(net::request(host, keys->presence, '4'));
    } catch (const std::exception&) {
        throw std::runtime_error("手机 USB 共享信息未通过实时认证，请检查手机共享开关并刷新");
    }
}

void enrich_remote(const std::string& host, Json& devices) {
    try {
        auto keys = net::current_keys();
        if (!keys) return;
        auto s = net::dial(host, net::presence_port);
        s.write("USBLINK2" + keys->metadata);
        auto response = Json::parse(s.frame(net::metadata_max), nullptr, false);
        net::apply_names(devices, response);
    } catch (const std::exception&) {
        // Keep the USB/IP list intact if optional source metadata is unavailable.
    }
}
}

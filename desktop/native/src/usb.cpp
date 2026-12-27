#include "usb.hpp"
#include "devices.hpp"
#include "network.hpp"
#include <algorithm>
#include <thread>

namespace ubl {
namespace {
using namespace usb;
using std::runtime_error;
using std::string;
using std::to_string;

constexpr auto phone_kind = "android-adb-experimental";
Session session;

Path client() {
    auto tool = find_tool("usbip.exe");
    if (!tool) throw runtime_error("未安装 usbip-win2，请先在设置中安装");
    return *tool;
}

Path server() {
    auto tool = find_tool("usbipd.exe");
    if (!tool) throw runtime_error("未安装 usbipd-win，请先在设置中安装");
    return *tool;
}

Json mounts(const Path& tool, Millis timeout = 30s) {
    auto rows = usb_parse_mounts(run(tool, {"port"}, timeout).checked());
    if (!rows.empty()) annotate_ports(rows);
    return rows;
}

Reports observations(const Path& tool) {
    Reports r;
    r.ports = [tool](Millis budget) { return mounts(tool, budget); };
    r.pause = [](Millis wait) { std::this_thread::sleep_for(wait); };
    r.check_session = [] { session.ensure_ready(); };
    return r;
}

string list_exports(const Path& tool, const string& host, Millis timeout = 30s) {
    return run(tool, {"--tcp-port","43240","list","-r",host}, timeout).checked();
}

Json list_remote(const string& host) {
    validate_host(host);
    const bool android = require_peer(host, false).at("usbKind") == phone_kind;
    const auto tool = client();
    string listing;
    try {
        listing = list_exports(tool, host);
    } catch (const std::exception& e) {
        throw runtime_error("无法访问 " + host + " 的 USB 共享服务，请确认对方仍在共享设备。" + e.what());
    }
    auto proof = android ? usb_export(host) : Json{};
    auto rows = Json::array();
    std::set<string> seen;
    for (const auto& item : exports(listing)) {
        if (android && (proof.at("bus_id") != item.bus ||
            _stricmp(proof.at("vid_pid").get_ref<const string&>().c_str(), item.model.c_str()) != 0)) continue;
        if (!seen.insert(item.bus).second) continue;
        auto row = item.display(false);
        if (android) {
            row["name"] = proof.at("name");
            row["detail"] = "手机 · USB ADB";
            row["friendlyName"] = true;
        }
        rows.push_back(std::move(row));
    }
    if (!android) enrich_remote(host, rows);
    return rows;
}

Json import_devices(const Json& args) {
    const auto devices = selections(args);
    const auto& host = devices.front().host;
    const auto tool = client();
    require_safe_usbip(tool);
    const auto kind = require_peer(host, true).at("usbKind");
    Reports reports = observations(tool);
    reports.list = [&](Millis budget) { return list_exports(tool, host, budget); };
    if (kind == phone_kind) reports.phone = [&] { return usb_export(host); };
    return connect_selected(devices, reports, [&] {
        if (require_peer(host, true).at("usbKind") != kind)
            throw runtime_error("设备共享方式已变化，请刷新连接列表");
    }, [&](const Args& command) {
        try {
            return run(tool, command).checked();
        } catch (const std::exception&) {
            // Ownership can change after preflight. This check is read-only.
            if (kind == phone_kind) {
                const auto reason = occupancy_problem(host);
                if (!reason.empty()) throw runtime_error(reason);
            }
            throw;
        }
    });
}

Json release_devices(const Path& tool, const std::optional<Selection>& selection) {
    if (!selection && mounts(tool, 5s).empty()) return Json::array();
    require_safe_usbip(tool);
    return disconnect(selection, observations(tool), [&](const Args& args) {
        return run(tool, args).checked();
    });
}

// Collect failures so a stalled driver never prevents revoking a local grant.
class Cleanup {
    string errors_;
public:
    template<class Action> void attempt(const string& name, Action action) {
        try {
            action();
        } catch (const std::exception& e) {
            if (!errors_.empty()) errors_ += "，";
            errors_ += name + "失败，" + e.what();
        }
    }
    void check() const { if (!errors_.empty()) throw runtime_error(errors_); }
};

Grants shared_guids(const Path& tool, Millis timeout = 30s) {
    return bindings(run(tool, {"state"}, timeout).checked());
}

void clear_usb() {
    Cleanup cleanup;
    cleanup.attempt("停止旧连接任务", [] {
        if (auto tool = find_tool("usbip.exe")) run(*tool, {"attach","--stop-all"}).checked();
    });
    cleanup.attempt("断开接收端 USB", [] {
        if (auto tool = find_tool("usbip.exe")) release_devices(*tool, std::nullopt);
    });
    cleanup.attempt("撤销本机 USB 共享授权", [] {
        auto tool = find_tool("usbipd.exe");
        if (!tool) return;
        const auto guids = shared_guids(*tool);
        if (guids.empty()) return;
        elevate({{"kind","usb_revoke"}, {"guids",guids}});
        if (!shared_guids(*tool).empty()) throw runtime_error("仍有 USB 共享授权，请重试");
    });
    cleanup.check();
}

bool server_listening() {
    SOCKET socket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket == INVALID_SOCKET) return false;
    sockaddr_in target{};
    target.sin_family = AF_INET;
    target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    target.sin_port = htons(3240);
    u_long mode = 1;
    bool ok = false;
    if (ioctlsocket(socket, FIONBIO, &mode) == 0) {
        ok = ::connect(socket, reinterpret_cast<const sockaddr*>(&target), sizeof(target)) == 0;
        if (!ok && WSAGetLastError() == WSAEWOULDBLOCK) {
            WSAPOLLFD item{socket, POLLWRNORM, 0};
            int err = -1, len = sizeof(err);
            ok = WSAPoll(&item, 1, 900) == 1 && (item.revents & POLLWRNORM) &&
                 getsockopt(socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len) == 0 && !err;
        }
    }
    closesocket(socket);
    return ok;
}

void require_server() {
    const auto until = Clock::now()+3s;
    do {
        if (server_listening()) return;
        std::this_thread::sleep_for(100ms);
    } while (Clock::now()<until);
    throw runtime_error("usbipd-win 后台服务没有监听 TCP 3240，请点击“修复共享”并允许管理员授权");
}

void start_server(const Json& task) {
    if (!net::alias(task.at("meshIp").get<string>())) throw runtime_error("本地转发地址无效");
    struct Service {
        SC_HANDLE handle;
        ~Service() { if (handle) CloseServiceHandle(handle); }
    };
    Service manager{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)};
    if (!manager.handle) throw runtime_error("无法访问 Windows 服务管理器");
    Service daemon{OpenServiceW(manager.handle, L"usbipd", SERVICE_CHANGE_CONFIG | SERVICE_START)};
    if (!daemon.handle) throw runtime_error("未找到 usbipd-win 后台服务或无权管理");
    if (!ChangeServiceConfigW(daemon.handle, SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE,
                              nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr))
        throw runtime_error("无法设置 usbipd-win 自动启动");
    if (!StartServiceW(daemon.handle, 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING)
        throw runtime_error("无法启动 usbipd-win 后台服务，请检查组件");
}

string sharing_ip() {
    auto ip = local_ip();
    if (!net::alias(ip)) throw runtime_error("请先在“连接”页面创建或加入 USBLink 连接，等待网络就绪");
    return ip;
}

Args buses(const Json& args) {
    const auto ids = args.at("busIds").get<Args>();
    if (ids.empty()) throw runtime_error("请先选择 USB 设备");
    std::set<string> seen;
    Args result;
    for (const auto& id : ids) {
        validate_bus(id);
        if (seen.insert(id).second) result.push_back(id);
    }
    return result;
}

void share(const Json& args) {
    const auto ids = buses(args);
    const auto ip = sharing_ip();
    ensure_local_share_targets(server(), ids);
    session.ensure_ready();
    elevate({{"kind","usb_share"}, {"busIds",ids}, {"meshIp",ip}});
    const auto current = local_devices();
    for (const auto& bus : ids) {
        if (std::none_of(current.begin(), current.end(), [&](const Json& row) {
            return row.at("busId") == bus && row.at("shared") == true;
        })) throw runtime_error("usbipd-win 未确认设备 " + bus + " 已共享");
    }
    require_server();
}

bool ensure_sharing(bool repair) {
    const auto current = local_devices();
    if (std::none_of(current.begin(), current.end(), [](const Json& row) { return row.at("shared") == true; })) {
        if (repair) throw runtime_error("当前没有已共享的 USB 设备");
        return false;
    }
    const auto ip = sharing_ip();
    if (repair || !server_listening()) {
        elevate({{"kind","usb_access"}, {"meshIp",ip}});
        require_server();
    }
    return true;
}

Json environment() {
    Json result = usb_environment();
    result["easytierEmbedded"] = true;
    result["easytierVersion"] = "2.6.4";
    result["computerName"] = net::computer_name();
    try { result["computerIdentity"] = computer_identity(); }
    catch (const std::exception&) { result["computerIdentity"] = nullptr; }
    return result;
}
}

namespace usb {
void revoke(const Grants& targets, const std::function<Grants()>& read,
            const std::function<void(const string&)>& unbind) {
    // The initial list may include unplugged devices. Never use a recycled
    // bus number to revoke a persisted authorization, even during recovery.
    string detail;
    for (const auto& id : read()) {
        if (!targets.contains(id)) continue;
        try { unbind(id); }
        catch (const std::exception& e) {
            if (!detail.empty()) detail += "，";
            detail += e.what();
        }
    }
    const auto current = read();
    const auto left = std::count_if(current.begin(), current.end(), [&](const auto& id) { return targets.contains(id); });
    if (left) throw runtime_error("还有 " + to_string(left) + " 个 USB 共享授权未撤销。" + detail);
}

Json Session::status() const {
    std::scoped_lock lock(mutex_);
    return {{"phase",phase_}, {"ready",phase_=="ready"}, {"problem",problem_.empty()? Json(nullptr) : Json(problem_)}};
}
void Session::ensure_ready() const {
    std::scoped_lock lock(mutex_);
    if (phase_ != "ready") throw runtime_error(problem_.empty()? "正在清理 USB 共享和挂载，请等待完成" : problem_);
}
bool Session::begin(bool closing) {
    std::scoped_lock lock(mutex_);
    if (phase_ == "closing" || phase_ == "closed") return false;
    if (!closing && phase_ != "pending" && phase_ != "failed") return false;
    phase_ = closing ? "closing" : "starting";
    problem_.clear();
    return true;
}
void Session::complete(bool closing, const string& error) {
    std::scoped_lock lock(mutex_);
    if (phase_ != (closing ? "closing" : "starting")) return;
    if (error.empty()) {
        phase_ = closing ? "closed" : "ready";
        return;
    }
    phase_ = "failed";
    problem_ = closing ? "USB 共享或挂载未全部清除，程序暂未退出。" + error + "。请重试关闭或重新清理。"
                       : "USB 会话准备失败。" + error + "。请检查组件并允许管理员授权后重试。";
}
}

Json session_status() { return session.status(); }

void prepare_session() {
    if (!session.begin(false)) return;
    std::scoped_lock lock(operation_lock());
    if (session.status().at("phase") != "starting") return;
    try {
        Cleanup startup;
        startup.attempt("启动在线检测", start_presence);
        startup.attempt("清理上次会话", clear_usb);
        startup.check();
        finish_deferred_cleanup();
        session.complete(false, {});
    } catch (const std::exception& e) {
        session.complete(false, e.what());
    }
}

void close_session() {
    if (!session.begin(true)) {
        if (session.status().at("phase") == "closed") return;
        throw runtime_error("正在清理 USB 连接，请稍候");
    }
    std::scoped_lock lock(operation_lock());
    try {
        clear_usb();
        session.complete(true, {});
    } catch (const std::exception& e) {
        session.complete(true, e.what());
        throw runtime_error(session.status().at("problem").get<string>());
    }
}

bool usb_idle() {
    if (auto tool = find_tool("usbip.exe")) {
        if (!usb_parse_mounts(run(*tool, {"port"}, 2s).checked()).empty()) return false;
    }
    if (auto tool = find_tool("usbipd.exe")) {
        if (!shared_guids(*tool, 2s).empty()) return false;
    }
    return true;
}

void usb_elevated(const Json& task) {
    const auto kind = task.at("kind").get<string>();
    if (kind == "usb_port_repair") return repair_elevated(task);
    if (kind == "usb_access") return start_server(task);
    const auto tool = server();
    if (kind == "usb_share") {
        auto ids = buses(task);
        ensure_local_share_targets(tool, ids);
        start_server(task);
        for (const auto& id : ids) {
            ensure_local_share_targets(tool, {id});
            auto result = run(tool, {"bind","--busid",id});
            if (result.code && result.text().find("already") == string::npos) result.checked();
        }
    } else if (kind == "usb_unshare") {
        auto id = task.at("busId").get<string>();
        validate_bus(id);
        run(tool, {"unbind","--busid",id}).checked();
    } else if (kind == "usb_revoke") {
        const auto targets = task.at("guids").get<Grants>();
        revoke(targets, [&] { return shared_guids(tool); },
               [&](const string& id) { run(tool, {"unbind","--guid",id}).checked(); });
    } else {
        throw runtime_error("不支持的 USB 管理任务");
    }
}

Json usb_command(const string& command, const Json& args) {
    if (command == "get_environment_status") return environment();
    if (command == "list_local_devices") return local_devices();
    if (command == "list_remote_devices") return list_remote(args.at("host").get<string>());
    if (command == "list_attached_devices") return mounts(client());
    if (command == "check_idle_usb_ports") return idle_failure();
    if (command == "get_sharing_session") return session_status();
    if (command == "retry_sharing_cleanup") {
        prepare_session();
        return session_status();
    }
    std::unique_lock operation(operation_lock(), std::try_to_lock);
    if (!operation.owns_lock()) throw runtime_error("另一个 USB 或网络操作正在进行，请稍后重试");
    if (command == "detach_all_devices") {
        release_devices(client(), std::nullopt);
        return nullptr;
    }
    session.ensure_ready();
    if (command == "attach_devices") return import_devices(args);
    if (command == "detach_device") return release_devices(client(), Selection::mounted(args.at("target")));
    if (command == "repair_usb_port") {
        repair_usb_port(args.at("target"));
        return mounts(client());
    }
    if (command == "ensure_usb_sharing_ready") return ensure_sharing(false);
    if (command == "repair_usb_sharing") {
        ensure_sharing(true);
    } else if (command == "share_devices") {
        share(args);
    } else if (command == "unshare_device") {
        const auto id = args.at("busId").get<string>();
        validate_bus(id);
        elevate({{"kind","usb_unshare"}, {"busId",id}});
        for (const auto& row : local_devices()) {
            if (row.at("busId") == id && row.at("shared") == true)
                throw runtime_error("usbipd-win 尚未确认设备停止共享，请刷新后检查");
        }
    } else {
        throw runtime_error("未知的 USB 操作");
    }
    return nullptr;
}
}

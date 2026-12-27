#include "network.hpp"
#include "system.hpp"
#include <algorithm>
#include <array>
#include <future>
#include <memory>
#include <set>
#include <thread>
#include <utility>

namespace ubl::net {
using Clock = std::chrono::steady_clock;

std::string computer_name() {
    wchar_t buffer[MAX_COMPUTERNAME_LENGTH + 1]{};
    DWORD size = MAX_COMPUTERNAME_LENGTH + 1;
    return GetComputerNameW(buffer, &size) && size ? utf8(buffer) : "Windows";
}

bool alias(const std::string& value) {
    IN_ADDR a{};
    if (value.find('\0') != std::string::npos || InetPtonA(AF_INET, value.c_str(), &a) != 1) return false;
    const auto octet = a.S_un.S_un_b;
    return octet.s_b1 == 127 && octet.s_b2 >= 32 && octet.s_b2 <= 223;
}

Json validate_snapshot(std::string_view line) {
    auto row = Json::parse(line, nullptr, false);
    auto invalid = [] { throw std::runtime_error("内置网络状态格式错误，请重启网络"); };
    if (!row.is_object() || !row["ip"].is_string() || !alias(row["ip"]) ||
        !row["address"].is_string() || !row["lan"].is_boolean() ||
        !row["backend"].is_string() || !row["peers"].is_array()) invalid();
    std::set<std::string> seen{row.at("ip").get<std::string>()};
    for (auto& p : row["peers"]) {
        if (!p.is_object() || !p["id"].is_string() || !p["name"].is_string() ||
            !p["ip"].is_string() || !alias(p["ip"]) || !seen.emplace(p["ip"].get<std::string>()).second)
            invalid();
        if (p["path"] != "lan" && p["path"] != "internet" && p["path"] != "internet-relay")
            p["path"] = "unknown";
    }
    return row;
}

void stage_component(const Path& target, std::string_view embedded) {
    if (embedded.empty()) throw std::runtime_error("内置组网组件不完整");
    auto current = [&] {
        const auto flags = GetFileAttributesW(target.c_str());
        if (flags == INVALID_FILE_ATTRIBUTES) {
            if (GetLastError() == ERROR_FILE_NOT_FOUND) return false;
            throw std::runtime_error("无法检查组网组件 " + utf8(target.filename().native()));
        }
        if (flags & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))
            throw std::runtime_error("组网组件指向了其他文件或目录，未覆盖");
        // The resource is already memory-mapped. Check every byte, including
        // same-size corruptions, without creating a second digest cache.
        return std::filesystem::file_size(target) == embedded.size() && read_file(target) == embedded;
    };
    if (current()) return;
    atomic_write(target, embedded);
    if (!current()) throw std::runtime_error("无法确认组网组件已更新");
}

namespace {
Path network_dir() { return app_root() / "network"; }

// Both normal launch and firewall preparation hold the controller lock.
// Extract only USBLink's bundled files, never a configured system service.
void prepare_locked(const std::string& engine) {
    const auto dir = network_dir();
    std::filesystem::create_directories(dir);
    if (GetFileAttributesW(dir.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)
        throw std::runtime_error("无法确认内置网络目录，未覆盖组网组件");
    auto extract = [&](WORD id, const wchar_t* name) {
        auto image = GetModuleHandleW(nullptr);
        auto info = FindResourceW(image, MAKEINTRESOURCEW(id), RT_RCDATA);
        auto handle = info ? LoadResource(image, info) : nullptr;
        auto data = handle ? static_cast<const char*>(LockResource(handle)) : nullptr;
        if (!data) throw std::runtime_error("安装程序缺少内置网络组件 " + utf8(name));
        stage_component(dir / name, std::string_view(data, SizeofResource(image, info)));
    };
    extract(101, L"usblink-net.exe");
    extract(102, L"usblink-vnt.exe");
    if (engine == "easytier") {
        extract(103, L"easytier-core.exe");
        extract(104, L"easytier-cli.exe");
    }
}

void new_pipe(win::Handle& input, win::Handle& output, SECURITY_ATTRIBUTES& sa) {
    HANDLE reader, writer;
    if (!CreatePipe(&reader, &writer, &sa, 0)) throw std::runtime_error("无法创建内置网络通信管道");
    input.reset(reader);
    output.reset(writer);
}

// Explicit handle inheritance keeps pairing data and session locks out of
// concurrently launched tools. No secrets are ever process arguments.
class ChildHandles {
    SIZE_T size = 0;
    std::vector<uintptr_t> storage;
public:
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = nullptr;
    explicit ChildHandles(std::array<HANDLE, 3>& handles) {
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        storage.resize((size + sizeof(uintptr_t) - 1) / sizeof(uintptr_t));
        attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(attrs, 1, 0, &size))
            throw std::runtime_error("无法创建网络进程启动信息");
        if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                handles.data(), handles.size() * sizeof(HANDLE), nullptr, nullptr)) {
            DeleteProcThreadAttributeList(attrs);
            throw std::runtime_error("无法隔离网络进程句柄");
        }
    }
    ~ChildHandles() { DeleteProcThreadAttributeList(attrs); }
};

class Bridge {
    win::Handle job, process, input, output;
    std::thread reader;
    std::mutex mutex;
    Json snapshot;
    Clock::time_point observed = Clock::now();
    bool failed = false;

    void receive() noexcept {
        try {
            std::string line;
            std::array<char, 8192> bytes;
            DWORD count;
            while (ReadFile(output.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) && count) {
                line.append(bytes.data(), count);
                for (auto index = line.find('\n'); index != std::string::npos; index = line.find('\n')) {
                    auto next = validate_snapshot(std::string_view(line).substr(0, index));
                    line.erase(0, index + 1);
                    std::lock_guard lock(mutex);
                    snapshot = std::move(next);
                    observed = Clock::now();
                }
            }
        } catch (...) {
            // A malformed or truncated pipe must invalidate the last snapshot.
        }
        std::lock_guard lock(mutex);
        failed = true;
        snapshot = nullptr;
    }

public:
    void launch(const std::string& engine, const Keys& keys) {
        prepare_locked(engine);
        const auto executable = network_dir() / "usblink-net.exe";
        const auto folder = network_dir() / "state";
        const auto config = Json{{"dir", utf8(folder.wstring())}, {"engine", engine},
                                 {"key", encode64(keys.presence)}, {"name", computer_name()}}.dump() + "\n";
        if (config.size() > 4096) throw std::runtime_error("内置网络配置过长");
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        win::Handle read, write;
        new_pipe(read, input, sa);
        new_pipe(output, write, sa);
        win::Handle null(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE | FILE_SHARE_READ, &sa,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!null || !SetHandleInformation(input.get(), HANDLE_FLAG_INHERIT, 0) ||
            !SetHandleInformation(output.get(), HANDLE_FLAG_INHERIT, 0))
            throw std::runtime_error("无法创建内置网络通信管道");

        job.reset(CreateJobObjectW(nullptr, nullptr));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation,
                                                   &limits, sizeof(limits)))
            throw std::runtime_error("无法管理网络进程生命周期");

        std::array inherited{read.get(), write.get(), null.get()};
        ChildHandles allowed(inherited);
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = read.get();
        startup.StartupInfo.hStdOutput = write.get();
        startup.StartupInfo.hStdError = null.get();
        startup.lpAttributeList = allowed.attrs;
        PROCESS_INFORMATION pi{};
        auto cmd = L"\"" + executable.wstring() + L"\"";
        if (!CreateProcessW(executable.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                nullptr, executable.parent_path().c_str(), &startup.StartupInfo, &pi))
            throw std::runtime_error("无法启动内置网络，请检查安装文件");
        process.reset(pi.hProcess);
        win::Handle thread(pi.hThread);
        if (!AssignProcessToJobObject(job.get(), process.get()) || ResumeThread(thread.get()) == DWORD(-1)) {
            TerminateProcess(process.get(), 1);
            throw std::runtime_error("无法激活内置网络进程");
        }
        read.reset();
        write.reset();
        DWORD count = 0;
        if (!WriteFile(input.get(), config.data(), static_cast<DWORD>(config.size()), &count, nullptr) ||
            count != config.size()) throw std::runtime_error("无法传递内置网络配置");
        reader = std::thread(&Bridge::receive, this);
    }

    ~Bridge() {
        input.reset();
        if (process) WaitForSingleObject(process.get(), 1700);
        job.reset();
        if (reader.joinable()) reader.join();
    }

    Json latest() {
        std::lock_guard lock(mutex);
        if (failed || WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT)
            throw std::runtime_error("内置网络进程已退出，请重启网络");
        if (Clock::now() - observed >= 8s)
            throw std::runtime_error("内置网络状态已过期，请重启网络");
        return snapshot;
    }
};

Path profile_path() { return app_root() / "mesh.dat"; }
Path engine_path() { return network_dir() / "engine"; }
std::string engine_choice(std::string value) {
    if (value != "vnt" && value != "easytier") throw std::runtime_error("请选择有效的组网核心");
    return value;
}
std::string read_engine() {
    if (!std::filesystem::exists(engine_path())) return "vnt";
    auto value = read_file(engine_path());
    auto begin = value.find_first_not_of(" \r\n\t");
    if (begin != std::string::npos) value = value.substr(begin, value.find_last_not_of(" \r\n\t") - begin + 1);
    return value == "tailscale" ? "vnt" : engine_choice(value);
}

// A batch holds a single generation of pairing keys and bridge data. Peer
// authentication runs without the controller lock because Android can make
// a reverse identity request to the desktop before answering the original.
struct Observation {
    uint64_t epoch = 0;
    std::string engine;
    std::optional<Profile> profile;
    Json snapshot;
    Json problem;
};

struct Controller {
    std::mutex mutex;
    std::unique_ptr<Bridge> active;
    bool closing = false;
    uint64_t epoch = 0;

    std::optional<Profile> saved() {
        if (!std::filesystem::exists(profile_path())) return {};
        return Profile::parse(unprotect(read_file(profile_path())));
    }

    void reset() {
        ++epoch;
        active.reset();
    }

    Observation observe() {
        std::lock_guard guard(mutex);
        Observation result{epoch, read_engine(), saved()};
        if (closing || !result.profile) return result;
        try {
            if (!active) {
                auto next = std::make_unique<Bridge>();
                next->launch(result.engine, result.profile->tokens());
                active = std::move(next);
            }
            result.snapshot = active->latest();
        } catch (const std::exception& e) {
            result.problem = e.what();
        }
        return result;
    }
} controller;

Json describe(bool reveal) {
    auto obs = controller.observe();
    auto& state = obs.snapshot;
    const bool running = !state.is_null();
    if (!running)
        state = {{"backend",""}, {"lan",false}, {"ip",nullptr}, {"address",""}, {"peers",Json::array()}};
    const auto& list = state.at("peers");
    Json peers = Json::array();
    size_t count = 0, lanCount = 0;
    if (!list.empty()) {
        auto keys = obs.profile->tokens();
        for (size_t offset = 0; offset < list.size(); offset += 8) {
            std::vector<std::future<Json>> batch;
            for (size_t i = offset; i < std::min(list.size(), offset + 8); ++i) {
                auto ip = list.at(i).at("ip").get<std::string>();
                batch.push_back(std::async(std::launch::async, [&keys, ip] { return inspect(ip, keys); }));
            }
            for (size_t i = 0; i < batch.size(); ++i) {
                auto peer = batch[i].get();
                const auto& source = list.at(offset + i);
                auto lan = source.at("path") == "lan";
                peer.update(Json{{"peerId",source["id"]}, {"ip",source["ip"]}, {"name",source["name"]},
                                 {"path",source["path"]}, {"latency","-"},
                                 {"tunnel",lan ? "TLS" : obs.engine == "easytier" ? "EasyTier" : "VNT"}});
                if (peer["online"] == true) {
                    ++count;
                    if (lan) ++lanCount;
                }
                peers.push_back(std::move(peer));
            }
        }
    }
    std::lock_guard guard(controller.mutex);
    if (obs.epoch != controller.epoch) throw std::runtime_error("网络已切换，请刷新状态");
    Json lan{{"scanning",state["lan"]},{"connected",lanCount},{"problem",nullptr},{"needsRepair",false}};
    if (running && state["lan"] == false) lan["problem"] = "未找到可用的局域网接口";
    Json result{{"engine",obs.engine},{"configured",obs.profile.has_value()},{"running",running},
                {"relayConnected",state["backend"] == "Running"},{"lan",lan},{"backend",state["backend"]},
                {"address",state["address"]},{"localIp",state["ip"]},{"networkName",nullptr},{"relay",""},
                {"peerCount",count},{"peers",std::move(peers)},{"peersKnown",running || !obs.profile},
                {"pairingCode",nullptr},{"needsRepair",!obs.problem.is_null()},{"problem",obs.problem}};
    if (obs.profile) {
        result["networkName"] = obs.profile->name;
        if (reveal) result["pairingCode"] = obs.profile->encode();
    }
    return result;
}
}

std::optional<Keys> current_keys() {
    std::lock_guard guard(controller.mutex);
    if (controller.closing) return {};
    auto profile = controller.saved();
    return profile ? std::optional(profile->tokens()) : std::nullopt;
}
}

namespace ubl {
void prepare_network_files() {
    std::lock_guard guard(net::controller.mutex);
    if (net::controller.closing) throw std::runtime_error("USBLink 正在关闭");
    net::prepare_locked(net::read_engine());
}

std::string local_ip() {
    auto obs = net::controller.observe();
    if (!obs.problem.is_null()) throw std::runtime_error(obs.problem.get<std::string>());
    return obs.snapshot.is_null() ? "" : obs.snapshot.at("ip").get<std::string>();
}

void stop_network() {
    {
        std::lock_guard guard(net::controller.mutex);
        net::controller.closing = true;
        net::controller.reset();
    }
    net::stop_presence();
}

Json network_command(const std::string& name, const Json& args) {
    using namespace net;
    if (name == "get_mesh_status") return describe(args.value("includeCode", false));
    if (name == "list_mesh_peers") return describe(false).at("peers");
    if (name == "ensure_mesh_service_current") {
        auto actual = local_ip();
        if (args.contains("meshIp") && !args.at("meshIp").is_null() && args.at("meshIp") != actual)
            throw std::runtime_error("本机虚拟地址已变化，请刷新后修复连接");
        return false;
    }
    {
        std::lock_guard guard(controller.mutex);
        if (controller.closing) throw std::runtime_error("USBLink 正在关闭");
        if (name == "leave_mesh") {
            std::filesystem::remove(profile_path());
            controller.reset();
            return nullptr;
        }
        if (name == "set_network_engine") {
            auto next = engine_choice(args.at("engine").get<std::string>());
            std::string previous;
            try { previous = read_engine(); } catch (const std::exception&) { /* allow repairing an invalid preference */ }
            if (next != previous) {
                atomic_write(engine_path(), next);
                controller.reset();
            }
        } else if (name == "create_mesh" || name == "join_mesh") {
            auto profile = name == "create_mesh" ? Profile::create()
                : Profile::decode(args.at("pairingCode").get<std::string>());
            atomic_write(profile_path(), protect(profile.serialize()));
            controller.reset();
        } else if (name == "repair_mesh" || name == "restart_mesh") {
            controller.reset();
        } else {
            throw std::runtime_error("未知的网络操作");
        }
    }
    return describe(name == "create_mesh");
}

Json require_peer(const std::string& host, bool wait) {
    if (!net::alias(host)) throw std::runtime_error("无效的远程 USB 地址");
    auto until = net::Clock::now() + (wait ? 6s : 0s);
    std::optional<std::string> expected_id;
    auto same_source = [&](const Json& state) {
        if (!state.is_object()) return false;
        for (auto& p : state.at("peers")) {
            if (p.at("ip") != host) continue;
            if (!expected_id) expected_id = p.at("id").get<std::string>();
            return p.at("id") == *expected_id;
        }
        return false;
    };
    auto obs = net::controller.observe();
    const auto generation = obs.epoch;
    for (;;) {
        if (obs.epoch != generation) throw std::runtime_error("网络已切换，请重新选择设备");
        if (!obs.profile) throw std::runtime_error("请先加入加密连接");
        if (obs.snapshot.is_null()) throw std::runtime_error("网络尚未就绪");
        if (!same_source(obs.snapshot))
            throw std::runtime_error("对方已离线或已离开当前连接，请等待对方上线");
        auto result = net::inspect(host, obs.profile->tokens());
        if (result["online"] == false && net::Clock::now() < until) {
            std::this_thread::sleep_for(300ms);
            obs = net::controller.observe();
            continue;
        }
        if (result["os"] == "android" && result["usbKind"] != "android-adb-experimental")
            throw std::runtime_error("手机模块提供 ADB 调试共享，不支持 USB/IP 设备挂载");
        if (result["usbReady"] != true)
            throw std::runtime_error(result["problem"].is_string() ?
                result["problem"].get<std::string>() : "对方 USB 共享服务不可达");
        if (wait && result["sharingInfo"].is_object()) {
            auto issue = net::occupied(result["sharingInfo"]["occupancy"], computer_identity());
            if (!issue.empty()) throw std::runtime_error(issue);
        }
        std::lock_guard guard(net::controller.mutex);
        // The driver connects by loopback alias. Never accept a replacement
        // peer that appeared at that alias while an observation was in flight.
        if (obs.epoch != net::controller.epoch || !net::controller.active ||
            !same_source(net::controller.active->latest()))
            throw std::runtime_error("网络或设备身份已变化，请重新选择设备");
        return result;
    }
}
}

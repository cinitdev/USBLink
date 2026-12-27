#include "system.hpp"
#include <shlobj.h>
#include <shellapi.h>
#include <winsvc.h>
#include <wincrypt.h>
#include <array>
#include <fstream>
#include <memory>

namespace ubl {
namespace {
std::wstring decode(std::string_view value, UINT codepage, DWORD flags) {
    if (value.empty()) return {};
    auto length = MultiByteToWideChar(codepage, flags, value.data(), int(value.size()), nullptr, 0);
    if (!length) win::fail("无法解码字符串");
    std::wstring result(length, 0);
    MultiByteToWideChar(codepage, flags, value.data(), int(value.size()), result.data(), length);
    return result;
}
Path known_folder(const KNOWNFOLDERID& id) {
    PWSTR value = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &value))) throw std::runtime_error("无法读取 Windows 用户目录");
    Path result(value);
    CoTaskMemFree(value);
    return result;
}
std::optional<Path> installed_server() {
    // A custom usbipd-win installation may be outside Program Files. Use
    // the registered service image, never a path passed through a UAC task.
    using Service = std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, decltype(&CloseServiceHandle)>;
    Service scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT), CloseServiceHandle);
    if (!scm) return {};
    Service server(OpenServiceW(scm.get(), L"usbipd", SERVICE_QUERY_CONFIG), CloseServiceHandle);
    if (!server) return {};
    DWORD needed = 0;
    QueryServiceConfigW(server.get(), nullptr, 0, &needed);
    if (!needed) return {};
    std::vector<BYTE> bytes(needed);
    auto cfg = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(bytes.data());
    if (!QueryServiceConfigW(server.get(), cfg, needed, &needed) || !cfg->lpBinaryPathName) return {};
    int count = 0;
    std::unique_ptr<LPWSTR, decltype(&LocalFree)> argv(CommandLineToArgvW(cfg->lpBinaryPathName, &count), LocalFree);
    if (!argv || count < 1) return {};
    Path path = argv.get()[0];
    if (!path.is_absolute() || _wcsicmp(path.filename().c_str(),L"usbipd.exe") ||
        !std::filesystem::is_regular_file(path)) return {};
    return path;
}
std::string dpapi(std::string_view bytes, bool encrypt) {
    if (bytes.size() > MAXDWORD) throw std::length_error("配置文件过长");
    DATA_BLOB src{DWORD(bytes.size()), reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data()))}, dst{};
    BOOL ok = encrypt
        ? CryptProtectData(&src, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &dst)
        : CryptUnprotectData(&src, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &dst);
    if (!ok) win::fail(encrypt ? "无法保护配置" : "无法用当前 Windows 账户解密配置");
    std::string output(reinterpret_cast<char*>(dst.pbData), dst.cbData);
    SecureZeroMemory(dst.pbData, dst.cbData);
    LocalFree(dst.pbData);
    return output;
}
}

std::wstring wide(std::string_view value) { return decode(value, CP_UTF8, MB_ERR_INVALID_CHARS); }
std::string utf8(std::wstring_view value) {
    if (value.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0, nullptr, nullptr);
    if (!n) win::fail("无法编码字符串");
    std::string result(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), result.data(), n, nullptr, nullptr);
    return result;
}
std::mutex& operation_lock() { static std::mutex lock; return lock; }
Path app_root() { return known_folder(FOLDERID_LocalAppData) / L"USBLink"; }
Path app_dir() { return win::program().parent_path(); }
std::string protect(std::string_view bytes) { return dpapi(bytes, true); }
std::string unprotect(std::string_view bytes) { return dpapi(bytes, false); }
std::string read_file(const Path& path) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    auto length = stream.tellg();
    if (length < 0 || length > 64 * 1024 * 1024) throw std::runtime_error("无法读取文件 " + utf8(path.filename().native()));
    std::string data(size_t(length), '\0');
    if (!stream.seekg(0).read(data.data(), length)) throw std::runtime_error("文件读取不完整");
    return data;
}
void atomic_write(const Path& target, std::string_view bytes) {
    std::filesystem::create_directories(target.parent_path());
    const auto stage = target.parent_path() / (win::guid() + L".tmp");
    win::Handle output(CreateFileW(stage.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!output) win::fail("无法创建临时文件");
    try {
        DWORD n = 0;
        if (bytes.size() > MAXDWORD || !WriteFile(output.get(), bytes.data(), DWORD(bytes.size()), &n, nullptr) ||
            n != bytes.size() || !FlushFileBuffers(output.get())) win::fail("写入配置失败");
        output.reset();
        if (!MoveFileExW(stage.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            win::fail("无法替换配置");
    } catch (...) {
        output.reset();
        DeleteFileW(stage.c_str());
        throw;
    }
}

std::optional<Path> find_tool(std::string_view name) {
    const bool server = name == "usbipd.exe";
    if (!server && name != "usbip.exe") throw std::invalid_argument("不支持的 USB 组件");
    Path file = wide(name);
    Path standard = known_folder(FOLDERID_ProgramFiles) / (server ? L"usbipd-win" : L"USBip") / file;
    if (std::filesystem::is_regular_file(standard)) return standard;
    if (server) {
        if (auto exe = installed_server()) return exe;
    }
    // An elevated task must never resolve a binary through an inherited user PATH.
    if (IsUserAnAdmin()) return {};
    std::wstring paths(32768, 0);
    auto len = GetEnvironmentVariableW(L"PATH", paths.data(), DWORD(paths.size()));
    if (len >= paths.size()) return {};
    paths.resize(len);
    for (size_t i = 0; i < paths.size();) {
        auto end = paths.find(L';', i);
        auto text = paths.substr(i, end - i);
        if (text.size() >= 2 && text.front() == '"' && text.back() == '"') text = text.substr(1, text.size()-2);
        Path candidate = Path(text) / file;
        std::error_code ec;
        if (candidate.is_absolute() && std::filesystem::is_regular_file(candidate, ec)) return candidate;
        if (end == paths.npos) break;
        i = end + 1;
    }
    return {};
}

namespace win {
void fail(std::string_view what, DWORD code) {
    throw std::runtime_error(std::string(what) + " (Windows " + std::to_string(code) + ")");
}
Path program() {
    std::wstring filename(32768, 0);
    auto size = GetModuleFileNameW(nullptr, filename.data(), DWORD(filename.size()));
    if (!size || size == filename.size()) fail("无法读取程序路径");
    filename.resize(size);
    return filename;
}
std::wstring guid() {
    GUID id{};
    wchar_t text[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, text, 40)) fail("无法创建标识");
    return text;
}
void error(std::string_view message) {
    MessageBoxW(nullptr, wide(message).c_str(), L"USBLink", MB_ICONERROR | MB_OK | MB_SETFOREGROUND);
}
Handle instance() {
    auto root = app_root();
    std::filesystem::create_directories(root);
    Handle lock(CreateFileW((root/L"sharing-session.lock").c_str(), GENERIC_READ | GENERIC_WRITE,
                            0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!lock) throw std::runtime_error("USBLink 已在运行，或无法取得共享会话锁。");
    return lock;
}
std::wstring quote(std::wstring_view value) {
    if (value.find(L'\0') != value.npos) throw std::invalid_argument("命令参数包含空字符");
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (wchar_t ch : value) {
        if (ch == L'\\') { ++slashes; continue; }
        result.append(ch == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        result += ch;
        slashes = 0;
    }
    result.append(2 * slashes, L'\\');
    return result + L"\"";
}
}

namespace {
struct Pipe {
    win::Handle read, write;
    explicit Pipe(SECURITY_ATTRIBUTES& attrs) {
        HANDLE r, w;
        if (!CreatePipe(&r, &w, &attrs, 0)) win::fail("无法创建进程管道");
        read.reset(r);
        write.reset(w);
        if (!SetHandleInformation(r, HANDLE_FLAG_INHERIT, 0)) win::fail("无法保护进程管道");
    }
    bool drain(std::string& bytes) const {
        DWORD count = 0;
        if (!PeekNamedPipe(read.get(), nullptr, 0, nullptr, &count, nullptr)) {
            if (GetLastError() == ERROR_BROKEN_PIPE) return false;
            win::fail("无法读取进程输出");
        }
        if (!count) return false;
        std::array<char, 16384> buffer;
        if (!ReadFile(read.get(), buffer.data(), std::min(count, DWORD(buffer.size())), &count, nullptr))
            win::fail("读取进程输出失败");
        bytes.append(buffer.data(), count);
        if (bytes.size() > 32 * 1024 * 1024) throw std::length_error("组件返回内容过长");
        return count != 0;
    }
};
struct Attributes {
    std::vector<unsigned char> buffer;
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    Attributes() {
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        buffer.resize(bytes);
        list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
        if (!InitializeProcThreadAttributeList(list, 1, 0, &bytes)) win::fail("无法初始化进程参数");
    }
    ~Attributes() { DeleteProcThreadAttributeList(list); }
};
std::string console_text(std::string bytes) {
    if (!bytes.empty() && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), int(bytes.size()), nullptr, 0))
        return utf8(decode(bytes, CP_OEMCP, 0));
    return bytes;
}
}
std::string Result::text() const {
    for (const auto* data : {&out, &err}) {
        auto start = data->find_first_not_of(" \t\r\n");
        if (start != data->npos) return data->substr(start, data->find_last_not_of(" \t\r\n") - start + 1);
    }
    return {};
}
std::string Result::checked() const {
    auto value = text();
    if (code != 0) throw std::runtime_error(value.empty() ? "外部组件退出代码 " + std::to_string(code) : value);
    return value;
}
Result run(const Path& exe, const std::vector<std::string>& args, std::chrono::milliseconds timeout) {
    auto path = exe;
    if (!path.has_parent_path()) {
        wchar_t system[MAX_PATH]{};
        if (!GetSystemDirectoryW(system, MAX_PATH)) win::fail("无法读取系统目录");
        path = Path(system) / exe;
    }
    if (!path.is_absolute()) throw std::invalid_argument("组件路径必须为绝对路径");
    auto line = win::quote(path.native());
    for (const auto& a : args) line += L" " + win::quote(wide(a));
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    Pipe output(sa), errors(sa);
    win::Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr));
    if (!input) win::fail("无法准备进程输入");
    HANDLE handles[]{input.get(), output.write.get(), errors.write.get()};
    Attributes attrs;
    if (!UpdateProcThreadAttribute(attrs.list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles,
                                   sizeof(handles), nullptr, nullptr)) win::fail("无法限制进程句柄继承");
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = input.get();
    si.StartupInfo.hStdOutput = output.write.get();
    si.StartupInfo.hStdError = errors.write.get();
    si.lpAttributeList = attrs.list;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(path.c_str(), line.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
                        nullptr, nullptr, &si.StartupInfo, &pi)) win::fail("无法启动 " + utf8(path.filename().native()));
    win::Handle process(pi.hProcess), thread(pi.hThread);
    input.reset();
    output.write.reset();
    errors.write.reset();
    Result result{};
    auto until = std::chrono::steady_clock::now() + timeout;
    try {
        for (;;) {
            bool more = output.drain(result.out);
            more |= errors.drain(result.err);
            if (std::chrono::steady_clock::now() >= until)
                throw std::runtime_error(utf8(path.filename().native()) + " 操作超时");
            auto state = WaitForSingleObject(process.get(), more ? 0 : 8);
            if (state == WAIT_OBJECT_0) break;
            if (state == WAIT_FAILED) win::fail("无法等待组件退出");
        }
        // Never wait for EOF from an unrelated descendant that kept the pipe.
        while (output.drain(result.out) || errors.drain(result.err)) {
            if (std::chrono::steady_clock::now() > until) throw std::runtime_error("读取组件输出超时");
        }
        DWORD code = 0;
        if (!GetExitCodeProcess(process.get(), &code)) win::fail("无法读取组件退出代码");
        result.code = int(code);
    } catch (...) {
        TerminateProcess(process.get(), ERROR_CANCELLED);
        WaitForSingleObject(process.get(), 1000);
        throw;
    }
    result.out = console_text(std::move(result.out));
    result.err = console_text(std::move(result.err));
    return result;
}
}

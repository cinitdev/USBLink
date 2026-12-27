// NSIS invokes this small, non-elevating helper only for the current user's
// installed app. The installation UI is responsible for confirming --close.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <shlobj.h>
#include <shldisp.h>
#include <exdisp.h>
#include <wrl/client.h>
#include <array>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
enum Outcome { done = 0, missing = 1, failed = 2 };

bool same(std::wstring_view a, std::wstring_view b) {
    return a.size() == b.size() && CompareStringOrdinal(a.data(), int(a.size()),
           b.data(), int(b.size()), TRUE) == CSTR_EQUAL;
}

bool supported(std::wstring_view filename) {
    for (auto product : {L"USBLink", L"USBLinkInstallerQA"}) {
        for (auto suffix : {L".exe", L"-0.2.14.exe", L"-0.2.15.exe", L"-0.2.16.exe"})
            if (same(filename, std::wstring(product) + suffix)) return true;
    }
    return false;
}

template<class T>
T token_info(HANDLE process, TOKEN_INFORMATION_CLASS key) {
    HANDLE raw{};
    if (!OpenProcessToken(process, TOKEN_QUERY, &raw)) throw std::runtime_error("token");
    Handle token(raw, CloseHandle);
    T value{};
    DWORD bytes{};
    if (!GetTokenInformation(token.get(), key, &value, sizeof(value), &bytes))
        throw std::runtime_error("token info");
    return value;
}

struct Account {
    alignas(TOKEN_USER) std::byte bytes[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
    explicit Account(HANDLE process) {
        HANDLE raw{};
        if (!OpenProcessToken(process, TOKEN_QUERY, &raw)) throw std::runtime_error("token");
        Handle token(raw, CloseHandle);
        DWORD length{};
        if (!GetTokenInformation(token.get(), TokenUser, bytes, sizeof(bytes), &length))
            throw std::runtime_error("account");
    }
    PSID id() const { return reinterpret_cast<const TOKEN_USER*>(bytes)->User.Sid; }
};

Outcome process_request(std::wstring_view filename, bool close) {
    if (!supported(filename)) return failed;
    const Account caller(GetCurrentProcess());
    Handle list(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0), CloseHandle);
    if (list.get() == INVALID_HANDLE_VALUE) {
        list.release();
        return failed;
    }
    PROCESSENTRY32W row{};
    row.dwSize = sizeof(row);
    if (!Process32FirstW(list.get(), &row)) return failed;
    std::vector<Handle> targets;
    do {
        if (!same(filename, row.szExeFile) || row.th32ProcessID == GetCurrentProcessId()) continue;
        constexpr DWORD access = PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE;
        Handle process(OpenProcess(access, FALSE, row.th32ProcessID), CloseHandle);
        if (!process) {
            if (GetLastError() == ERROR_INVALID_PARAMETER) continue;
            return failed;
        }
        if (WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0) continue;
        std::array<wchar_t, 32768> path{};
        DWORD capacity = static_cast<DWORD>(path.size());
        if (!QueryFullProcessImageNameW(process.get(), 0, path.data(), &capacity)) return failed;
        if (!same(std::filesystem::path(path.data()).filename().native(), filename) ||
            !EqualSid(caller.id(), Account(process.get()).id())) continue;
        if (!close) return done;
        // Keep the verified process handle alive until the termination handle
        // is acquired. An exited process must never target a recycled PID.
        Handle target(OpenProcess(access | PROCESS_TERMINATE, FALSE, row.th32ProcessID), CloseHandle);
        if (WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0) continue;
        if (!target || WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT) return failed;
        targets.emplace_back(std::move(target));
    } while (Process32NextW(list.get(), &row));
    if (GetLastError() != ERROR_NO_MORE_FILES) return failed;
    if (targets.empty()) return missing;
    for (auto& target : targets) {
        if (!TerminateProcess(target.get(), 1) && WaitForSingleObject(target.get(), 0) != WAIT_OBJECT_0)
            return failed;
    }
    auto deadline = GetTickCount64() + 3000;
    for (auto& target : targets) {
        auto now = GetTickCount64();
        if (WaitForSingleObject(target.get(), now < deadline ? DWORD(deadline - now) : 0) != WAIT_OBJECT_0)
            return failed;
    }
    return done;
}

struct AutomationString {
    VARIANT value{};
    explicit AutomationString(const wchar_t* text) {
        value.bstrVal = SysAllocString(text);
        if (!value.bstrVal) throw std::bad_alloc();
        value.vt = VT_BSTR;
    }
    ~AutomationString() { VariantClear(&value); }
};

// Ask the desktop shell for its own automation object. Never fall back to
// spawning the app with an elevated installer's token.
Outcome shell_launch(const std::filesystem::path& app, const wchar_t* args) {
    DWORD pid{};
    if (!GetWindowThreadProcessId(GetShellWindow(), &pid) || !pid) return failed;
    Handle shell(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid), CloseHandle);
    if (!shell || token_info<TOKEN_ELEVATION>(shell.get(), TokenElevation).TokenIsElevated) return failed;
    ComPtr<IShellWindows> windows;
    ComPtr<IDispatch> desktop, application;
    ComPtr<IServiceProvider> services;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IShellFolderViewDual> folder;
    ComPtr<IShellDispatch2> dispatch;
    VARIANT empty{}, normal{};
    long hwnd{};
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows))) ||
        windows->FindWindowSW(&empty, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &desktop) != S_OK ||
        !desktop || FAILED(desktop.As(&services)) ||
        FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) ||
        FAILED(browser->QueryActiveShellView(&view)) ||
        FAILED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&folder))) ||
        FAILED(folder->get_Application(&application)) || !application ||
        FAILED(application.As(&dispatch))) return failed;
    AutomationString file(app.c_str()), parameters(args), directory(app.parent_path().c_str()), verb(L"open");
    normal.vt = VT_I4;
    normal.lVal = SW_SHOWNORMAL;
    return SUCCEEDED(dispatch->ShellExecute(file.value.bstrVal, parameters.value, directory.value,
                                            verb.value, normal)) ? done : failed;
}

Outcome launch(const std::filesystem::path& app, const wchar_t* args) {
    if (!app.is_absolute() || !same(app.filename().native(), L"USBLink.exe") ||
        !std::filesystem::is_regular_file(app)) return failed;
    if (token_info<TOKEN_ELEVATION>(GetCurrentProcess(), TokenElevation).TokenIsElevated) {
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return failed;
        struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
        return shell_launch(app, args);
    }
    // The normal current-user installer already runs without elevation.
    std::wstring command = L"\"" + app.native() + L"\"";
    if (*args) command += std::wstring(L" ") + args;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(app.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        app.parent_path().c_str(), &startup, &child)) return failed;
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return done;
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int count{};
    auto argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!argv) return failed;
    std::unique_ptr<void, decltype(&LocalFree)> guard(argv, LocalFree);
    if (count < 3) return failed;
    try {
        const std::wstring_view verb = argv[1];
        if (verb == L"--launch") {
            // NSIS already has a complete Windows command line in /ARGS.
            // Preserve nested quotes instead of splitting and rejoining it.
            if (count >= 4 && std::wstring_view(argv[3]) == L"--raw-tail") {
                constexpr std::wstring_view delimiter = L"\" --raw-tail ";
                const std::wstring_view original(GetCommandLineW());
                const auto offset = original.find(delimiter);
                if (offset == original.npos) return count == 4 ? launch(argv[2], L"") : failed;
                return launch(argv[2], original.data() + offset + delimiter.size());
            }
            if (count > 4) return failed;
            return launch(argv[2], count == 4 ? argv[3] : L"");
        }
        if (count == 3 && (verb == L"--find" || verb == L"--close"))
            return process_request(argv[2], verb == L"--close");
    } catch (...) {
        return failed;
    }
    return failed;
}

#include "system.hpp"
#include "legacy_stop.hpp"
#include "devices.hpp"
#include <shellapi.h>
#include <iostream>

namespace ubl {
void test_usb();
void test_devices();
void test_network();
}

namespace {
void check(bool pass, const char* why) {
    if (!pass) throw std::runtime_error(why);
}
void legacy_stop_checks() {
    auto simulate = [](DWORD control, std::vector<DWORD> states, int expectedStops, bool expectStopped) {
        size_t queries = 0;
        int stops = 0;
        bool stopped = false;
        try {
            ubl::win::wait_legacy_stop([&] { return states.at(queries++); },
                [&] { ++stops; return control; }, [&] { return queries < states.size(); }, [] {});
            stopped = true;
        } catch (const std::runtime_error&) {}
        check(stopped == expectStopped, "legacy stop must confirm the SCM state even on a broken control pipe");
        check(stops == expectedStops, "unexpected duplicate stop request");
        check(queries == states.size(), "legacy stop must observe the final state");
    };
    simulate(ERROR_BROKEN_PIPE, {SERVICE_RUNNING, SERVICE_RUNNING, SERVICE_STOP_PENDING, SERVICE_STOPPED}, 1, true);
    simulate(ERROR_BROKEN_PIPE, {SERVICE_RUNNING, SERVICE_RUNNING, SERVICE_RUNNING}, 1, false);
    simulate(ERROR_SERVICE_NOT_ACTIVE, {SERVICE_RUNNING, SERVICE_STOPPED}, 1, true);
    simulate(ERROR_SERVICE_REQUEST_TIMEOUT, {SERVICE_RUNNING, SERVICE_STOP_PENDING, SERVICE_STOPPED}, 1, true);
    simulate(ERROR_SERVICE_CANNOT_ACCEPT_CTRL, {SERVICE_RUNNING, SERVICE_STOP_PENDING, SERVICE_STOPPED}, 1, true);
    simulate(ERROR_SUCCESS, {SERVICE_START_PENDING, SERVICE_RUNNING, SERVICE_STOPPED}, 1, true);
    simulate(ERROR_SUCCESS, {SERVICE_STOP_PENDING, SERVICE_STOPPED}, 0, true);
    simulate(ERROR_SUCCESS, {SERVICE_STOPPED}, 0, true);
    int attempts = 0;
    bool denied = false;
    try {
        ubl::win::wait_legacy_stop([] { return SERVICE_RUNNING; },
            [&] { ++attempts; return ERROR_ACCESS_DENIED; }, [&] { return attempts < 2; }, [] {});
    } catch (const std::runtime_error&) { denied = true; }
    check(denied && attempts == 1, "access denied must still fail immediately");
}
void system_checks() {
    using namespace ubl;
    legacy_stop_checks();
    const std::wstring path = LR"(C:\User Name\USBLink\EasyTier\v2.6.4\easytier-core.exe)";
    const std::wstring args = L" --network-name usblink-demo --network-secret sample --instance-name usblink";
    for (auto exe : {path, LR"(\\?\)" + path}) {
        check(win::matches_legacy(win::quote(exe) + args, path), "legacy path");
        check(win::matches_legacy(exe + args, path), "unquoted service");
        check(!win::matches_legacy(exe + L".bak" + args, path), "exe prefix");
        check(!win::matches_legacy(exe + args + L"-other", path), "different instance");
        check(!win::matches_legacy(exe + args + L" --network-name other", path), "duplicate flags");
        check(!win::matches_legacy(exe + L" --instance-name usblink", path), "unrelated service");
    }
    for (std::wstring value : {L"",L"plain",L"中 文",L"\\",L"x\\\"y",L"x\n&y"}) {
        auto command = L"test " + win::quote(value);
        int count;
        auto parts = CommandLineToArgvW(command.c_str(), &count);
        check(parts && count == 2 && value == parts[1], "process arguments");
        LocalFree(parts);
    }
    auto file = std::filesystem::temp_directory_path() / win::guid();
    std::string value("this\0is private", 15);
    atomic_write(file, "old");
    atomic_write(file, protect(value));
    check(read_file(file) != value && unprotect(read_file(file)) == value, "atomic DPAPI storage");
    std::filesystem::remove(file);
    auto result = run(win::program(), {"--pipes"});
    check(result.code == 7 && result.out.size() == 200000 && result.err.size() == 200000, "pipe drain");
    bool rejected = false;
    try { win::dispatch("remove_legacy_service", Json::object()); } catch (const std::exception&) { rejected = true; }
    check(rejected, "privileged task exposed to WebView");
}

// Optional observation on a Windows test machine. Never start the application
// or its session cleanup, and never print service arguments or device names.
void inspect_windows() {
    using namespace ubl;
    auto environment = usb_environment();
    std::cout << "USB/IP installed=" << environment.at("usbipInstalled")
              << " version=" << environment.at("usbipVersion")
              << " driver accepted=" << environment.at("usbipSafe")
              << " usbipd=" << environment.at("usbipdVersion") << '\n';
    if (environment.at("usbipInstalled") == true) {
        auto rows = win::dispatch("list_attached_devices", Json::object());
        std::cout << "Observed imports=" << rows.size() << '\n';
    }
    std::cout << "USB idle=" << usb_idle() << '\n';
    std::wstring image(32768, 0);
    DWORD size = DWORD(image.size()*sizeof(wchar_t));
    auto status = RegGetValueW(HKEY_LOCAL_MACHINE, LR"(SYSTEM\CurrentControlSet\Services\USBLinkEasyTier)",
        L"ImagePath", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, image.data(), &size);
    if (status == ERROR_FILE_NOT_FOUND) return;
    if (status != ERROR_SUCCESS) throw std::runtime_error("Cannot inspect registration");
    image.resize(wcslen(image.c_str()));
    const auto expected = app_root() / LR"(EasyTier\v2.6.4\easytier-core.exe)";
    std::cout << "Legacy service owned=" << win::matches_legacy(image, expected.native()) << '\n';
}
}

int main(int argc, char** argv) {
    using namespace ubl;
    if (argc == 2 && std::string_view(argv[1]) == "--pipes") {
        std::cout << std::string(200000, 'a');
        std::cerr << std::string(200000, 'b');
        return 7;
    }
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2,2), &wsa) || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    int result = 0;
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--renderer") {
            result = win::window(GetModuleHandleW(nullptr), true);
        } else if (argc == 2 && std::string_view(argv[1]) == "--inspect-windows") {
            inspect_windows();
        } else {
            system_checks();
            test_devices();
            test_usb();
            test_network();
            std::cout << "Native services, hardware, USB workflows and network tests passed\n";
        }
    } catch (const std::exception& e) { std::cerr << e.what() << std::endl; result = 1; }
    stop_network();
    WSACleanup();
    CoUninitialize();
    return result;
}

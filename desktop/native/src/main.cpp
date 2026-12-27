#include "system.hpp"
#include <shellapi.h>

int WINAPI wWinMain(HINSTANCE module, HINSTANCE, PWSTR, int) {
    using namespace ubl;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 1;
    std::wstring mode = argc > 1 ? argv[1] : L"";
    std::wstring file = argc > 2 ? argv[2] : L"";
    LocalFree(argv);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    struct Com { ~Com() { CoUninitialize(); } } com;
    try {
        if (mode == L"--usblink-elevated-task") return argc == 3 ? win::elevated(file) : 1;
        if (mode == L"--usblink-install-cleanup" || mode == L"--usblink-install-cleanup-unattended")
            return argc == 2 ? win::install_cleanup(mode.ends_with(L"-unattended")) : 1;
        auto lock = win::instance();
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2,2), &data)) throw std::runtime_error("套接字初始化失败");
        struct Network {
            ~Network() { stop_network(); WSACleanup(); }
        } network;
        return win::window(module, false);
    } catch (const std::exception& e) {
        if (mode.empty()) win::error(e.what());
        return 1;
    }
}

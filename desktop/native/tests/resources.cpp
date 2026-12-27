#include <windows.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>

namespace fs = std::filesystem;
struct Asset { std::wstring_view path; int id; std::wstring_view mime; };
constexpr Asset web[] = {
#include "assets.inc"
};
constexpr Asset network[] = {
    {L"usblink-net.exe", 101, {}}, {L"usblink-vnt.exe", 102, {}},
    {L"easytier-core.exe", 103, {}}, {L"easytier-cli.exe", 104, {}}
};
bool check(HMODULE image, const fs::path& directory, const Asset& file) {
    const auto path = directory / file.path;
    const auto entry = FindResourceW(image, MAKEINTRESOURCEW(file.id), RT_RCDATA);
    if (!entry) return false;
    auto resource = LoadResource(image, entry);
    const auto size = SizeofResource(image, entry);
    const auto data = resource ? LockResource(resource) : nullptr;
    if (!size || !data) return false;
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (input.tellg() != size) return false;
    std::string bytes(size, 0);
    return input.seekg(0).read(bytes.data(), size) && !memcmp(bytes.data(), data, size);
}
int wmain(int argc, wchar_t** argv) {
    if (argc != 4) return 1;
    const auto image = LoadLibraryExW(argv[1], nullptr, LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!image) return 2;
    for (const auto& f : web) if (!check(image, argv[2], f)) {
        std::wcerr << L"Invalid web asset " << f.path << L'\n';
        return 3;
    }
    for (const auto& f : network) if (!check(image, argv[3], f)) {
        std::wcerr << L"Invalid network component " << f.path << L'\n';
        return 4;
    }
    FreeLibrary(image);
    std::cout << "Verified embedded web assets and four network binaries\n";
}

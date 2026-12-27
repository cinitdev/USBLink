#include "devices_internal.hpp"
#include <usbioctl.h>
#include <array>
#include <stdexcept>
#include <source_location>

namespace ubl {
namespace {
using namespace device;

void check(bool ok, std::source_location location = std::source_location::current()) {
    if (!ok) throw std::runtime_error("设备检查失败，行号 " + std::to_string(location.line()));
}
void rejects(auto action, std::source_location location = std::source_location::current()) {
    try { action(); } catch (const std::exception&) { return; }
    check(false, location);
}

void test_source() {
    for (const std::string leaf : {"WinUSB", "VBoxUSB", "usbccgp", ""}) {
        auto classify_tree = [&](std::string controller) {
            return physical_tree(3, 0, [&](DEVINST id) {
                return std::pair{id - 1, id == 1 ? controller : leaf};
            });
        };
        check(classify_tree("USBXHCI"));
        check(!classify_tree("USBIP2_UDE"));
    }
    rejects([] { physical_tree(2, 0, [](DEVINST id) { return std::pair{id, "WinUSB"}; }); });
    auto snapshot = Json::parse(R"({"Devices":[
        {"BusId":"1-1","Description":"Android","InstanceId":"USB\\VID_18D1&PID_4EE7\\same"},
        {"BusId":"2-7.1","Description":"Android ADB Interface","InstanceId":"USB\\VID_18D1&PID_4EE7\\same",
         "StubInstanceId":"physical","ClientIPAddress":"127.45.0.1"},
        {"Description":"removed","InstanceId":"USB\\VID_18D1&PID_4EE7\\gone"}
    ]})");
    auto resolve = [](const std::string& id) -> std::optional<DEVINST> {
        if (id == "physical") return 1;
        return {};
    };
    auto locals = physical_sources("\xef\xbb\xbf" + snapshot.dump(), resolve);
    check(locals.size() == 1 && locals.front().attached && locals.front().shared);
    auto row = display(locals.front(), "CPH2581");
    check(row.at("name") == "CPH2581" && row.at("detail") == "Android 设备 · 18d1:4ee7");
    check(row.at("friendlyName") == true);
    check_targets(locals, {"2-7.1"});
    rejects([&] { check_targets(locals, {"2-7.1", "1-1"}); });
    rejects([&] { check_targets(locals, {"3-1&&exit"}); });
    rejects([&] { physical_sources("{}", resolve); });
    rejects([&] { physical_sources(snapshot.dump(), [](auto&) -> std::optional<DEVINST> {
        throw std::runtime_error("uncertain origin");
    }); });
    snapshot["Devices"][0]["BusId"] = "2-7.1";
    rejects([&] { physical_sources(snapshot.dump(), resolve); });
    check(safe_remote_name("Nexus/Pixel (charging + debug)", "18D1:4ee7") == "Android 调试设备");
    check(safe_remote_name(" 本机手机 ", "1234:abcd") == "本机手机");
}

void test_names() {
    auto handset = [](std::string serial, std::string name, std::string hw = "VID_18D1&PID_4EE7") {
        Source source{1, "1-1", "USB\\" + hw + "\\" + serial, name, {}, false, false, false};
        auto row = observe_id(source);
        row.unique = true;
        return row;
    };
    for (auto serial : {"", "6&219C9A4&0&2", "0123456789ABCDEF", "00000000", "unknown123"})
        check(handset(serial, "Android").serial_hash.empty());
    const std::string serial = "8f79c4a7e231";
    check(handset(serial, "Android", "VID_18D1&PID_D00D&MI_00").serial_hash.empty());
    check(handset(serial, "Android", "VID_测试&PID_D00D").serial_hash.empty());
    check(same_interface(R"(USB\VID_18D1&PID_4EE7&MI_00\6&123&0)", "VID_18D1&PID_4EE7"));
    check(!same_interface(R"(USB\VID_18D1&PID_4EE7\other)", "VID_18D1&PID_4EE7"));
    check(!same_interface(R"(USB\VID_18D1&PID_5678&MI_00\6&123&0)", "VID_18D1&PID_4EE7"));
    for (auto generic : {"Android", "Android ADB Interface", "fastbootd", "Android Bootloader Interface",
                         "USB 3.0", "ADB Interface 2", "未知设备 1", "Pixel 9\nPro", "18d1:4ee7", "Xiaomi"})
        check(model_text(generic, false).empty());
    check(model_text(std::string(161, 'A'), true).empty());
    check(model_text(" motorola razr ", true) == "motorola razr");

    const auto boot = handset(serial, "Android", "VID_22B8&PID_D00D");
    for (auto name : {"Redmi K40", "Pixel 9 Pro", "SM-S918B", "CPH2581", "V2307A", "HONOR 90", "motorola edge 50"}) {
        NameCache db;
        const auto normal = handset(serial, name);
        db.update({normal}, 100);
        auto before = db;
        check(db.update({normal}, 100).front() == name && db == before);
        check(db.update({boot}, 101).front() == name);
        check(db.update({handset("7A09E619F238", "Android")}, 102).front().empty());
        check(db.update({boot}, 282).front().empty());
    }
    NameCache db;
    auto normal = handset(serial, "Pixel 9");
    db.update({normal}, 1);
    auto stub = handset(serial, "Android");
    stub.unique = false;
    check(db.update({stub}, 1).front().empty());
    stub.exported = true;
    check(db.update({stub}, 1).front() == normal.model);
    stub.instance_hash = boot.instance_hash;
    check(db.update({stub}, 1).front().empty());
    auto duplicates = db;
    check(duplicates.update({boot, boot}, 1) == std::vector<std::string>({"", ""}));
    check(duplicates.update({boot}, 2).front().empty());
    auto conflict = db;
    check(conflict.update({handset(serial, "Other 15")}, 2).front() == "Other 15");
    check(conflict.update({boot}, 2).front().empty());

    // A unique temporary file, never the real user's name cache.
    wchar_t path[MAX_PATH]{};
    check(GetTempFileNameW(std::filesystem::temp_directory_path().c_str(), L"ubl", 0, path) != 0);
    struct Temporary {
        Path file;
        ~Temporary() { std::error_code ec; std::filesystem::remove(file, ec); }
    } temp{path};
    db.save(temp.file);
    check(read_file(temp.file).find("Pixel 9") == std::string::npos);
    check(NameCache::load(temp.file) == db);
    atomic_write(temp.file, "corrupt");
    check(NameCache::load(temp.file).size() == 0);
    std::vector<Observation> many;
    for (auto i = 0; i < 530; ++i) many.push_back(handset("D7B95C1F" + std::to_string(i), "Pixel 9"));
    db.update(many, 3);
    check(db.size() == 512);
}

void test_ports() {
    const auto read = [] { return Connection{DeviceConnected}; };
    Node broken{1, R"(USB\VID_0000&PID_0000\A)", DN_HAS_PROBLEM, 43};
    Node working{2, R"(USB\VID_18D1&PID_4EE7\B)", DN_STARTED, 0};
    std::vector<Node> pair{broken, working};
    auto error = enumeration(pair, 1, "18d1:4ee7", read);
    check(error.at("state") == "failed" && error.at("code") == 43 && error.at("repairable") == true);
    check(enumeration(pair, 2, "18d1:4ee7", read).at("state") == "ready");
    check(enumeration(pair, 2, "1234:abcd", read).at("state") == "unknown");
    check(enumeration(pair, 3, "1234:abcd", read).at("state") == "pending");
    check(enumeration({working, working}, 2, "18d1:4ee7", read).at("state") == "unknown");
    for (auto status : {DeviceGeneralFailure, DeviceFailedEnumeration}) {
        check(enumeration({}, 1, "18d1:4ee7", [&] { return Connection{status}; }).at("state") == "hubFailure");
    }
    std::array<std::byte, 35> header{};
    check(port_response(3, header) == NoDeviceConnected);
    check(!port_response(3, std::span(header).first(34)));
    header[31] = std::byte{2};
    check(!port_response(3, header));
    header[0] = std::byte{3};
    check(port_response(3, header) == DeviceFailedEnumeration);
    check(!port_response(1, header));

    Json current{{"host", "127.45.1.1"}, {"busId", "99-1"}, {"vidPid", "18d1:4ee7"}, {"port", 2}};
    auto mounted = Json::array({current});
    check_single(mounted, current);
    rejects([&] { check_single(Json::array({current, current}), current); });
    auto stale = current;
    stale["host"] = "127.45.1.2";
    rejects([&] { check_single(mounted, stale); });
    stale = current;
    stale["port"] = 1;
    rejects([&] { check_single(mounted, stale); });
    check_idle({broken}, Json::array());
    rejects([&] { check_idle(pair, Json::array()); });
    rejects([&] { check_idle({}, mounted); });
    check(!recovered({}, 2, Json::array(), DeviceGeneralFailure));
    check(!recovered({}, 2, Json::array(), {}));
    check(recovered({}, 2, Json::array(), NoDeviceConnected));
    check(!recovered({}, 2, mounted, DeviceConnected));
    check(!recovered(pair, 2, Json::array(), NoDeviceConnected));
    check(recovered(pair, 2, mounted, DeviceConnected));
    working.flags = DN_HAS_PROBLEM;
    check(!recovered({working}, 2, mounted, DeviceConnected));
}
}

void test_devices() {
    check(device::driver_ver("[Version]\r\ndriverver = 01/20/2026, 1.46.0.0\r\n") == "1.46.0.0");
    check(!device::safe_versions("0.9.7.8", "1.46.0.0"));
    check(!device::safe_versions("0.9.8.0", "1.45.29.368"));
    check(!device::safe_versions("0.9.8.0", "1.44.0.0"));
    check(!device::safe_versions("0.9.8.0", ""));
    check(!device::safe_versions("unknown", "1.46.0.0"));
    check(device::safe_versions("0.9.8.0", "1.46.0.0"));
    check(device::safe_versions("0.10.0", "1.46.0.0"));
    test_source();
    test_names();
    test_ports();
}
}

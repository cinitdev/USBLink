#include "usb.hpp"
#include <algorithm>

namespace ubl {
namespace {
using namespace usb;
using std::runtime_error;
using std::string;
using std::to_string;

void expect(bool ok, const char* message) {
    if (!ok) throw runtime_error(message);
}

template<class Action> void rejects(Action action, std::string_view reason = {}) {
    try { action(); }
    catch (const std::exception& e) {
        if (std::string_view(e.what()).find(reason) != string::npos) return;
        throw;
    }
    throw runtime_error("USB workflow accepted invalid state");
}

constexpr auto pc = "127.90.3.4";
constexpr auto second = "127.112.46.1";
constexpr auto model = "18d1:4ee7";
constexpr auto source = R"(USB\VID_18D1&PID_4EE7\test-phone)";
const Selection device{pc,"3-2",model};

string port_block(const string& address, string port) {
    return "Port " + port + ": device in use at High Speed(480Mbps)\r\n"
           " Google Inc. : Nexus/Pixel Device (charging + debug) (18D1:4EE7)\r\n"
           " -> usbip://" + address + ":43240/3-2.1\r\n -> remote bus/dev: 003/002\r\n -> mode: once\r\n";
}

string listing(const string& bus, const string& instance = source) {
    return " " + bus + " : Test phone (18D1:4EE7)\r\n    : " + instance + "\r\n";
}

Json mount(const string& address = pc, int port = 1, const string& bus = "3-2", string phase = "ready") {
    return {{"host",address},{"port",port},{"busId",bus},{"vidPid",model},{"enumeration",{{"state",phase}}}};
}

void records() {
    auto imported = usb_parse_mounts("Imported USB devices\n====\n" + port_block(pc,"01") + port_block("[fd00::2]","02"));
    expect(imported.size()==2 && imported[0]["name"]=="Android 调试设备" && imported[1]["host"]=="fd00::2" &&
           imported[0]["vidPid"]==model && imported[0]["busId"]=="3-2.1", "lost driver attributes");
    expect(usb_parse_mounts("").empty() && usb_parse_mounts("Imported USB devices\n====\n").empty(), "empty driver");
    rejects([] {usb_parse_mounts("[error] driver offline");});
    rejects([] {usb_parse_mounts("Port 01: device in use at High Speed(480Mbps)");});
    rejects([] {usb_parse_mounts(port_block(pc,"257"));});
    rejects([] {usb_parse_mounts(port_block(pc,"1")+port_block(second,"01"));});
    rejects([] {usb_parse_mounts(port_block("foo;calc","1"));});
    rejects([] {validate_bus("1-2;test");});
    auto shares = exports(listing("2-4.5"));
    expect(shares.size()==1 && shares[0].path==source && shares[0].model==model &&
           !shares[0].display(false)["attached"].get<bool>(), "source record");
    Json args{{"host",pc},{"busIds",{"3-2","3-2","3-3"}},{"expectedVidPids",{{"3-2",model},{"3-3",model}}}};
    expect(selections(args).size()==2, "duplicate selection");
    args["busIds"].push_back("3-4");
    rejects([&] {selections(args);});
    auto row = mount();
    auto target = Selection::mounted(row);
    expect(target.matches(row) && !target.matches(mount(second)) && !target.matches(mount(pc,2)), "wrong mount identity");
    for (auto n : {0,-1,256,65537}) {
        row["port"] = n;
        rejects([&] {Selection::mounted(row);});
    }
}

struct Driver {
    Clock::time_point time{};
    Json rows = Json::array();
    int changes = 0;
    int probes = 0;
    Reports reports;
    Driver() {
        reports.now = [&] { return time; };
        reports.pause = [&](Millis wait) { time += wait; };
        reports.check_session = [] {};
        reports.list = [&](Millis) {
            ++probes;
            return listing(device.bus);
        };
        reports.ports = [&](Millis) { return rows; };
    }
    Json attach(const Submit& command) {
        return connect_selected({device}, reports, [] {}, [&](const Args& args) {
            ++changes;
            expect(args == Args{"--tcp-port","43240","attach","--once","--terse","-r",pc,"-b","3-2"},
                   "unexpected attach options");
            return command(args);
        });
    }
};

void imports() {
    Driver d;
    d.rows.push_back(mount(second,2));
    d.reports.phone = [] {return Json{{"bus_id","3-2"},{"vid_pid",model},{"path",source}};};
    d.reports.list = [&](Millis) {
        if (++d.probes == 3) return string();
        return listing(device.bus);
    };
    int reads = 0;
    d.reports.ports = [&](Millis) {
        if (d.changes && ++reads == 2) throw runtime_error("driver temporarily unavailable");
        if (d.changes && reads==3) d.rows.push_back(mount(pc,1,"3-2","pending"));
        if (d.changes && reads==4) d.rows[1]["enumeration"]["state"]="ready";
        return d.rows;
    };
    auto rows = d.attach([&](const Args&){
        expect(d.probes >= 9, "gap did not interrupt readiness");
        return "01\r\n";
    });
    expect(d.changes==1 && rows.size()==2 && reads==4, "missing single-shot import confirmation");

    Driver pending;
    int samples = 0;
    pending.reports.ports = [&](Millis) {
        auto row = mount(pc,1,device.bus,"unknown");
        if (++samples==2) row["enumeration"]={{"state","failed"},{"code",43}};
        if (samples==3) row["enumeration"]["state"]="pending";
        if (samples==4) row["enumeration"]["state"]="ready";
        return Json::array({row});
    };
    pending.attach({});
    expect(!pending.changes && !pending.probes && samples==4, "reimported a pending mount");

    Driver many;
    std::vector<Selection> batch;
    string all;
    for (int i=1; i<=6; ++i) {
        batch.push_back({pc,"3-"+to_string(i),model});
        all += listing(batch.back().bus);
    }
    many.reports.list = [&](Millis) { return all; };
    auto ports = connect_selected(batch, many.reports, []{}, [&](const Args& args) {
        int port = ++many.changes;
        many.rows.push_back(mount(pc,port,args.back()));
        return to_string(port);
    });
    expect(ports.size()==6 && many.changes==6, "multi-device batch restricted");
    many.attach([](const Args&){return "99";});
    expect(many.changes==6, "existing device imported twice");

    Driver changed;
    changed.reports.list = [&](Millis) { return listing("3-2", ++changed.probes<3?source:"other"); };
    rejects([&] {changed.attach({});}, "发生变化");
    changed.reports.phone = [] {return Json{{"bus_id","3-2"},{"vid_pid",model},{"path",source}};};
    rejects([&] {changed.attach({});}, "认证来源");
    changed.reports.check_session = [] {throw runtime_error("closing");};
    rejects([&] {changed.attach({});}, "closing");
    expect(!changed.changes, "imported an unstable source");

    Driver replaced;
    replaced.reports.list = [](Millis) {return string("3-2 : Other (1234:5678)\n : other");};
    rejects([&] {replaced.attach({});}, "未提交挂载");
    replaced.reports.list = [](Millis) {return string("3-2 : Phone (18d1:4ee7)\n");};
    rejects([&] {replaced.attach({});}, "未提交挂载");
    replaced.reports.list = [](Millis) {return listing("3-2");};
    rejects([&] {connect_selected({device},replaced.reports,[]{throw runtime_error("offline");},{});}, "offline");
    expect(!replaced.changes, "imported invalid identity");

    Driver absent;
    absent.reports.list = [](Millis)->string { throw runtime_error("unavailable"); };
    rejects([&] {absent.attach({});}, "未提交挂载");
    expect(!absent.changes && absent.time.time_since_epoch()==15s, "absent source was mounted");
    Driver timed;
    rejects([&] {timed.attach([](const Args&){return "03";});}, "未能确认挂载");
    expect(timed.changes==1, "automatically retried after timeout");
    for (auto bad : {"", "0", "256", "Port 3", "-1"}) {
        Driver bad_port;
        rejects([&] {bad_port.attach([&](const Args&){return bad;});}, "挂载端口");
        expect(bad_port.changes==1, "replayed invalid import receipt");
    }
    Driver wrong;
    rejects([&] {wrong.attach([&](const Args&){wrong.rows.push_back(mount(pc,5));return "1";});}, "挂载端口");
    Driver broken;
    auto error = mount();
    error["enumeration"] = {{"state","failed"},{"code",43},{"repairable",true}};
    rejects([&] {broken.attach([&](const Args&){broken.rows.push_back(error);return "1";});}, "Windows 错误 43");
    expect(broken.changes==1, "retried failed port");
    Driver failed;
    rejects([&] {failed.attach([](const Args&)->string{throw runtime_error("busy");});}, "busy");
    expect(failed.changes==1, "replayed failed command");
}

void release() {
    Driver d;
    d.rows = Json::array({mount(),mount(second,2)});
    auto target = Selection::mounted(d.rows[0]);
    int reads = 0;
    d.reports.ports = [&](Millis) {
        if (++reads==3) throw runtime_error("temporary driver failure");
        if (reads==4) d.rows.erase(0);
        return d.rows;
    };
    const auto rows = disconnect(target,d.reports,[&](const Args& args) {
        ++d.changes;
        expect(args == Args{"detach","--port","1"}, "unexpected detach target");
        return string();
    });
    expect(rows.size()==1 && rows[0]["host"]==second && d.changes==1 && reads==4, "other mount disturbed");
    expect(disconnect(target,d.reports,{})==rows, "detached absent mount");
    Driver unreadable;
    unreadable.reports.ports = [](Millis)->Json { throw runtime_error("unknown status"); };
    rejects([&] {disconnect(target,unreadable.reports,{});}, "unknown status");
    d.rows[0]["port"] = 1;
    rejects([&] {disconnect(target,d.reports,{});}, "端口已变化");
    d.rows[0] = mount(pc,3);
    rejects([&] {disconnect(target,d.reports,{});}, "端口已变化");
    d.rows[0] = mount();
    d.rows[0]["vidPid"] = "ffff:1234";
    rejects([&] {disconnect(target,d.reports,{});}, "端口已变化");
    d.rows[0] = mount();
    rejects([&] {disconnect(target,d.reports,[&](const Args&){++d.changes;return string();});}, "无法确认");
    expect(d.changes==2, "reissued detach");
    const auto empty = disconnect(std::nullopt,d.reports,[&](const Args& args)->string {
        expect(args==Args{"detach","--all"}, "detach all arguments");
        ++d.changes;
        d.rows.clear();
        throw runtime_error("driver already released");
    });
    expect(d.changes==3 && empty.empty(), "missing detach readback");
    d.rows.push_back(mount());
    rejects([&] {disconnect(std::nullopt,d.reports,[&](const Args&){++d.changes;return string();});}, "无法确认");
    expect(d.changes==4, "detach all retried after timeout");
}

void sessions() {
    Session ready;
    expect(ready.begin(false),"initialization");
    ready.complete(false,{});
    ready.ensure_ready();
    expect(ready.status()["ready"]==true && !ready.begin(false), "duplicate initialization");
    Session session;
    expect(session.begin(false) && !session.begin(false), "parallel startup");
    session.complete(false,"denied");
    rejects([&]{session.ensure_ready();}, "denied");
    expect(session.begin(false), "startup retry not possible");
    expect(session.begin(true), "close during startup");
    session.complete(false,{});
    expect(session.status()["phase"]=="closing", "late startup changed phase");
    session.complete(true,"denied");
    expect(session.status()["phase"]=="failed" && session.begin(true), "lost close failure");
    session.complete(true,{});
    expect(!session.begin(false) && !session.begin(true), "reopened closed session");

    string id = "7f829e73-c6c4-411c-884e-28cf38ce719e";
    Json row{{"BusId",nullptr},{"Description","unplugged"},{"InstanceId","USB\\sample"},{"PersistedGuid",id}};
    auto state = [&] {return Json{{"Devices",Json::array({row,row})}}.dump();};
    expect(bindings(state())==Grants{id}, "lost unplugged grant");
    row["PersistedGuid"] = "invalid";
    rejects([&] {bindings(state());});
    row["PersistedGuid"] = nullptr;
    row["ClientIPAddress"] = pc;
    rejects([&] {bindings(state());});
    rejects([] {bindings("{}");});
    Grants targets{"1","2","3","4","5","6"}, remaining=targets;
    remaining.insert("new after UAC");
    auto read = [&] {return remaining;};
    rejects([&] {revoke(targets,read,[&](const string& guid) {
        if (guid=="2") throw runtime_error("refused");
        remaining.erase(guid);
    });}, "refused");
    expect(remaining==Grants{"2","new after UAC"}, "revocation did not stay scoped");
    revoke(targets,read,[&](const string& guid) {remaining.erase(guid);});
    expect(remaining==Grants{"new after UAC"}, "new permission revoked");
}
}

void test_usb() {
    records();
    imports();
    release();
    sessions();
}
}

#ifdef USBLINK_USB_STANDALONE
#include <iostream>
int main() {
    try { ubl::test_usb(); }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "USB workflow tests passed\n";
}
#endif

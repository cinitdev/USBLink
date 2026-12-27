#include <openssl/evp.h>
#include <openssl/x509.h>
#include "network.hpp"
#include "system.hpp"
#include <memory>

namespace ubl {
namespace {
void check(bool pass, const char* reason) {
    if (!pass) throw std::runtime_error(reason);
}

template<class F> void rejects(F operation) {
    try { operation(); } catch (const std::exception&) { return; }
    throw std::runtime_error("invalid network data accepted");
}

std::string as_hex(std::string_view data) {
    constexpr auto digits = "0123456789abcdef";
    std::string result;
    for (unsigned char ch : data) {
        result += digits[ch >> 4];
        result += digits[ch & 15];
    }
    return result;
}

void pairing_vectors() {
    using namespace net;
    auto profile = Profile::create();
    auto encoded = profile.encode();
    check(encoded.starts_with("USBLINK1-") && encoded.find('=') == encoded.npos, "pairing format");
    check(Profile::decode(" " + encoded + "\n").encode() == encoded, "pairing code changed");
    check(profile.serialize().starts_with(R"({"version":1,"network_name":"usblink-)"), "key ordering");
    rejects([] { Profile::decode("USBLINK1-malformed"); });
    rejects([&] { Profile::decode(encoded + '='); });
    for (auto invalid : {"tcp://bad:0", "ws://bad:65536", "https://bad:443"}) {
        profile.relay = invalid;
        rejects([&] { Profile::decode(profile.encode()); });
    }
    for (auto valid : {"tailscale", "udp://foo:1", "tcp://public.easytier.top:11010", "wg://foo:65535/"}) {
        profile.relay = valid;
        check(Profile::decode(profile.encode()).relay == valid, "relay changed during migration");
    }
    // Independent compatibility vectors shared with Android PresenceTestMain.
    profile.secret = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    auto keys = profile.tokens();
    check(as_hex(keys.presence) == "7e9a8a4e70233fa17d8b20a9cac62f594b4993e08b93b86ef7cf0ecfac3911e9",
          "Android application key");
    std::string challenge;
    for (char i=0; i<16; ++i) challenge += i;
    auto tag = mac(keys.presence, "USBLink presence request v1", challenge);
    check(as_hex(tag) == "ed02256e94319d33347f2bfd42b3c26fff1fbb340ed2694fe1a2e07ed6f5c9eb", "Android request HMAC");
    auto response = mac(keys.presence, "USBLink presence response v1", challenge, "\x05");
    check(as_hex(response) == "d07cecc77d74e12e65581e052bfc3f85543aaf511f3fb2a7c5fbb4de4a416af0",
          "Android response HMAC");
    check(!matches(response, mac(keys.presence, "USBLink presence response v1", challenge, "\x01")),
          "changed phase authenticated");
    check(!matches(response, mac(keys.presence, "USBLink presence response v1", nonce(), "\x05")),
          "old challenge reused");
    check(!matches(tag, mac(keys.metadata, "USBLink presence request v1", challenge)), "authentication domains mixed");
}

void identity_round_trip() {
    using namespace net;
    auto generated = Identity::generate();
    auto restored = Identity::restore(generated.private_key);
    check(restored.fingerprint() == generated.fingerprint() && restored.fingerprint().size() == 64,
          "existing computer approval lost");
    rejects([] { Identity::restore(std::string(32, 0)); });
    rejects([] { Identity::restore(std::string(31, 1)); });
    const std::string challenge(16,'\x09'), ports("\x01\x02\x0c\xa8",4);
    auto [payload,sig] = restored.proof(challenge, ports, "测试电脑", "10.0.0.2", "10.0.0.3", 1);
    auto message = std::string("USBLink computer response v1") + '\0' + challenge + ports + payload;
    const auto* data = reinterpret_cast<const unsigned char*>(restored.public_der.data());
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> pub(
        d2i_PUBKEY(nullptr, &data, static_cast<long>(restored.public_der.size())), EVP_PKEY_free);
    check(pub && EVP_PKEY_is_a(pub.get(), "EC") && EVP_PKEY_get_bits(pub.get()) == 256, "public key DER mismatch");
    auto verify = [&](const std::string& text) {
        std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
        return ctx && EVP_DigestVerifyInit(ctx.get(), nullptr, EVP_sha256(), nullptr, pub.get()) == 1 &&
            EVP_DigestVerify(ctx.get(), reinterpret_cast<const unsigned char*>(sig.data()), sig.size(),
                             reinterpret_cast<const unsigned char*>(text.data()), text.size()) == 1;
    };
    check(verify(message) && !verify(message + "!"), "computer identity proof");
    // Optional cross-language check with the module's SharingAccessTestMain.
    // Only the test identity's public payload and its signature leave memory.
    wchar_t file[32768];
    DWORD n = GetEnvironmentVariableW(L"USBLINK_IDENTITY_FIXTURE", file, DWORD(std::size(file)));
    if (n && n < std::size(file))
        atomic_write(file, Json{{"payload",encode64(payload)},{"signature",encode64(sig)}}.dump());
}

void session_observations() {
    using namespace net;
    const auto key = std::string(32, '\x07');
    auto challenge = nonce();
    int calls = 0;
    auto read_transport = [&] { ++calls; return char(2); };
    const auto owner = observation_reply(key, '5', challenge, {},
        mac(key, "USBLink desktop owner request v1", challenge), 1, read_transport);
    check(owner.size() == 49 && owner[16] == 1 && calls == 0, "desktop owner framing");
    check(matches(owner.substr(17), mac(key, "USBLink desktop owner response v1", challenge,
          owner.substr(0,17))), "desktop owner tag");
    std::string ports("\xc7\x39\x0c\xa8", 4); // 51001 -> 3240
    auto tag = mac(key, "USBLink desktop transport request v1", challenge, ports);
    auto output = observation_reply(key, '6', challenge, ports, tag, 1, read_transport);
    check(calls == 1 && output.size() == 50 && output.substr(0,17) == owner.substr(0,17) &&
          output[17] == 2, "desktop owner changed inside the process");
    check(matches(output.substr(18), mac(key, "USBLink desktop transport response v1", challenge,
          ports + output.substr(0,18))), "transport response tag");
    check(observation_reply(key, '6', nonce(), ports, tag, 1, read_transport).empty(), "stale nonce");
    ports[0] ^= 1;
    check(observation_reply(key, '6', challenge, ports, tag, 1, read_transport).empty() && calls == 1,
          "changed source port triggered transport lookup");
    check(observation_reply(key, '3', challenge, {}, owner.substr(17), 1, read_transport).empty(),
          "reflected response");
}

void network_components() {
    const auto root = std::filesystem::temp_directory_path() / win::guid();
    check(std::filesystem::create_directory(root), "unable to isolate component test");
    const auto file = root / L"网络 component.bin";
    const std::string expected("sealed\0bytes", 12);
    net::stage_component(file, expected);
    check(read_file(file) == expected, "missing component was not restored");
    {
        // Deny delete/replacement. An identical component must remain usable
        // while an already running network process holds it open.
        win::Handle reader(CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
        check(bool(reader), "unable to lock test component");
        net::stage_component(file, expected);
    }
    atomic_write(file, std::string(expected.size(), '\0'));
    net::stage_component(file, expected);
    check(read_file(file) == expected, "same-length corruption was not repaired");
    atomic_write(file, "old");
    net::stage_component(file, expected);
    check(read_file(file) == expected, "older component was not updated");
    rejects([&] { net::stage_component(root, expected); });
    rejects([&] { net::stage_component(file, ""); });
    std::filesystem::remove(file);
    std::filesystem::remove(root);
}

void peer_validation() {
    using namespace net;
    Json snapshot{{"ip","127.62.0.1"}, {"address",""}, {"lan",true}, {"backend","Running"}, {"peers",Json::array()}};
    for (int i = 1; i <= 80; ++i) snapshot["peers"].push_back(Json{
        {"name","Phone"}, {"id",std::to_string(i)}, {"ip","127.62.1." + std::to_string(i)}, {"path","lan"}});
    check(validate_snapshot(snapshot.dump())["peers"].size() == 80, "member limit");
    for (auto addr : {"127.62.0.1", "127.62.1.2", "127.0.0.1", "127.224.0.1", "192.168.0.1"}) {
        snapshot["peers"][0]["ip"] = addr;
        rejects([&] { validate_snapshot(snapshot.dump()); });
    }
    for (int phase = -1; phase <= 12; ++phase) {
        auto health = summarize(phase, true);
        check(health["online"] == (phase >= 0 && phase <= 11 && phase != 2), "presence phase");
        check(health["usbReady"] == (phase == 1 || phase == 9), "transport capability");
        check(summarize(phase,false)["usbReady"] == false, "unavailable transport");
    }
    auto exported = Json{{"bus_id","99-1"}, {"vid_pid","18d1:4ee7"}, {"name","Phone"},
        {"path","/usblink/experimental/adb/37b37572-670a-4e2b-81a2-6d1c9e093d71"}};
    check(parse_export(exported.dump()) == exported, "USB export");
    exported["path"] = "/other";
    rejects([&] { parse_export(exported.dump()); });
    Json devices = Json::array({Json{{"busId","1-1"}, {"vidPid","01a0:beef"}, {"name","Generic"}}});
    apply_names(devices, Json::array({Json{{"bus_id","1-1"}, {"vid_pid","01A0:BEEF"}, {"name","K40\n"}}}));
    check(devices[0]["name"] == "Generic", "unsafe source name");
    apply_names(devices, Json::array({Json{{"bus_id","1-1"}, {"vid_pid","01A0:BEEF"}, {"name","K40"}}}));
    check(devices[0]["name"] == "K40" && devices[0]["friendlyName"] == true, "missing source name");
}

void sharing_state() {
    using namespace net;
    Json info{{"enabled",true}, {"elapsedMs",42}, {"remainingMs",-1}, {"limitMinutes",0}, {"access","unrestricted"}};
    check(parse_share(info.dump())["occupancy"].is_null(), "old module metadata");
    info["remainingMs"] = 12345;
    auto local = std::string(64, 'a');
    for (auto state : {"connecting","connected","releasing"}) {
        info["occupancy"] = Json{{"state",state},{"computerId",local},{"computerName","工作电脑"}};
        auto owner = parse_share(info.dump())["occupancy"];
        check(occupied(owner,local).empty(), "manual recovery by owner");
        check(occupied(owner,"other").find("工作电脑") != std::string::npos, "missing owner");
    }
    info["occupancy"]["computerId"] = "bogus";
    auto bad = parse_share(info.dump())["occupancy"];
    check(bad["computerName"].is_null() && !occupied(bad,local).empty(), "unverified owner");
    info["occupancy"]["state"] = "future";
    check(!occupied(parse_share(info.dump())["occupancy"], local).empty(), "unknown state");
    info["occupancy"]["state"] = "free";
    check(occupied(parse_share(info.dump())["occupancy"], local).empty(), "free phone");
    info["remainingMs"] = -2;
    rejects([&] { parse_share(info.dump()); });
}
}

void test_network() {
    pairing_vectors();
    identity_round_trip();
    session_observations();
    network_components();
    peer_validation();
    sharing_state();
}
}

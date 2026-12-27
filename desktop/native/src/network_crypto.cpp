#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include "network.hpp"
#include <memory>
#include <regex>

namespace ubl::net {
namespace {
using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
constexpr std::string_view prefix = "USBLINK1-";
constexpr auto relay = "tcp://183.230.36.171:11010";

std::string bytes(size_t count) {
    std::string result(count, '\0');
    if (RAND_bytes(reinterpret_cast<unsigned char*>(result.data()), static_cast<int>(count)) != 1)
        throw std::runtime_error("无法获取安全随机数");
    return result;
}

std::string hex(const std::string& binary) {
    constexpr auto digits = "0123456789abcdef";
    std::string out;
    out.reserve(binary.size() * 2);
    for (unsigned char b : binary) {
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 15]);
    }
    return out;
}

std::string hash(const std::string& s) {
    std::string out(32, '\0');
    if (EVP_Digest(s.data(), s.size(), reinterpret_cast<unsigned char*>(out.data()),
                   nullptr, EVP_sha256(), nullptr) != 1)
        throw std::runtime_error("无法计算 SHA-256");
    return out;
}

std::string url64(std::string_view data) {
    auto result = encode64(data);
    while (result.ends_with('=')) result.pop_back();
    for (auto& c : result) {
        if (c == '+') c = '-';
        else if (c == '/') c = '_';
    }
    return result;
}

// Existing computer-identity.dat holds a DPAPI-protected 32-byte P-256
// private scalar. An RFC 5915 ECPrivateKey with named curve prime256v1 lets
// OpenSSL recover exactly the same public key and Android approval identity.
Key import_key(const std::string& secret) {
    if (secret.size() != 32) throw std::runtime_error("电脑身份文件损坏");
    auto encoded = std::string("\x30\x31\x02\x01\x01\x04\x20") + secret
                 + "\xa0\x0a\x06\x08\x2a\x86\x48\xce\x3d\x03\x01\x07";
    const auto* data = reinterpret_cast<const unsigned char*>(encoded.data());
    Key key(d2i_AutoPrivateKey(nullptr, &data, static_cast<long>(encoded.size())), EVP_PKEY_free);
    OPENSSL_cleanse(encoded.data(), encoded.size());
    using Context = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;
    Context context(key ? EVP_PKEY_CTX_new(key.get(), nullptr) : nullptr, EVP_PKEY_CTX_free);
    if (!context || EVP_PKEY_private_check(context.get()) != 1 ||
        EVP_PKEY_pairwise_check(context.get()) != 1)
        throw std::runtime_error("电脑身份私钥无效，未替换原身份");
    return key;
}
}

std::string encode64(std::string_view data) {
    std::string out(4 * ((data.size() + 2) / 3) + 1, '\0');
    int len = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(out.data()),
        reinterpret_cast<const unsigned char*>(data.data()), static_cast<int>(data.size()));
    if (len < 0) throw std::runtime_error("无法编码网络数据");
    out.resize(len);
    return out;
}

std::string nonce() { return bytes(16); }

std::string mac(const std::string& key, const std::string& domain,
                const std::string& challenge, const std::string& data) {
    const auto text = domain + '\0' + challenge + data;
    std::string result(32, '\0');
    size_t length = 0;
    if (key.size() != 32 || challenge.size() != 16 ||
        !EVP_Q_mac(nullptr, "HMAC", nullptr, "SHA256", nullptr, key.data(), key.size(),
                   reinterpret_cast<const unsigned char*>(text.data()), text.size(),
                   reinterpret_cast<unsigned char*>(result.data()), result.size(), &length)
        || length != result.size())
        throw std::runtime_error("会话认证失败");
    return result;
}

bool matches(const std::string& expected, const std::string& supplied) {
    return expected.size() == supplied.size() &&
           CRYPTO_memcmp(expected.data(), supplied.data(), expected.size()) == 0;
}

Profile Profile::create() {
    auto key = hex(bytes(32));
    return {"usblink-" + key.substr(0, 12), key, net::relay};
}

Profile Profile::parse(const std::string& text) {
    static const std::regex network("^usblink-[0-9a-f]{12}$");
    static const std::regex key("^[0-9a-f]{64}$");
    static const std::regex endpoint(R"(^(tcp|udp|ws|wss|wg|quic)://[a-zA-Z0-9.-]+:([0-9]{1,5})/?$)");
    const auto value = Json::parse(text, nullptr, false);
    if (!value.is_object() || !value.contains("version") ||
        !value.at("version").is_number_integer() || value.at("version") != 1)
        throw std::runtime_error("无效的 USBLink 配对信息");
    Profile p;
    try {
        p = {value.at("network_name").get<std::string>(), value.at("network_secret").get<std::string>(),
             value.at("relay").get<std::string>()};
    } catch (const Json::exception&) {
        throw std::runtime_error("配对码内容不正确");
    }
    if (!std::regex_match(p.name, network) || !std::regex_match(p.secret, key))
        throw std::runtime_error("配对码不是有效的 USBLink 网络");
    // This field is kept solely for round trips. No legacy relay is contacted.
    if (p.relay != "tailscale") {
        std::smatch parts;
        if (p.relay.size() > 260 || !std::regex_match(p.relay, parts, endpoint) ||
            std::stoi(parts[2].str()) < 1 || std::stoi(parts[2].str()) > 65535)
            throw std::runtime_error("中继地址格式无效");
    }
    return p;
}

Profile Profile::decode(const std::string& code) {
    const auto begin = code.find_first_not_of(" \t\r\n");
    const auto end = code.find_last_not_of(" \t\r\n");
    if (begin == std::string::npos || code.size() > 2048 || code.compare(begin, prefix.size(), prefix) != 0)
        throw std::runtime_error("配对码格式不正确");
    auto body = code.substr(begin + prefix.size(), end + 1 - begin - prefix.size());
    if (body.empty() || body.size() % 4 == 1) throw std::runtime_error("配对码长度错误");
    auto encoded = body;
    for (auto& c : encoded) {
        if (c == '-') c = '+';
        else if (c == '_') c = '/';
    }
    auto padding = (4 - encoded.size() % 4) % 4;
    encoded.append(padding, '=');
    std::string decoded(encoded.size(), '\0');
    int size = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(decoded.data()),
                 reinterpret_cast<const unsigned char*>(encoded.data()), static_cast<int>(encoded.size()));
    if (size <= static_cast<int>(padding)) throw std::runtime_error("配对码格式不正确");
    decoded.resize(size - padding);
    if (url64(decoded) != body) throw std::runtime_error("配对码格式不正确");
    return parse(decoded);
}

std::string Profile::serialize() const {
    return nlohmann::ordered_json{{"version", 1}, {"network_name", name},
                                  {"network_secret", secret}, {"relay", relay}}.dump();
}

std::string Profile::encode() const { return std::string(prefix) + url64(serialize()); }

Keys Profile::tokens() const {
    return {hash(std::string("USBLink application presence v1") + '\0' + secret),
            hash(std::string("USBLink device metadata v1") + '\0' + secret)};
}

Identity Identity::restore(std::string secret) {
    auto key = import_key(secret);
    int length = i2d_PUBKEY(key.get(), nullptr);
    if (length <= 0 || length > 128) throw std::runtime_error("无法读取电脑身份公钥");
    std::string der(length, '\0');
    auto* pos = reinterpret_cast<unsigned char*>(der.data());
    if (i2d_PUBKEY(key.get(), &pos) != length) throw std::runtime_error("无法编码电脑身份公钥");
    return {std::move(der), std::move(secret)};
}

Identity Identity::generate() {
    Key key(EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "prime256v1"), EVP_PKEY_free);
    BIGNUM* secret = nullptr;
    if (!key || !EVP_PKEY_get_bn_param(key.get(), OSSL_PKEY_PARAM_PRIV_KEY, &secret))
        throw std::runtime_error("无法创建电脑身份");
    std::string scalar(32, '\0');
    int n = BN_bn2binpad(secret, reinterpret_cast<unsigned char*>(scalar.data()), 32);
    BN_clear_free(secret);
    if (n != 32) throw std::runtime_error("无法保存电脑身份");
    return restore(std::move(scalar));
}

std::string Identity::sign(const std::string& text) const {
    auto key = import_key(private_key);
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    std::string result(80, '\0');
    size_t length = result.size();
    if (!ctx || EVP_DigestSignInit(ctx.get(), nullptr, EVP_sha256(), nullptr, key.get()) != 1 ||
        EVP_DigestSign(ctx.get(), reinterpret_cast<unsigned char*>(result.data()), &length,
                       reinterpret_cast<const unsigned char*>(text.data()), text.size()) != 1)
        throw std::runtime_error("无法签署电脑身份");
    result.resize(length);
    return result;
}

std::string Identity::fingerprint() const { return hex(hash(public_der)); }

std::pair<std::string, std::string> Identity::proof(
    const std::string& challenge, const std::string& ports, const std::string& name,
    const std::string& desktop, const std::string& phone, int phase) const {
    auto payload = Json{{"key",encode64(public_der)},{"name",name},
                        {"desktop",desktop},{"phone",phone},{"phase",phase}}.dump();
    auto signature = sign(std::string("USBLink computer response v1") + '\0' + challenge + ports + payload);
    return {std::move(payload), std::move(signature)};
}

const Identity& identity() {
    static const Identity current = [] {
        const auto path = app_root() / "computer-identity.dat";
        if (std::filesystem::exists(path)) return Identity::restore(unprotect(read_file(path)));
        auto generated = Identity::generate();
        atomic_write(path, protect(generated.private_key));
        return generated;
    }();
    return current;
}
}

std::string ubl::computer_identity() { return net::identity().fingerprint(); }

#include "ai/crypto.hpp"
#include "ai/utils.hpp"
#include "crypto_detail.hpp"
#include <sstream>
#include <iomanip>
#include <random>
#include <cstring>
#include <limits>
#include <unistd.h>

namespace ai::crypto {

namespace {

const std::string kEncV1Prefix = "enc:v1:";
const std::string kEncV2Prefix = "enc:v2:";
const std::string kEncV3Prefix = "enc:v3:";
const std::string kLegacySalt = "ai_cli_sec_salt_2026";
constexpr int kIterations = 20000;
constexpr size_t kSaltSize = 16;
constexpr size_t kNonceSize = 12;
constexpr size_t kTagSize = 32;
constexpr size_t kDerivedSize = 64;

// Device-bound obfuscation, not protection against a local attacker: the machine
// key derives from /etc/machine-id, which anything on the same machine can read.
// An OS keyring (libsecret/Keychain/DPAPI) is the real fix.
std::string get_host_id() {
    std::string id;
    if (utils::read_file("/etc/machine-id", id) && !utils::trim(id).empty()) return utils::trim(id);
    if (utils::read_file("/var/lib/dbus/machine-id", id) && !utils::trim(id).empty()) return utils::trim(id);
    char host[256] = {0};
    if (gethostname(host, sizeof(host) - 1) == 0) id += host;
    id += ":" + utils::get_home_dir();
    return id.empty() ? "fallback_ai_device_id" : id;
}

void random_bytes(std::vector<uint8_t>& out, size_t count) {
    std::random_device rd;
    out.clear();
    out.reserve(count);
    while (out.size() < count) {
        uint32_t value = rd();
        for (int shift = 24; shift >= 0 && out.size() < count; shift -= 8) {
            out.push_back(static_cast<uint8_t>((value >> shift) & 0xFF));
        }
    }
}

void append_be32(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>((value >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((value >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(value & 0xFF));
}

std::vector<uint8_t> legacy_keystream(const std::vector<uint8_t>& key,
                                      const std::vector<uint8_t>& nonce, size_t len) {
    std::vector<uint8_t> stream;
    uint32_t counter = 0;
    while (stream.size() < len) {
        std::string seed(key.begin(), key.end());
        seed.append(reinterpret_cast<const char*>(nonce.data()), nonce.size());
        const uint32_t be = counter;
        seed.append(reinterpret_cast<const char*>(&be), sizeof(be));
        auto block = sha256_bytes(seed);
        stream.insert(stream.end(), block.begin(), block.end());
        ++counter;
    }
    stream.resize(len);
    return stream;
}

std::vector<uint8_t> derive_v2_keys(const std::vector<uint8_t>& salt) {
    auto machine_key = get_machine_key();
    return pbkdf2_sha256(machine_key, salt, kIterations, kDerivedSize);
}

std::vector<uint8_t> hkdf_sha256(const std::vector<uint8_t>& ikm,
                                 const std::vector<uint8_t>& salt,
                                 const std::string& info, size_t length) {
    auto prk = hmac_sha256(ikm, salt);
    std::vector<uint8_t> okm;
    std::vector<uint8_t> previous;
    uint8_t counter = 1;
    while (okm.size() < length) {
        std::vector<uint8_t> input = previous;
        input.insert(input.end(), info.begin(), info.end());
        input.push_back(counter++);
        previous = hmac_sha256(prk, input);
        okm.insert(okm.end(), previous.begin(), previous.end());
    }
    okm.resize(length);
    return okm;
}

std::vector<uint8_t> derive_v3_keys(const std::vector<uint8_t>& salt) {
    auto machine_key = get_machine_key();
    return hkdf_sha256(machine_key, salt, "ai-cli-v3-key", kDerivedSize);
}

std::vector<uint8_t> v2_keystream(const std::vector<uint8_t>& enc_key,
                                  const std::vector<uint8_t>& nonce, size_t len) {
    std::vector<uint8_t> stream;
    uint32_t counter = 0;
    while (stream.size() < len) {
        std::vector<uint8_t> input = nonce;
        append_be32(input, counter++);
        auto block = hmac_sha256(enc_key, input);
        stream.insert(stream.end(), block.begin(), block.end());
    }
    stream.resize(len);
    return stream;
}

std::vector<uint8_t> xor_bytes(const std::vector<uint8_t>& data,
                               const std::vector<uint8_t>& keystream) {
    std::vector<uint8_t> out(data.size());
    for (size_t i = 0; i < data.size(); ++i) {
        out[i] = static_cast<uint8_t>(data[i] ^ keystream[i]);
    }
    return out;
}

std::vector<uint8_t> to_bytes(const std::string& text) {
    return std::vector<uint8_t>(text.begin(), text.end());
}

std::string to_string(const std::vector<uint8_t>& bytes) {
    return std::string(bytes.begin(), bytes.end());
}

} // namespace

std::string sha256_hex(const std::string& input) {
    auto b = sha256_bytes(input);
    std::ostringstream ss;
    for (uint8_t byte : b) ss << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(byte);
    return ss.str();
}

std::vector<uint8_t> pbkdf2_sha256(const std::vector<uint8_t>& password,
                                   const std::vector<uint8_t>& salt,
                                   int iterations, size_t length) {
    std::vector<uint8_t> out;
    if (iterations <= 0 || length == 0) return out;
    uint32_t blocks = static_cast<uint32_t>((length + 31) / 32);
    out.reserve(static_cast<size_t>(blocks) * 32);
    for (uint32_t block = 1; block <= blocks; ++block) {
        std::vector<uint8_t> input = salt;
        append_be32(input, block);
        uint8_t u[32];
        uint8_t t[32];
        detail::hmac_sha256_raw(password.data(), password.size(), input.data(), input.size(), u);
        std::memcpy(t, u, sizeof(t));
        for (int i = 1; i < iterations; ++i) {
            uint8_t next[32];
            detail::hmac_sha256_raw(password.data(), password.size(), u, sizeof(u), next);
            std::memcpy(u, next, sizeof(u));
            for (size_t j = 0; j < sizeof(t); ++j) t[j] = static_cast<uint8_t>(t[j] ^ u[j]);
        }
        out.insert(out.end(), t, t + sizeof(t));
    }
    out.resize(length);
    return out;
}

std::vector<uint8_t> get_machine_key() {
    return sha256_bytes(get_host_id() + ":" + kLegacySalt);
}

bool is_encrypted(const std::string& text) {
    return utils::starts_with(text, kEncV1Prefix) || utils::starts_with(text, kEncV2Prefix) ||
           utils::starts_with(text, kEncV3Prefix);
}

bool is_v1_encrypted(const std::string& text) {
    return utils::starts_with(text, kEncV1Prefix);
}

std::string encrypt_key(const std::string& plaintext) {
    if (plaintext.empty() || is_encrypted(plaintext)) return plaintext;

    std::vector<uint8_t> salt, nonce;
    random_bytes(salt, kSaltSize);
    random_bytes(nonce, kNonceSize);

    auto keys = derive_v3_keys(salt);
    std::vector<uint8_t> enc_key(keys.begin(), keys.begin() + 32);
    std::vector<uint8_t> mac_key(keys.begin() + 32, keys.end());

    auto plaintext_bytes = to_bytes(plaintext);
    auto cipher = xor_bytes(plaintext_bytes, v2_keystream(enc_key, nonce, plaintext_bytes.size()));

    std::vector<uint8_t> mac_input = salt;
    mac_input.insert(mac_input.end(), nonce.begin(), nonce.end());
    mac_input.insert(mac_input.end(), cipher.begin(), cipher.end());
    auto tag = hmac_sha256(mac_key, mac_input);

    std::vector<uint8_t> payload = salt;
    payload.insert(payload.end(), nonce.begin(), nonce.end());
    payload.insert(payload.end(), cipher.begin(), cipher.end());
    payload.insert(payload.end(), tag.begin(), tag.end());
    return kEncV3Prefix + base64_encode(payload);
}

std::string decrypt_payload(const std::string& ciphertext, const std::string& prefix,
                            const std::vector<uint8_t>& keys) {
    auto payload = base64_decode(ciphertext.substr(prefix.size()));
    if (payload.size() < kSaltSize + kNonceSize + kTagSize) return "";

    std::vector<uint8_t> salt(payload.begin(), payload.begin() + kSaltSize);
    std::vector<uint8_t> nonce(payload.begin() + kSaltSize, payload.begin() + kSaltSize + kNonceSize);
    std::vector<uint8_t> cipher(payload.begin() + kSaltSize + kNonceSize, payload.end() - kTagSize);
    std::vector<uint8_t> tag(payload.end() - kTagSize, payload.end());

    std::vector<uint8_t> enc_key(keys.begin(), keys.begin() + 32);
    std::vector<uint8_t> mac_key(keys.begin() + 32, keys.end());

    std::vector<uint8_t> mac_input = salt;
    mac_input.insert(mac_input.end(), nonce.begin(), nonce.end());
    mac_input.insert(mac_input.end(), cipher.begin(), cipher.end());
    if (!constant_time_equal(tag, hmac_sha256(mac_key, mac_input))) return "";

    return to_string(xor_bytes(cipher, v2_keystream(enc_key, nonce, cipher.size())));
}

std::string decrypt_key(const std::string& ciphertext) {
    if (ciphertext.empty()) return "";
    if (!is_encrypted(ciphertext)) return ciphertext;

    if (utils::starts_with(ciphertext, kEncV3Prefix)) {
        auto payload = base64_decode(ciphertext.substr(kEncV3Prefix.size()));
        if (payload.size() < kSaltSize) return "";
        std::vector<uint8_t> salt(payload.begin(), payload.begin() + kSaltSize);
        return decrypt_payload(ciphertext, kEncV3Prefix, derive_v3_keys(salt));
    }

    if (utils::starts_with(ciphertext, kEncV2Prefix)) {
        auto payload = base64_decode(ciphertext.substr(kEncV2Prefix.size()));
        if (payload.size() < kSaltSize) return "";
        std::vector<uint8_t> salt(payload.begin(), payload.begin() + kSaltSize);
        return decrypt_payload(ciphertext, kEncV2Prefix, derive_v2_keys(salt));
    }

    auto payload = base64_decode(ciphertext.substr(kEncV1Prefix.size()));
    if (payload.size() <= kNonceSize) return "";
    std::vector<uint8_t> nonce(payload.begin(), payload.begin() + kNonceSize);
    std::vector<uint8_t> cipher(payload.begin() + kNonceSize, payload.end());
    return to_string(xor_bytes(cipher, legacy_keystream(get_machine_key(), nonce, cipher.size())));
}

std::string upgrade_encryption(const std::string& text) {
    if (!is_encrypted(text) || utils::starts_with(text, kEncV3Prefix)) return text;
    std::string plaintext = decrypt_key(text);
    if (plaintext.empty()) return text;
    return encrypt_key(plaintext);
}

} // namespace ai::crypto

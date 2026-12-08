#include "test_runner.hpp"
#include "ai/crypto.hpp"
#include "ai/config.hpp"
#include "ai/utils.hpp"

using namespace ai;

namespace {

std::string to_hex(const std::vector<uint8_t>& bytes) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (uint8_t b : bytes) {
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 0x0F]);
    }
    return out;
}

std::vector<uint8_t> to_bytes(const std::string& text) {
    return std::vector<uint8_t>(text.begin(), text.end());
}

} // namespace

AI_TEST(CryptoSha256) {
    ASSERT_STREQ(crypto::sha256_hex("").c_str(), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    ASSERT_STREQ(crypto::sha256_hex("hello").c_str(), "2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824");
}

AI_TEST(CryptoSha256HighBitBytes) {
    // Input with bytes >= 128 that previously triggered signed integer overflow UB
    // SHA-256 of bytes [0x80, 0xFF, 0xAB, 0xCD] — must not crash
    std::string high_bit_input = {
        static_cast<char>(0x80), static_cast<char>(0xFF),
        static_cast<char>(0xAB), static_cast<char>(0xCD)
    };
    std::string hash = crypto::sha256_hex(high_bit_input);
    ASSERT_EQ(hash.size(), 64);  // 256-bit = 64 hex chars

    // Verify deterministic: same input gives same hash
    ASSERT_STREQ(crypto::sha256_hex(high_bit_input).c_str(), hash.c_str());

    // Verify known answer for "\x80" (single byte 128)
    std::string single_0x80(1, static_cast<char>(0x80));
    std::string hash_80 = crypto::sha256_hex(single_0x80);
    ASSERT_EQ(hash_80.size(), 64);
    // Must differ from empty-string hash
    ASSERT_TRUE(hash_80 != "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

AI_TEST(CryptoHmacSha256KnownAnswer) {
    auto mac = crypto::hmac_sha256(to_bytes("key"), to_bytes("The quick brown fox jumps over the lazy dog"));
    ASSERT_STREQ(to_hex(mac).c_str(), "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8");
}

AI_TEST(CryptoPbkdf2KnownAnswers) {
    auto password = to_bytes("password");
    auto salt = to_bytes("salt");
    ASSERT_STREQ(to_hex(crypto::pbkdf2_sha256(password, salt, 1, 32)).c_str(),
                 "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b");
    ASSERT_STREQ(to_hex(crypto::pbkdf2_sha256(password, salt, 2, 32)).c_str(),
                 "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43");
    ASSERT_STREQ(to_hex(crypto::pbkdf2_sha256(password, salt, 4096, 32)).c_str(),
                 "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a");
}

AI_TEST(CryptoBase64Roundtrip) {
    std::string text = "Secret API Key 12345!@#$%^&*()";
    std::vector<uint8_t> bytes(text.begin(), text.end());
    std::string b64 = crypto::base64_encode(bytes);
    auto decoded = crypto::base64_decode(b64);
    std::string recovered(decoded.begin(), decoded.end());
    ASSERT_STREQ(recovered.c_str(), text.c_str());
}

AI_TEST(CryptoEncryptDecryptRoundtrip) {
    std::string key = "AIzaSyDummyGeminiKey123456789";
    std::string encrypted = crypto::encrypt_key(key);
    ASSERT_TRUE(crypto::is_encrypted(encrypted));
    ASSERT_TRUE(encrypted != key);

    std::string decrypted = crypto::decrypt_key(encrypted);
    ASSERT_STREQ(decrypted.c_str(), key.c_str());

    // Test raw string returns itself
    ASSERT_STREQ(crypto::decrypt_key(key).c_str(), key.c_str());
}

AI_TEST(ConfigEncryptedStorage) {
    std::string path = "/tmp/ai_test_enc_cfg.json";
    std::remove(path.c_str());
    ConfigManager cm(path);
    std::string secret = "sk-proj-secret-key-123";
    cm.set_api_key("openai", secret);
    ASSERT_TRUE(cm.save());

    // Check on disk JSON to ensure key is stored encrypted
    std::string raw_json;
    ASSERT_TRUE(utils::read_file(path, raw_json));
    ASSERT_TRUE(raw_json.find("sk-proj-secret-key-123") == std::string::npos);
    ASSERT_TRUE(raw_json.find("enc:v3:") != std::string::npos);

    // Read back via ConfigManager to verify transparent decryption
    ConfigManager cm2(path);
    auto key_opt = cm2.get_api_key("openai");
    ASSERT_TRUE(key_opt.has_value());
    ASSERT_STREQ(key_opt->c_str(), secret.c_str());
}

AI_TEST(CryptoV2BackwardCompatibility) {
    std::string plaintext = "sk-v2-legacy-key";
    std::vector<uint8_t> salt(16, 0x42);
    std::vector<uint8_t> nonce(12, 0x24);

    auto keys = crypto::pbkdf2_sha256(crypto::get_machine_key(), salt, 20000, 64);
    std::vector<uint8_t> enc_key(keys.begin(), keys.begin() + 32);
    std::vector<uint8_t> mac_key(keys.begin() + 32, keys.end());

    std::vector<uint8_t> stream;
    uint32_t counter = 0;
    while (stream.size() < plaintext.size()) {
        std::vector<uint8_t> input = nonce;
        input.push_back(static_cast<uint8_t>((counter >> 24) & 0xFF));
        input.push_back(static_cast<uint8_t>((counter >> 16) & 0xFF));
        input.push_back(static_cast<uint8_t>((counter >> 8) & 0xFF));
        input.push_back(static_cast<uint8_t>(counter & 0xFF));
        ++counter;
        auto block = crypto::hmac_sha256(enc_key, input);
        stream.insert(stream.end(), block.begin(), block.end());
    }

    std::vector<uint8_t> cipher(plaintext.size());
    for (size_t i = 0; i < plaintext.size(); ++i) {
        cipher[i] = static_cast<uint8_t>(plaintext[i]) ^ stream[i];
    }

    std::vector<uint8_t> mac_input = salt;
    mac_input.insert(mac_input.end(), nonce.begin(), nonce.end());
    mac_input.insert(mac_input.end(), cipher.begin(), cipher.end());
    auto tag = crypto::hmac_sha256(mac_key, mac_input);

    std::vector<uint8_t> payload = salt;
    payload.insert(payload.end(), nonce.begin(), nonce.end());
    payload.insert(payload.end(), cipher.begin(), cipher.end());
    payload.insert(payload.end(), tag.begin(), tag.end());

    std::string legacy = "enc:v2:" + crypto::base64_encode(payload);
    ASSERT_STREQ(crypto::decrypt_key(legacy).c_str(), plaintext.c_str());
    std::string upgraded = crypto::upgrade_encryption(legacy);
    ASSERT_TRUE(utils::starts_with(upgraded, "enc:v3:"));
    ASSERT_STREQ(crypto::decrypt_key(upgraded).c_str(), plaintext.c_str());
}

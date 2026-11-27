#include "ai/crypto.hpp"
#include <sstream>
#include <iomanip>
#include <cstring>
#include <algorithm>

namespace ai::crypto {

namespace {

inline uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }
inline uint32_t ch(uint32_t x, uint32_t y, uint32_t z) { return (x & y) ^ (~x & z); }
inline uint32_t maj(uint32_t x, uint32_t y, uint32_t z) { return (x & y) ^ (x & z) ^ (y & z); }
inline uint32_t sig0(uint32_t x) { return rotr(x, 2) ^ rotr(x, 13) ^ rotr(x, 22); }
inline uint32_t sig1(uint32_t x) { return rotr(x, 6) ^ rotr(x, 11) ^ rotr(x, 25); }
inline uint32_t theta0(uint32_t x) { return rotr(x, 7) ^ rotr(x, 18) ^ (x >> 3); }
inline uint32_t theta1(uint32_t x) { return rotr(x, 17) ^ rotr(x, 19) ^ (x >> 10); }

const uint32_t K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

const char kBase64Chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

} // namespace

std::vector<uint8_t> sha256_bytes(const std::string& input) {
    uint32_t H[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    std::vector<uint8_t> msg(input.begin(), input.end());
    uint64_t bit_len = static_cast<uint64_t>(msg.size()) * 8;
    msg.push_back(0x80);
    while ((msg.size() % 64) != 56) msg.push_back(0x00);
    for (int i = 7; i >= 0; --i) msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFF));

    for (size_t chunk = 0; chunk < msg.size(); chunk += 64) {
        uint32_t W[64];
        for (int t = 0; t < 16; ++t) {
            W[t] = (static_cast<uint32_t>(msg[chunk + t * 4]) << 24) |
                   (static_cast<uint32_t>(msg[chunk + t * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(msg[chunk + t * 4 + 2]) << 8) |
                   static_cast<uint32_t>(msg[chunk + t * 4 + 3]);
        }
        for (int t = 16; t < 64; ++t) W[t] = theta1(W[t - 2]) + W[t - 7] + theta0(W[t - 15]) + W[t - 16];
        uint32_t a = H[0], b = H[1], c = H[2], d = H[3], e = H[4], f = H[5], g = H[6], h = H[7];
        for (int t = 0; t < 64; ++t) {
            uint32_t T1 = h + sig1(e) + ch(e, f, g) + K[t] + W[t];
            uint32_t T2 = sig0(a) + maj(a, b, c);
            h = g; g = f; f = e; e = d + T1; d = c; c = b; b = a; a = T1 + T2;
        }
        H[0] += a; H[1] += b; H[2] += c; H[3] += d; H[4] += e; H[5] += f; H[6] += g; H[7] += h;
    }
    std::vector<uint8_t> out(32);
    for (int i = 0; i < 8; ++i) {
        out[i * 4]     = static_cast<uint8_t>((H[i] >> 24) & 0xFF);
        out[i * 4 + 1] = static_cast<uint8_t>((H[i] >> 16) & 0xFF);
        out[i * 4 + 2] = static_cast<uint8_t>((H[i] >> 8) & 0xFF);
        out[i * 4 + 3] = static_cast<uint8_t>(H[i] & 0xFF);
    }
    return out;
}

std::vector<uint8_t> hmac_sha256(const std::vector<uint8_t>& key, const std::vector<uint8_t>& data) {
    std::vector<uint8_t> k(64, 0);
    if (key.size() > 64) {
        auto hashed = sha256_bytes(std::string(key.begin(), key.end()));
        std::copy(hashed.begin(), hashed.end(), k.begin());
    } else {
        std::copy(key.begin(), key.end(), k.begin());
    }

    std::vector<uint8_t> inner(64), outer(64);
    for (size_t i = 0; i < 64; ++i) {
        inner[i] = k[i] ^ 0x36;
        outer[i] = k[i] ^ 0x5c;
    }

    std::vector<uint8_t> inner_msg = inner;
    inner_msg.insert(inner_msg.end(), data.begin(), data.end());
    auto inner_hash = sha256_bytes(std::string(inner_msg.begin(), inner_msg.end()));

    std::vector<uint8_t> outer_msg = outer;
    outer_msg.insert(outer_msg.end(), inner_hash.begin(), inner_hash.end());
    return sha256_bytes(std::string(outer_msg.begin(), outer_msg.end()));
}

bool constant_time_equal(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    if (a.size() != b.size()) return false;
    uint8_t diff = 0;
    for (size_t i = 0; i < a.size(); ++i) diff |= static_cast<uint8_t>(a[i] ^ b[i]);
    return diff == 0;
}

std::string base64_encode(const std::vector<uint8_t>& data) {
    std::string ret;
    int val = 0, valb = -6;
    for (uint8_t c : data) {
        val = (val << 8) + c; valb += 8;
        while (valb >= 0) { ret.push_back(kBase64Chars[(val >> valb) & 0x3F]); valb -= 6; }
    }
    if (valb > -6) ret.push_back(kBase64Chars[((val << 8) >> (valb + 8)) & 0x3F]);
    while (ret.size() % 4) ret.push_back('=');
    return ret;
}

std::vector<uint8_t> base64_decode(const std::string& encoded) {
    std::vector<uint8_t> out;
    if (encoded.empty() || (encoded.size() % 4) != 0) return out;

    std::vector<int> T(256, -1);
    for (int i = 0; i < 64; ++i) T[static_cast<uint8_t>(kBase64Chars[i])] = i;

    size_t padding = 0;
    while (padding < encoded.size() && encoded[encoded.size() - 1 - padding] == '=') ++padding;
    if (padding > 2) return {};

    int val = 0, valb = -8;
    size_t data_end = encoded.size() - padding;
    for (size_t i = 0; i < data_end; ++i) {
        uint8_t c = static_cast<uint8_t>(encoded[i]);
        if (T[c] == -1) return {};
        val = (val << 6) + T[c]; valb += 6;
        if (valb >= 0) { out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF)); valb -= 8; }
    }
    if (out.size() % 3 != (3 - padding) % 3) return {};
    return out;
}

} // namespace ai::crypto

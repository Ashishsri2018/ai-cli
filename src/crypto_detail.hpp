#pragma once

#include <cstddef>
#include <cstdint>

namespace ai::crypto::detail {

void sha256_raw(const uint8_t* data, size_t length, uint8_t out[32]);
void hmac_sha256_raw(const uint8_t* key, size_t key_length,
                     const uint8_t* data, size_t data_length, uint8_t out[32]);

} // namespace ai::crypto::detail

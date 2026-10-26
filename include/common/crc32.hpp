// include/common/crc32.hpp
//
// Standard IEEE 802.3 CRC32 calculation.
// Polynomial: 0xEDB88320 (reversed representation of 0x04C11DB7).
//
// Provides fast lookup-table based calculation with no external dependencies (e.g. zlib).

#pragma once

#include <cstdint>
#include <cstddef>
#include <array>

namespace kv {

namespace detail {

constexpr std::array<uint32_t, 256> generate_crc32_table() {
    std::array<uint32_t, 256> table{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t crc = i;
        for (int j = 0; j < 8; ++j) {
            if (crc & 1) {
                crc = (crc >> 1) ^ 0xEDB88320u;
            } else {
                crc >>= 1;
            }
        }
        table[i] = crc;
    }
    return table;
}

inline constexpr auto CRC32_TABLE = generate_crc32_table();

} // namespace detail

// Compute CRC32 checksum over a buffer.
inline uint32_t crc32_compute(const void* data, std::size_t length, uint32_t initial = 0) {
    const auto* byte_data = static_cast<const uint8_t*>(data);
    uint32_t crc = ~initial;

    for (std::size_t i = 0; i < length; ++i) {
        uint8_t table_idx = static_cast<uint8_t>((crc ^ byte_data[i]) & 0xFF);
        crc = (crc >> 8) ^ detail::CRC32_TABLE[table_idx];
    }

    return ~crc;
}

} // namespace kv

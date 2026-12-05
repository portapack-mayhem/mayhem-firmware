#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ui::external_app::fileshare::protocol {

constexpr size_t PACKET_SIZE = 60;
constexpr size_t PAYLOAD_SIZE = 56;
constexpr size_t DATA_SIZE = 52;
constexpr uint8_t VERSION = 1;
constexpr uint8_t ANNOUNCE = 1;
constexpr uint8_t REQUEST = 2;
constexpr uint8_t DATA = 3;

inline uint32_t get_u32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

inline void put_u32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

inline uint8_t crc8(const uint8_t* p, size_t n) {
    uint8_t crc = 0;
    while (n--) {
        crc ^= *p++;
        for (uint8_t bit = 0; bit < 8; bit++)
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
    }
    return crc;
}

inline bool valid(const uint8_t* p, size_t n) {
    return p && n == PACKET_SIZE && p[0] == VERSION &&
           (p[2] == ANNOUNCE || p[2] == REQUEST || p[2] == DATA) &&
           crc8(p, PACKET_SIZE - 1) == p[PACKET_SIZE - 1];
}

inline void begin(std::array<uint8_t, PACKET_SIZE>& p, uint8_t tx_id, uint8_t type) {
    p.fill(0);
    p[0] = VERSION;
    p[1] = tx_id;
    p[2] = type;
}

inline void finish(std::array<uint8_t, PACKET_SIZE>& p) {
    p[PACKET_SIZE - 1] = crc8(p.data(), PACKET_SIZE - 1);
}

}  // namespace ui::external_app::fileshare::protocol

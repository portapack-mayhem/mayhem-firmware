#ifndef __WIFI_DSP_HPP__
#define __WIFI_DSP_HPP__

#include <cstddef>
#include <cstdint>

#include "complex.hpp"
#include "wifi_defs.hpp"

namespace wifi {

class BeaconDecoder {
   public:
    using BeaconCallback = void (*)(const BeaconPacket& pkt, void* ctx);

    uint8_t decode_burst(
        const complex8_t* samples,
        size_t count,
        uint8_t rx_channel,
        BeaconCallback cb,
        void* ctx);

   private:
    static constexpr size_t kMaxMacBytes = 768u;

    struct DemodState {
        const complex8_t* buf;
        size_t count;
        size_t pos;
        int32_t dc_i;
        int32_t dc_q;
        int32_t prev_ri;
        int32_t prev_rq;
        int32_t rot_i;
        int32_t rot_q;
        uint8_t desc_reg;
        uint8_t sym_track;
    };

    static void barker_corr(
        const complex8_t* p,
        int32_t dc_i,
        int32_t dc_q,
        int32_t& ri,
        int32_t& rq);

    static int8_t next_descrambled_bit(DemodState& st);
    static bool verify_plcp_hec_48(const uint8_t* bits48);
    static uint32_t crc32_ieee(const uint8_t* data, size_t len);
    static bool parse_mac_beacon(
        const uint8_t* mac,
        size_t avail_len,
        size_t expected_len,
        uint8_t rx_channel,
        int8_t rssi_db,
        BeaconPacket& out);
};

}  // namespace wifi

#endif

#ifndef __ANTPLUS_DSP_HPP__
#define __ANTPLUS_DSP_HPP__

#include <cstddef>
#include <cstdint>

#include "antplus_defs.hpp"
#include "complex.hpp"

namespace antplus {

uint16_t crc16_ccitt(const uint8_t* data, size_t len, uint16_t init = 0xFFFFu);

class Demodulator {
   public:
    using PacketCallback = void (*)(const Packet& pkt, void* ctx);

    void reset();
    void set_callback(PacketCallback cb, void* ctx);
    void process_block(const complex16_t* samples, size_t count, int8_t max_db);

   private:
    static constexpr size_t kRingSize = 512u;
    static constexpr size_t kRingMask = kRingSize - 1u;

    bool try_decode_at(size_t sync_end_wr, bool smooth, int8_t max_db);
    bool try_decode_pending(int8_t max_db);

    PacketCallback cb_{nullptr};
    void* cb_ctx_{nullptr};

    int32_t fm_ring_[kRingSize]{};
    size_t wr_{0u};
    uint32_t sample_idx_{0u};

    int32_t prev_i_{0};
    int32_t prev_q_{0};
    int32_t dc_sum_{0};

    uint32_t sr0_{0u};
    uint32_t sr1_{0u};

    bool pending_active_{false};
    size_t pending_sync_wr_{0u};
    uint32_t pending_end_idx_{0u};
};

}  // namespace antplus

#endif

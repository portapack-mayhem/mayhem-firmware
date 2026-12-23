#include "antplus_dsp.hpp"

#include <cstring>

namespace antplus {

namespace {

inline uint16_t read_be16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

inline uint16_t read_le16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[1]) << 8) | p[0]);
}

inline uint8_t popcnt4(uint8_t v) {
    v = static_cast<uint8_t>((v & 0x05u) + ((v >> 1) & 0x05u));
    return static_cast<uint8_t>((v & 0x03u) + ((v >> 2) & 0x03u));
}

}  // namespace

uint16_t crc16_ccitt(const uint8_t* data, size_t len, uint16_t init) {
    uint16_t crc = init;
    for (size_t i = 0u; i < len; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8;
        for (uint8_t b = 0u; b < 8u; ++b) {
            if (crc & 0x8000u) {
                crc = static_cast<uint16_t>((crc << 1) ^ 0x1021u);
            } else {
                crc = static_cast<uint16_t>(crc << 1);
            }
        }
    }
    return crc;
}

void Demodulator::reset() {
    std::memset(fm_ring_, 0, sizeof(fm_ring_));
    wr_ = 0u;
    sample_idx_ = 0u;
    prev_i_ = 0;
    prev_q_ = 0;
    dc_sum_ = 0;
    sr0_ = 0u;
    sr1_ = 0u;
    pending_active_ = false;
    pending_sync_wr_ = 0u;
    pending_end_idx_ = 0u;
}

void Demodulator::set_callback(PacketCallback cb, void* ctx) {
    cb_ = cb;
    cb_ctx_ = ctx;
}

void Demodulator::process_block(const complex16_t* samples, size_t count, int8_t max_db) {
    int32_t pi = prev_i_;
    int32_t pq = prev_q_;
    int32_t dc_sum = dc_sum_;
    uint32_t sr0 = sr0_;
    uint32_t sr1 = sr1_;
    size_t wr = wr_;
    uint32_t sample_idx = sample_idx_;
    bool pending_active = pending_active_;
    size_t pending_sync_wr = pending_sync_wr_;
    uint32_t pending_end_idx = pending_end_idx_;
    int32_t* const ring = fm_ring_;

    const size_t pairs = count >> 1;
    const complex16_t* p = samples;

    for (size_t k = 0u; k < pairs; ++k) {
        const int32_t i0 = static_cast<int32_t>(p[0].real()) >> 4;
        const int32_t q0 = static_cast<int32_t>(p[0].imag()) >> 4;
        const int32_t fm0 = q0 * pi - i0 * pq;

        const int32_t i1 = static_cast<int32_t>(p[1].real()) >> 4;
        const int32_t q1 = static_cast<int32_t>(p[1].imag()) >> 4;
        const int32_t fm1 = q1 * i0 - i1 * q0;

        p += 2;
        pi = i1;
        pq = q1;

        const size_t old_idx = (wr - 16u) & kRingMask;
        dc_sum += (fm0 + fm1) - (ring[old_idx] + ring[old_idx + 1u]);
        const int32_t dc = dc_sum >> 4;

        ring[wr] = fm0;
        ring[wr + 1u] = fm1;
        const size_t wr0 = wr;
        const size_t wr1 = wr + 1u;
        wr = (wr + 2u) & kRingMask;
        sample_idx += 2u;

        if (pending_active) {
            if (static_cast<int32_t>(sample_idx - pending_end_idx) >= 0) {
                pending_sync_wr_ = pending_sync_wr;
                if (try_decode_pending(max_db)) {
                    sr0 = 0u;
                    sr1 = 0u;
                }
                pending_active = false;
            }
            continue;
        }

        sr0 = ((sr0 << 1) | static_cast<uint32_t>(fm0 > dc)) & 0xFFFFu;
        sr1 = ((sr1 << 1) | static_cast<uint32_t>(fm1 > dc)) & 0xFFFFu;

        if (sr0 == 0xA6C5u) {
            pending_active = true;
            pending_sync_wr = wr0;
            pending_end_idx = sample_idx + 246u;
        } else if (sr1 == 0xA6C5u) {
            pending_active = true;
            pending_sync_wr = wr1;
            pending_end_idx = sample_idx + 246u;
        }
    }

    prev_i_ = pi;
    prev_q_ = pq;
    dc_sum_ = dc_sum;
    sr0_ = sr0;
    sr1_ = sr1;
    wr_ = wr;
    sample_idx_ = sample_idx;
    pending_active_ = pending_active;
    pending_sync_wr_ = pending_sync_wr;
    pending_end_idx_ = pending_end_idx;
}

bool Demodulator::try_decode_at(size_t sync_end_wr, bool smooth, int8_t max_db) {
    auto sample_at = [this, smooth](size_t pos) -> int32_t {
        if (smooth) {
            return fm_ring_[(pos - 1u) & kRingMask] +
                   (fm_ring_[pos] << 1) +
                   fm_ring_[(pos + 1u) & kRingMask];
        }
        return fm_ring_[pos];
    };

    int32_t sum = 0;
    for (size_t k = 0u; k < 16u; ++k) {
        sum += sample_at((sync_end_wr - 2u * k) & kRingMask);
    }
    const int32_t thr = sum >> 4;

    uint16_t sw = 0u;
    size_t pos = (sync_end_wr - 30u) & kRingMask;
    for (uint8_t b = 0u; b < 16u; ++b) {
        sw = static_cast<uint16_t>((sw << 1) | static_cast<uint16_t>(sample_at(pos) > thr));
        pos = (pos + 2u) & kRingMask;
    }
    if (sw != 0xA6C5u) {
        return false;
    }

    uint8_t pre = 0u;
    size_t ppos = (sync_end_wr - 38u) & kRingMask;
    for (uint8_t b = 0u; b < 4u; ++b) {
        pre = static_cast<uint8_t>((pre << 1) | static_cast<uint8_t>(sample_at(ppos) > thr));
        ppos = (ppos + 2u) & kRingMask;
    }
    if (popcnt4(static_cast<uint8_t>(pre ^ 0x0Au)) > 1u) {
        return false;
    }

    uint8_t frame[17];
    frame[0] = 0xA6u;
    frame[1] = 0xC5u;

    pos = (sync_end_wr + 2u) & kRingMask;
    for (size_t byte_i = 2u; byte_i < 17u; ++byte_i) {
        uint8_t val = 0u;
        for (uint8_t b = 0u; b < 8u; ++b) {
            val = static_cast<uint8_t>((val << 1) | static_cast<uint8_t>(sample_at(pos) > thr));
            pos = (pos + 2u) & kRingMask;
        }
        frame[byte_i] = val;
    }

    if (frame[6] != 0x0Au) {
        return false;
    }

    const uint16_t rx_crc = read_be16(frame + 15u);
    if (crc16_ccitt(frame, 15u, 0xFFFFu) != rx_crc &&
        crc16_ccitt(frame + 2u, 13u, 0xFFFFu) != rx_crc) {
        return false;
    }

    const uint16_t dev_id = read_le16(frame + 2u);
    const uint8_t dev_type = frame[4];
    const uint8_t trans_type = frame[5];

    if (dev_id == 0u || dev_type == 0u || dev_type == 0xFFu || trans_type == 0u || trans_type == 0xFFu) {
        return false;
    }

    Packet pkt{};
    pkt.device_id = dev_id;
    pkt.device_type = dev_type;
    pkt.trans_type = trans_type;
    pkt.msg_type = 0x4Eu;
    pkt.max_db = max_db;
    pkt.flags = 0u;
    std::memcpy(pkt.data, frame + 7u, 8u);

    if (cb_ != nullptr) {
        cb_(pkt, cb_ctx_);
    }
    return true;
}

bool Demodulator::try_decode_pending(int8_t max_db) {
    static constexpr int8_t kOffsets[3] = {0, 1, -1};
    for (uint8_t sm = 0u; sm < 2u; ++sm) {
        const bool smooth = (sm != 0u);
        for (uint8_t oi = 0u; oi < 3u; ++oi) {
            const size_t w = (pending_sync_wr_ + static_cast<size_t>(kOffsets[oi])) & kRingMask;
            if (try_decode_at(w, smooth, max_db)) {
                return true;
            }
        }
    }
    return false;
}

}  // namespace antplus

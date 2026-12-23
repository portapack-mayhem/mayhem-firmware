#include "proc_antplus_tx.hpp"

#include <cstring>

#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

namespace {

alignas(8) uint8_t antplus_tx_storage[sizeof(AntPlusTxProcessor)];

constexpr int8_t kSinQuarter100[65] = {
    0, 2, 5, 7, 10, 12, 15, 17,
    20, 22, 24, 27, 29, 31, 34, 36,
    38, 41, 43, 45, 47, 49, 51, 53,
    56, 58, 60, 62, 63, 65, 67, 69,
    71, 72, 74, 76, 77, 79, 80, 82,
    83, 84, 86, 87, 88, 89, 90, 91,
    92, 93, 94, 95, 96, 96, 97, 98,
    98, 99, 99, 99, 100, 100, 100, 100,
    100};

inline void write_le16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void write_be16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[1] = static_cast<uint8_t>(v & 0xFFu);
}

uint8_t batt_status_from_pct(uint8_t pct) {
    if (pct >= 80u) return 1u;
    if (pct >= 50u) return 2u;
    if (pct >= 25u) return 3u;
    if (pct >= 10u) return 4u;
    return 5u;
}

uint16_t batt_mv_from_pct(uint8_t pct) {
    if (pct > 100u) pct = 100u;
    return static_cast<uint16_t>(2200u + static_cast<uint32_t>(pct) * 9u);
}

}  // namespace

void* AntPlusTxProcessor::operator new(size_t) {
    return antplus_tx_storage;
}

void AntPlusTxProcessor::operator delete(void*) noexcept {
}

AntPlusTxProcessor::AntPlusTxProcessor() {
    baseband_thread.start();
}

int8_t AntPlusTxProcessor::sin256(uint8_t idx) {
    const uint8_t q = static_cast<uint8_t>(idx & 63u);
    const uint8_t quad = static_cast<uint8_t>(idx >> 6);
    if (quad == 0u) return kSinQuarter100[q];
    if (quad == 1u) return kSinQuarter100[64u - q];
    if (quad == 2u) return static_cast<int8_t>(-kSinQuarter100[q]);
    return static_cast<int8_t>(-kSinQuarter100[64u - q]);
}

int8_t AntPlusTxProcessor::cos256(uint8_t idx) {
    return sin256(static_cast<uint8_t>(idx + 64u));
}

uint16_t AntPlusTxProcessor::crc16_ccitt(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFFu;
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

void AntPlusTxProcessor::fill_payload(uint8_t d[8]) {
    std::memset(d, 0xFF, 8u);
    const uint32_t slot = msg_seq_ & 31u;

    if (device_type_ == antplus::kDevHrm) {
        const uint16_t bpm = (val1_ < 30u) ? 30u : ((val1_ > 240u) ? 240u : val1_);
        const uint32_t period_ms = 60000u / static_cast<uint32_t>(bpm);
        hrm_beat_acc_ms_ += 250u;
        while (hrm_beat_acc_ms_ >= period_ms) {
            hrm_beat_acc_ms_ -= period_ms;
            hrm_prev_beat_time_ = hrm_beat_time_;
            const uint16_t dt1024 = static_cast<uint16_t>((period_ms * 1024u) / 1000u);
            hrm_beat_time_ = static_cast<uint16_t>(hrm_beat_time_ + dt1024);
            ++hrm_beat_cnt_;
        }

        if ((msg_seq_ & 3u) == 0u) {
            hrm_toggle_ ^= 0x80u;
        }

        if (slot == 12u || slot == 13u) {
            d[0] = static_cast<uint8_t>(2u | hrm_toggle_);
            d[1] = static_cast<uint8_t>(mfr_id_ & 0xFFu);
            write_le16(d + 2u, device_id_);
        } else if (slot == 20u || slot == 21u) {
            d[0] = static_cast<uint8_t>(3u | hrm_toggle_);
            d[1] = 1u;
            d[2] = 10u;
            d[3] = 1u;
        } else if (slot == 28u || slot == 29u) {
            const uint16_t mv = batt_mv_from_pct(battery_pct_);
            const uint8_t coarse = static_cast<uint8_t>(mv / 1000u);
            const uint8_t frac = static_cast<uint8_t>(((mv % 1000u) * 256u) / 1000u);
            d[0] = static_cast<uint8_t>(7u | hrm_toggle_);
            d[1] = battery_pct_;
            d[2] = frac;
            d[3] = static_cast<uint8_t>((batt_status_from_pct(battery_pct_) << 4) | (coarse & 0x0Fu));
        } else {
            d[0] = static_cast<uint8_t>(4u | hrm_toggle_);
            d[1] = static_cast<uint8_t>(mfr_id_ & 0xFFu);
            write_le16(d + 2u, hrm_prev_beat_time_);
        }
        write_le16(d + 4u, hrm_beat_time_);
        d[6] = hrm_beat_cnt_;
        d[7] = static_cast<uint8_t>(bpm);
        return;
    }

    if (device_type_ != antplus::kDevBikeSpdCad) {
        if (slot == 14u) {
            d[0] = 80u;
            d[1] = 0xFFu;
            d[2] = 0xFFu;
            d[3] = 1u;
            write_le16(d + 4u, mfr_id_);
            write_le16(d + 6u, 100u);
            return;
        }
        if (slot == 22u) {
            d[0] = 81u;
            d[1] = 0xFFu;
            d[2] = 0u;
            d[3] = 10u;
            write_le16(d + 4u, device_id_);
            write_le16(d + 6u, 0u);
            return;
        }
        if (slot == 30u) {
            const uint16_t mv = batt_mv_from_pct(battery_pct_);
            const uint8_t coarse = static_cast<uint8_t>(mv / 1000u);
            const uint8_t frac = static_cast<uint8_t>(((mv % 1000u) * 256u) / 1000u);
            d[0] = 82u;
            d[1] = 0xFFu;
            d[2] = 0x01u;
            d[3] = 0x00u;
            d[4] = 0x00u;
            d[5] = 0x00u;
            d[6] = frac;
            d[7] = static_cast<uint8_t>((batt_status_from_pct(battery_pct_) << 4) | (coarse & 0x0Fu));
            return;
        }
    }

    if (device_type_ == antplus::kDevPower) {
        const uint16_t watts = (val1_ > 2000u) ? 2000u : val1_;
        const uint8_t cad = static_cast<uint8_t>((val2_ > 200u) ? 200u : val2_);
        ++pwr_event_cnt_;
        pwr_acc_w_ = static_cast<uint16_t>(pwr_acc_w_ + watts);
        d[0] = 0x10u;
        d[1] = pwr_event_cnt_;
        d[2] = 0xB2u;
        d[3] = cad;
        write_le16(d + 4u, pwr_acc_w_);
        write_le16(d + 6u, watts);
    } else if (device_type_ == antplus::kDevBikeSpdCad) {
        const uint16_t kmh = (val1_ > 99u) ? 99u : val1_;
        const uint16_t rpm = (val2_ > 200u) ? 200u : val2_;
        if (rpm > 0u) {
            const uint32_t cad_period_1024 = 61440u / static_cast<uint32_t>(rpm);
            bsc_cad_acc_ += 256u;
            while (cad_period_1024 > 0u && bsc_cad_acc_ >= cad_period_1024) {
                bsc_cad_acc_ -= cad_period_1024;
                bsc_cad_time_ = static_cast<uint16_t>(bsc_cad_time_ + cad_period_1024);
                ++bsc_cad_rev_;
            }
        }
        if (kmh > 0u) {
            const uint32_t spd_period_1024 = 7726u / static_cast<uint32_t>(kmh);
            bsc_spd_acc_ += 256u;
            while (spd_period_1024 > 0u && bsc_spd_acc_ >= spd_period_1024) {
                bsc_spd_acc_ -= spd_period_1024;
                bsc_spd_time_ = static_cast<uint16_t>(bsc_spd_time_ + spd_period_1024);
                ++bsc_spd_rev_;
            }
        }
        write_le16(d + 0u, bsc_cad_time_);
        write_le16(d + 2u, bsc_cad_rev_);
        write_le16(d + 4u, bsc_spd_time_);
        write_le16(d + 6u, bsc_spd_rev_);
    } else if (device_type_ == antplus::kDevEnv) {
        ++env_event_cnt_;
        int32_t lo10 = static_cast<int32_t>(temp_x10_) - 20;
        int32_t hi10 = static_cast<int32_t>(temp_x10_) + 20;
        if (lo10 < -2047) lo10 = -2047;
        if (hi10 > 2047) hi10 = 2047;
        const uint16_t lo12 = static_cast<uint16_t>(lo10 & 0x0FFFu);
        const uint16_t hi12 = static_cast<uint16_t>(hi10 & 0x0FFFu);
        const int16_t cur100 = static_cast<int16_t>(static_cast<int32_t>(temp_x10_) * 10);
        d[0] = 1u;
        d[1] = 0xFFu;
        d[2] = env_event_cnt_;
        d[3] = static_cast<uint8_t>(lo12 & 0xFFu);
        d[4] = static_cast<uint8_t>(((lo12 >> 8) & 0x0Fu) | ((hi12 & 0x0Fu) << 4));
        d[5] = static_cast<uint8_t>((hi12 >> 4) & 0xFFu);
        write_le16(d + 6u, static_cast<uint16_t>(cur100));
    } else if (device_type_ == antplus::kDevStride) {
        const uint16_t kmh = (val1_ > 40u) ? 40u : val1_;
        const uint8_t spm = static_cast<uint8_t>((val2_ > 240u) ? 240u : val2_);
        const uint32_t ms_x256 = (static_cast<uint32_t>(kmh) * 2560u + 18u) / 36u;
        if (spm > 0u) {
            sdm_stride_acc_ += static_cast<uint32_t>(spm);
            while (sdm_stride_acc_ >= 240u) {
                sdm_stride_acc_ -= 240u;
                ++sdm_stride_cnt_;
            }
        }
        if ((msg_seq_ & 1u) == 0u) {
            d[0] = 1u;
            d[1] = 0u;
            d[2] = 0u;
            d[3] = 0u;
            d[4] = static_cast<uint8_t>((ms_x256 >> 8) & 0x0Fu);
            d[5] = static_cast<uint8_t>(ms_x256 & 0xFFu);
            d[6] = sdm_stride_cnt_;
            d[7] = 0x00u;
        } else {
            d[0] = 2u;
            d[1] = 0xFFu;
            d[2] = 0xFFu;
            d[3] = spm;
            d[4] = static_cast<uint8_t>((ms_x256 >> 8) & 0x0Fu);
            d[5] = static_cast<uint8_t>(ms_x256 & 0xFFu);
            d[6] = 0xFFu;
            d[7] = 0x00u;
        }
    }
}

void AntPlusTxProcessor::modulate_frame(const uint8_t frame[kFrameBytes]) {
    int16_t nrz[kFrameSamples + 8u];
    for (size_t i = 0u; i < 4u; ++i) {
        nrz[i] = 0;
    }
    size_t idx = 4u;
    for (size_t bi = 0u; bi < kFrameBytes; ++bi) {
        const uint8_t b = frame[bi];
        for (int8_t k = 7; k >= 0; --k) {
            const int16_t sym = ((b >> k) & 1u) ? 4096 : -4096;
            nrz[idx++] = sym;
            nrz[idx++] = sym;
            nrz[idx++] = sym;
            nrz[idx++] = sym;
        }
    }
    for (size_t i = 0u; i < 4u; ++i) {
        nrz[idx++] = 0;
    }

    for (size_t i = 0u; i < 4u; ++i) {
        burst_iq_[i] = {0, 0};
    }
    for (size_t i = 0u; i < 4u; ++i) {
        const int8_t amp = static_cast<int8_t>((i + 1u) * 20u);
        burst_iq_[4u + i] = {amp, 0};
    }

    uint16_t phase = 0u;
    int32_t last_fstep = 0;
    for (size_t s = 0u; s < kFrameSamples; ++s) {
        const int32_t fstep = (static_cast<int32_t>(nrz[s + 2u]) +
                               3 * static_cast<int32_t>(nrz[s + 3u]) +
                               3 * static_cast<int32_t>(nrz[s + 4u]) +
                               static_cast<int32_t>(nrz[s + 5u])) >>
                              3;
        last_fstep = fstep;
        phase = static_cast<uint16_t>(phase + static_cast<uint16_t>(fstep));
        const uint8_t p8 = static_cast<uint8_t>(phase >> 8);
        burst_iq_[kPadSamples + s] = {cos256(p8), sin256(p8)};
    }

    for (size_t i = 0u; i < 4u; ++i) {
        phase = static_cast<uint16_t>(phase + static_cast<uint16_t>(last_fstep));
        const uint8_t p8 = static_cast<uint8_t>(phase >> 8);
        const int32_t scale = static_cast<int32_t>(4u - i);
        const int8_t ci = static_cast<int8_t>((static_cast<int32_t>(cos256(p8)) * scale) / 5);
        const int8_t sq = static_cast<int8_t>((static_cast<int32_t>(sin256(p8)) * scale) / 5);
        burst_iq_[kPadSamples + kFrameSamples + i] = {ci, sq};
    }
    for (size_t i = kPadSamples + kFrameSamples + 4u; i < kBurstSamples; ++i) {
        burst_iq_[i] = {0, 0};
    }
}

void AntPlusTxProcessor::build_next_packet() {
    uint8_t frame[kFrameBytes];
    frame[0] = 0xAAu;
    frame[1] = 0xA6u;
    frame[2] = 0xC5u;
    write_le16(frame + 3u, device_id_);
    frame[5] = device_type_;
    frame[6] = 0x05u;
    frame[7] = 0x0Au;
    fill_payload(frame + 8u);
    const uint16_t crc = crc16_ccitt(frame + 1u, 15u);
    write_be16(frame + 16u, crc);

    modulate_frame(frame);
    ++msg_seq_;
}

void AntPlusTxProcessor::execute(const buffer_c8_t& buffer) {
    std::memset(static_cast<void*>(buffer.p), 0, buffer.count * sizeof(complex8_t));
    if (!tx_enabled_) {
        block_counter_ = 0u;
        return;
    }

    if (block_counter_ == 0u) {
        build_next_packet();
        const size_t copy_n = (buffer.count < kBurstSamples) ? buffer.count : kBurstSamples;
        std::memcpy(static_cast<void*>(buffer.p), static_cast<const void*>(burst_iq_), copy_n * sizeof(complex8_t));
        ++pkts_sent_;
        txprogress_msg_.progress = pkts_sent_;
        txprogress_msg_.done = false;
        shared_memory.application_queue.push(txprogress_msg_);
    }

    ++block_counter_;
    if (block_counter_ >= kPeriodBlocks) {
        block_counter_ = 0u;
    }
}

void AntPlusTxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::AntPlusTxConfigure) {
        const auto& cfg = *reinterpret_cast<const AntPlusTxConfigureMessage*>(message);
        const bool type_changed = (cfg.device_type != device_type_);
        device_id_ = (cfg.device_id == 0u) ? 1u : cfg.device_id;
        mfr_id_ = cfg.mfr_id;
        val1_ = cfg.val1;
        val2_ = cfg.val2;
        temp_x10_ = cfg.temp_x10;
        device_type_ = cfg.device_type;
        battery_pct_ = (cfg.battery_pct > 100u) ? 100u : cfg.battery_pct;
        const bool was_enabled = tx_enabled_;
        tx_enabled_ = cfg.tx_enable;
        if (!was_enabled && tx_enabled_) {
            block_counter_ = 0u;
            pkts_sent_ = 0u;
            msg_seq_ = 0u;
        }
        if (type_changed) {
            msg_seq_ = 0u;
        }
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<AntPlusTxProcessor>()};
    event_dispatcher.run();
    return 0;
}

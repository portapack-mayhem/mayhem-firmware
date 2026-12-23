#include "proc_wifi_rx.hpp"

#include <cstring>

#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

namespace {

alignas(8) uint8_t wifi_processor_storage[sizeof(WifiRxProcessor)];

inline int8_t sq8_to_db(uint32_t max_sq) {
    if (max_sq == 0u) {
        return -96;
    }
    const uint32_t msb = 31u - static_cast<uint32_t>(__builtin_clz(max_sq));
    int32_t db = static_cast<int32_t>(msb * 3u) - 45;
    if (db < -96) db = -96;
    if (db > 0) db = 0;
    return static_cast<int8_t>(db);
}

}  // namespace

void* WifiRxProcessor::operator new(size_t) {
    return wifi_processor_storage;
}

void WifiRxProcessor::operator delete(void*) noexcept {
}

WifiRxProcessor::WifiRxProcessor() {
    baseband_thread.start();
}

void WifiRxProcessor::on_beacon_cb(const wifi::BeaconPacket& pkt, void* ctx) {
    static_cast<WifiRxProcessor*>(ctx)->handle_beacon(pkt);
}

void WifiRxProcessor::handle_beacon(const wifi::BeaconPacket& pkt) {
    if (!configured_) {
        return;
    }
    const WifiBeaconMessage msg{pkt, tune_gen_};
    shared_memory.application_queue.push(msg);
}

void WifiRxProcessor::execute(const buffer_c8_t& buffer) {
    if (!configured_ || buffer.count < kBlockSamples) {
        return;
    }

    if (cooldown_ > 0u) {
        --cooldown_;
        return;
    }

    uint32_t blk_sum_sq = 0u;
    uint32_t blk_max_sq = 0u;
    int32_t sum_i = 0;
    int32_t sum_q = 0;
    const complex8_t* p = buffer.p;
    for (size_t i = 0u; i < kBlockSamples; i += 64u) {
        const int32_t ri = p[i].real();
        const int32_t rq = p[i].imag();
        sum_i += ri;
        sum_q += rq;
        const int32_t di = ri - dc_i_;
        const int32_t dq = rq - dc_q_;
        const uint32_t sq = static_cast<uint32_t>(di * di + dq * dq);
        blk_sum_sq += sq;
        if (sq > blk_max_sq) {
            blk_max_sq = sq;
        }
    }

    dc_i_ += ((sum_i >> 5) - dc_i_) >> 3;
    dc_q_ += ((sum_q >> 5) - dc_q_) >> 3;

    if (blk_max_sq > stats_max_sq_) {
        stats_max_sq_ = blk_max_sq;
    }
    ++stats_blocks_;

    if (!capturing_) {
        const uint32_t blk_pwr = blk_sum_sq >> 5;
        if (blk_pwr < noise_pwr_ * 2u) {
            noise_pwr_ += (static_cast<int32_t>(blk_pwr) - static_cast<int32_t>(noise_pwr_)) >> 4;
            if (noise_pwr_ < 4u) {
                noise_pwr_ = 4u;
            }
        }

        std::memcpy(cap_buf_ + static_cast<size_t>(pre_slot_) * kBlockSamples, buffer.p, kBlockSamples * sizeof(complex8_t));
        ++idle_blocks_;

        const bool energy_trig = (blk_pwr >= noise_pwr_ * 3u && blk_pwr >= 24u);
        const bool periodic_trig = (idle_blocks_ >= 400u);
        if (energy_trig || periodic_trig) {
            if (pre_valid_) {
                if (pre_slot_ == 0u) {
                    uint32_t* a = reinterpret_cast<uint32_t*>(cap_buf_);
                    uint32_t* b = reinterpret_cast<uint32_t*>(cap_buf_ + kBlockSamples);
                    for (size_t k = 0u; k < (kBlockSamples >> 1); ++k) {
                        const uint32_t tmp = a[k];
                        a[k] = b[k];
                        b[k] = tmp;
                    }
                }
                cap_idx_ = 2u;
            } else {
                if (pre_slot_ != 0u) {
                    std::memcpy(cap_buf_, cap_buf_ + kBlockSamples, kBlockSamples * sizeof(complex8_t));
                }
                cap_idx_ = 1u;
            }
            capturing_ = true;
            idle_blocks_ = 0u;
            pre_slot_ = 0u;
            pre_valid_ = false;
        } else {
            pre_slot_ ^= 1u;
            pre_valid_ = true;
        }
    } else {
        std::memcpy(cap_buf_ + cap_idx_ * kBlockSamples, buffer.p, kBlockSamples * sizeof(complex8_t));
        ++cap_idx_;
        if (cap_idx_ >= kMaxCaptureBlocks) {
            decoder_.decode_burst(cap_buf_, kMaxCaptureSamples, rx_channel_, &WifiRxProcessor::on_beacon_cb, this);
            stats_blocks_ += 16u;
            capturing_ = false;
            cap_idx_ = 0u;
            pre_slot_ = 0u;
            pre_valid_ = false;
            cooldown_ = 2u;
        }
    }

    if (stats_blocks_ >= 530u) {
        const ChannelStatistics stats{static_cast<int32_t>(sq8_to_db(stats_max_sq_)), 530u * kBlockSamples};
        const ChannelStatisticsMessage msg{stats};
        shared_memory.application_queue.push(msg);
        stats_max_sq_ = 0u;
        stats_blocks_ = 0u;
    }
}

void WifiRxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::WifiRxConfigure) {
        const auto& cfg = *reinterpret_cast<const WifiRxConfigureMessage*>(message);
        tune_gen_ = cfg.tune_gen;
        rx_channel_ = cfg.rx_channel;
        if (cfg.reset_sync || !configured_) {
            capturing_ = false;
            cap_idx_ = 0u;
            idle_blocks_ = 0u;
            pre_slot_ = 0u;
            pre_valid_ = false;
            noise_pwr_ = 64u;
            stats_max_sq_ = 0u;
            stats_blocks_ = 0u;
            cooldown_ = 4u;
            configured_ = true;
        }
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<WifiRxProcessor>()};
    event_dispatcher.run();
    return 0;
}

#include "proc_iridium_rx.hpp"

#include <cstring>

#include "ch.h"
#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

namespace {

alignas(8) uint8_t iridium_processor_storage[sizeof(IridiumRxProcessor)];
WORKING_AREA(iridium_worker_wa, 1536);

msg_t iridium_worker_entry(void* arg) {
    static_cast<IridiumRxProcessor*>(arg)->worker_run();
    return 0;
}

inline int32_t iabs32(int32_t v) {
    return (v < 0) ? -v : v;
}

}  // namespace

void* IridiumRxProcessor::operator new(size_t) {
    return iridium_processor_storage;
}

void IridiumRxProcessor::operator delete(void*) noexcept {
}

IridiumRxProcessor::IridiumRxProcessor() {
    iridium::init_bch_table(scratch);
    chBSemInit(&worker_sem_, TRUE);
    worker_thread_ = chThdCreateStatic(
        iridium_worker_wa,
        sizeof(iridium_worker_wa),
        NORMALPRIO - 1,
        iridium_worker_entry,
        this);
}

IridiumRxProcessor::~IridiumRxProcessor() {
    if (worker_thread_ != nullptr) {
        chThdTerminate(worker_thread_);
        chBSemSignal(&worker_sem_);
        chThdWait(worker_thread_);
        worker_thread_ = nullptr;
    }
}

void IridiumRxProcessor::reset_state() {
    pre_wr = 0u;
    decim_cnt = 0u;
    decim_i = 0;
    decim_q = 0;
    dc_i_q12 = 0;
    dc_q_q12 = 0;
    prev_decim = {0, 0};
    det_cnt = 0u;
    det_c1_re = 0;
    det_c1_im = 0;
    det_pwr = 0u;
    noise_pwr = 100u;
    holdoff_samples = 0u;
    cap_wr_idx = 0u;
    cap_filled = 0u;
    cap_active = false;
    buf_ready[0] = false;
    buf_ready[1] = false;
    rssi_pwr_acc = 0u;
    rssi_blocks = 0u;
    peak_rssi_dbm = -120;
    rssi_dbm = -120;
}

void IridiumRxProcessor::execute(const buffer_c8_t& buffer) {
    if (!configured) {
        return;
    }

    const size_t n = buffer.count;
    for (size_t i = 0u; i < n; ++i) {
        decim_i += buffer.p[i].real();
        decim_q += buffer.p[i].imag();
        ++decim_cnt;
        if (decim_cnt < iridium::kDecim) {
            continue;
        }
        decim_cnt = 0u;

        const int32_t raw_i = decim_i;
        const int32_t raw_q = decim_q;
        decim_i = 0;
        decim_q = 0;

        dc_i_q12 += ((raw_i << 12) - dc_i_q12) >> 10;
        dc_q_q12 += ((raw_q << 12) - dc_q_q12) >> 10;
        const int16_t si = static_cast<int16_t>(raw_i - (dc_i_q12 >> 12));
        const int16_t sq = static_cast<int16_t>(raw_q - (dc_q_q12 >> 12));
        const complex16_t cur{si, sq};

        pre_ring[pre_wr] = cur;
        pre_wr = (pre_wr + 1u) & (kPreRingLen - 1u);

        if (cap_active) {
            cap_buf[cap_wr_idx][cap_filled] = cur;
            ++cap_filled;
            if (cap_filled >= iridium::kBurstCapLen) {
                cap_active = false;
                buf_ready[cap_wr_idx] = true;
                cap_wr_idx ^= 1u;
                holdoff_samples = 256u;
                chBSemSignal(&worker_sem_);
            }
        } else {
            if (holdoff_samples > 0u) {
                --holdoff_samples;
            }
            const int32_t ai = prev_decim.real() >> 2;
            const int32_t aq = prev_decim.imag() >> 2;
            const int32_t bi = si >> 2;
            const int32_t bq = sq >> 2;
            det_c1_re += (ai * bi + aq * bq) >> 4;
            det_c1_im += (ai * bq - aq * bi) >> 4;
            det_pwr += static_cast<uint32_t>((bi * bi + bq * bq) >> 4);
            ++det_cnt;

            if (det_cnt >= kDetWinLen) {
                const uint32_t mean_p = (det_pwr << 4) / kDetWinLen;
                const uint32_t full_p = mean_p << 4;
                const int8_t win_dbm = iridium::rssi_dbm_from_power(full_p);
                if (win_dbm > peak_rssi_dbm) {
                    peak_rssi_dbm = win_dbm;
                }
                rssi_pwr_acc += full_p >> 4;
                ++rssi_blocks;
                if (rssi_blocks >= 32u) {
                    rssi_dbm = iridium::rssi_dbm_from_power((rssi_pwr_acc >> 5) << 4);
                    rssi_pwr_acc = 0u;
                    rssi_blocks = 0u;
                }

                const uint32_t coh = static_cast<uint32_t>(iabs32(det_c1_re) + iabs32(det_c1_im));
                const bool cw_hit = (det_pwr > 64u) && (coh * 2u > det_pwr);
                const bool pwr_hit = (mean_p > noise_pwr * 4u);

                if (!cw_hit && !pwr_hit) {
                    noise_pwr = (noise_pwr * 15u + mean_p + 8u) >> 4;
                    if (noise_pwr < 16u) noise_pwr = 16u;
                } else if (holdoff_samples == 0u && win_dbm >= squelch_dbm && !buf_ready[cap_wr_idx]) {
                    size_t rd = (pre_wr + kPreRingLen - kPreCopyLen) & (kPreRingLen - 1u);
                    for (size_t k = 0u; k < kPreCopyLen; ++k) {
                        cap_buf[cap_wr_idx][k] = pre_ring[rd];
                        rd = (rd + 1u) & (kPreRingLen - 1u);
                    }
                    cap_filled = kPreCopyLen;
                    cap_rssi_dbm[cap_wr_idx] = win_dbm;
                    cap_active = true;
                    ++bursts_seen;
                }

                det_cnt = 0u;
                det_c1_re = 0;
                det_c1_im = 0;
                det_pwr = 0u;
            }
        }
        prev_decim = cur;
    }

    ++telemetry_blocks;
    if (telemetry_blocks >= 120u) {
        telemetry_blocks = 0u;
        publish_telemetry();
        peak_rssi_dbm = rssi_dbm;
    }
}

void IridiumRxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::IridiumRxConfigure) {
        const auto& cfg = *reinterpret_cast<const IridiumRxConfigureMessage*>(message);
        squelch_dbm = cfg.squelch_dbm;
        tune_gen = cfg.tune_gen;
        if (cfg.reset_sync || !configured) {
            configured = true;
            pending_reset = true;
            chBSemSignal(&worker_sem_);
        }
    }
}

void IridiumRxProcessor::publish_telemetry() {
    const IridiumTelemetryMessage msg{
        last_doppler_hz,
        bursts_seen,
        ira_decoded,
        tune_gen,
        rssi_dbm,
        peak_rssi_dbm};
    shared_memory.application_queue.push(msg);
}

void IridiumRxProcessor::worker_run() {
    while (!chThdShouldTerminate()) {
        if (pending_reset) {
            pending_reset = false;
            reset_state();
        }

        bool did_work = false;
        for (uint8_t idx = 0u; idx < 2u; ++idx) {
            if (!buf_ready[idx]) {
                continue;
            }
            did_work = true;
            const uint16_t gen = tune_gen;
            iridium::IraPacket pkt{};
            const bool ok = iridium::decode_ira_burst(
                cap_buf[idx].data(),
                iridium::kBurstCapLen,
                cap_rssi_dbm[idx],
                scratch,
                pkt);
            buf_ready[idx] = false;

            if (ok && gen == tune_gen && !pending_reset) {
                ++ira_decoded;
                last_doppler_hz = pkt.doppler_hz;
                const IridiumIraMessage msg{pkt, gen};
                shared_memory.application_queue.push(msg);
            }
        }

        if (!did_work) {
            chBSemWaitTimeout(&worker_sem_, MS2ST(20));
        }
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<IridiumRxProcessor>()};
    event_dispatcher.run();
    return 0;
}

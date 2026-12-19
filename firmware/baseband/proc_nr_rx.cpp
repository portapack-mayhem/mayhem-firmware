#include "proc_nr_rx.hpp"

#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

#include <cstring>

namespace {

alignas(NrRxProcessor) static uint8_t nr_processor_storage[sizeof(NrRxProcessor)];

WORKING_AREA(nr_worker_wa, 2560);

msg_t nr_worker_main(void* arg) {
    static_cast<NrRxProcessor*>(arg)->worker_run();
    return 0;
}

inline void mem_barrier() {
    __asm__ volatile("" ::: "memory");
}

int8_t adc_power_to_dbm(uint32_t mean_p) {
    if (mean_p == 0u) {
        return -120;
    }
    uint32_t v = mean_p;
    int32_t msb = 0;
    while (v > 1u) {
        v >>= 1;
        ++msb;
    }
    const int32_t frac = (msb >= 2) ? static_cast<int32_t>(((mean_p >> (msb - 2)) & 3u) * 3u / 4u) : 0;
    int32_t dbm = -114 + msb * 3 + frac;
    if (dbm > -25) dbm = -25;
    if (dbm < -120) dbm = -120;
    return static_cast<int8_t>(dbm);
}

}  // namespace

void* NrRxProcessor::operator new(size_t size) {
    (void)size;
    std::memset(nr_processor_storage, 0, sizeof(nr_processor_storage));
    return nr_processor_storage;
}

void NrRxProcessor::operator delete(void* ptr) noexcept {
    (void)ptr;
}

NrRxProcessor::NrRxProcessor() {
    nr::init_templates(pss_tpl, scratch);
    reset_worker_state();
    chBSemInit(&worker_sem_, TRUE);
    worker_thread_ = chThdCreateStatic(nr_worker_wa, sizeof(nr_worker_wa), NORMALPRIO - 10, nr_worker_main, this);
    configured = true;
    baseband_thread.start();
}

NrRxProcessor::~NrRxProcessor() {
    configured = false;
    if (worker_thread_) {
        chThdTerminate(worker_thread_);
        chBSemSignal(&worker_sem_);
        chThdWait(worker_thread_);
        worker_thread_ = nullptr;
    }
}

uint32_t NrRxProcessor::period_samples() const {
    return (scs_khz == 30u) ? nr::kPeriod30kSamples : nr::kPeriod15kSamples;
}

uint32_t NrRxProcessor::acq_phase_step() const {
#ifdef PRALINE
    return (scs_khz == 30u) ? 94528u : 54860u;
#else
    return (scs_khz == 30u) ? 59080u : 21944u;
#endif
}

void NrRxProcessor::reset_worker_state() {
    cap_active = false;
    job_ready = false;
    sync_state = nr::SyncState::Searching;
    locked_pss_sample = 0ULL;
    acq_epoch = sample_idx;
    acq_phase_offset = 0u;
    locked_pci = 0u;
    locked_nid2 = 0u;
    missed_tracks = 0u;
    track_report_div = 0u;
    live_pci = 0u;
    live_sfn = 0u;
    live_ssb_index = 0u;
    pss_quality = 0u;
    cfo_hz = 0;
    rsrp_dbm = -140;
    rsrq_db = -20;
    snr_db = 0;
    cell_info = nr::CellInfo{};
    cell_info.rssi_dbm = rssi_dbm;
    cell_info.ssb_scs_khz = scs_khz;
}

void NrRxProcessor::request_capture(uint64_t start_sample, size_t len, JobMode mode, uint16_t gen) {
    cap_start_sample = start_sample;
    cap_target_len = len;
    cap_filled = 0u;
    cap_mode = mode;
    cap_gen = gen;
    job_ready = false;
    mem_barrier();
    cap_active = true;
}

void NrRxProcessor::process_acquire(uint16_t gen) {
    if (gen != tune_gen || pending_reset) {
        return;
    }

    const uint8_t cur_scs = scs_khz;
    const auto pss_cands = nr::detect_pss(
        cap_buf.data(),
        kAcqCapLen,
        pss_tpl,
        cur_scs,
        0,
        static_cast<int32_t>(kAcqCapLen) - kAcqPostMargin,
        scratch);

    if (gen != tune_gen || pending_reset) {
        return;
    }

    if (pss_cands.count == 0u) {
        sync_state = nr::SyncState::Searching;
        pss_quality = 0u;
        const uint32_t per = period_samples();
        acq_phase_offset += acq_phase_step();
        if (acq_phase_offset >= per) {
            acq_phase_offset -= per;
        }
        return;
    }

    nr::PssResult pss{};
    nr::SssResult sss{};
    for (uint8_t c = 0u; c < pss_cands.count; ++c) {
        pss = pss_cands.cand[c];
        pss_quality = pss.quality;
        cfo_hz = pss.cfo_hz;
        sync_state = nr::SyncState::PssLock;
        sss = nr::decode_sss_and_ssb_fft(cap_buf.data(), kAcqCapLen, pss_tpl, cur_scs, pss, scratch);
        if (gen != tune_gen || pending_reset) {
            return;
        }
        if (sss.found) {
            break;
        }
    }

    if (!sss.found) {
        sync_state = nr::SyncState::Searching;
        const uint32_t per = period_samples();
        acq_phase_offset += acq_phase_step();
        if (acq_phase_offset >= per) {
            acq_phase_offset -= per;
        }
        return;
    }

    locked_pci = sss.pci;
    locked_nid2 = sss.nid2;
    locked_pss_sample = cap_actual_start + static_cast<uint64_t>(pss.peak_pos);
    missed_tracks = 0u;
    live_pci = sss.pci;
    cfo_hz = sss.refined_cfo_hz;
    rsrp_dbm = sss.rsrp_dbm;
    rsrq_db = sss.rsrq_db;
    snr_db = sss.snr_db;
    sync_state = nr::SyncState::SssLock;

    cell_info = nr::CellInfo{};
    cell_info.pci = sss.pci;
    cell_info.nid1 = sss.nid1;
    cell_info.nid2 = sss.nid2;
    cell_info.cfo_hz = sss.refined_cfo_hz;
    cell_info.rsrp_dbm = sss.rsrp_dbm;
    cell_info.rssi_dbm = rssi_dbm;
    cell_info.rsrq_db = sss.rsrq_db;
    cell_info.snr_db = sss.snr_db;
    cell_info.ssb_scs_khz = cur_scs;
    cell_info.flags |= nr::CellInfo::kFlagValidSss;

    const auto pbch = nr::decode_pbch(sss.pci, scratch);
    if (pbch.dmrs_valid) {
        live_ssb_index = pbch.ssb_index;
        cell_info.ssb_index = pbch.ssb_index;
        cell_info.flags |= nr::CellInfo::kFlagValidDmrs;
        if (pbch.dmrs_rsrp_dbm > -140) {
            rsrp_dbm = pbch.dmrs_rsrp_dbm;
            cell_info.rsrp_dbm = pbch.dmrs_rsrp_dbm;
            snr_db = pbch.dmrs_snr_db;
            cell_info.snr_db = pbch.dmrs_snr_db;
        }
        sync_state = nr::SyncState::DmrsLock;
    }

    if (pbch.mib_valid) {
        cell_info.sfn = pbch.sfn;
        cell_info.ssb_index = pbch.ssb_index;
        cell_info.common_scs_khz = pbch.common_scs_khz;
        cell_info.k_ssb = pbch.k_ssb;
        cell_info.dmrs_type_a_pos = pbch.dmrs_type_a_pos;
        cell_info.coreset0 = pbch.coreset0;
        cell_info.search_space0 = pbch.search_space0;
        cell_info.flags |= pbch.flags;
        live_sfn = pbch.sfn;
        live_ssb_index = pbch.ssb_index;
        sync_state = nr::SyncState::MibLock;
    }

    if (gen == tune_gen && !pending_reset) {
        shared_memory.application_queue.push(NrCellMessage{cell_info, gen});
    }

    const uint64_t per = static_cast<uint64_t>(period_samples());
    uint64_t next_pss = locked_pss_sample + per;
    const uint64_t cur = sample_idx;
    while (next_pss < cur + static_cast<uint64_t>(kTrackPreMargin) + 2048ULL) {
        next_pss += per;
    }
    locked_pss_sample = next_pss;
    request_capture(next_pss - static_cast<uint64_t>(kTrackPreMargin), kTrackCapLen, JobMode::Track, gen);
}

void NrRxProcessor::process_track(uint16_t gen) {
    if (gen != tune_gen || pending_reset) {
        return;
    }

    const uint8_t cur_scs = scs_khz;
    const auto pss = nr::track_pss_fine(
        cap_buf.data(),
        kTrackCapLen,
        pss_tpl,
        cur_scs,
        locked_nid2,
        kTrackPreMargin,
        32);

    if (!pss.found) {
        ++missed_tracks;
    } else {
        const auto sss = nr::decode_sss_and_ssb_fft(cap_buf.data(), kTrackCapLen, pss_tpl, cur_scs, pss, scratch);
        if (sss.found && sss.pci == locked_pci) {
            missed_tracks = 0u;
            cfo_hz = sss.refined_cfo_hz;
            pss_quality = pss.quality;
            rsrp_dbm = sss.rsrp_dbm;
            rsrq_db = sss.rsrq_db;
            snr_db = sss.snr_db;
            locked_pss_sample = cap_actual_start + static_cast<uint64_t>(pss.peak_pos);

            cell_info.cfo_hz = sss.refined_cfo_hz;
            cell_info.rssi_dbm = rssi_dbm;
            cell_info.rsrp_dbm = sss.rsrp_dbm;
            cell_info.rsrq_db = sss.rsrq_db;
            cell_info.snr_db = sss.snr_db;

            const auto pbch = nr::decode_pbch(sss.pci, scratch);
            bool should_push = false;
            if (pbch.dmrs_valid) {
                const bool first_dmrs = (cell_info.flags & nr::CellInfo::kFlagValidDmrs) == 0u;
                live_ssb_index = pbch.ssb_index;
                cell_info.ssb_index = pbch.ssb_index;
                cell_info.flags |= nr::CellInfo::kFlagValidDmrs;
                if (pbch.dmrs_rsrp_dbm > -140) {
                    rsrp_dbm = pbch.dmrs_rsrp_dbm;
                    cell_info.rsrp_dbm = pbch.dmrs_rsrp_dbm;
                    snr_db = pbch.dmrs_snr_db;
                    cell_info.snr_db = pbch.dmrs_snr_db;
                }
                if (sync_state < nr::SyncState::DmrsLock) {
                    sync_state = nr::SyncState::DmrsLock;
                }
                if (first_dmrs) {
                    should_push = true;
                }
            }

            if (pbch.mib_valid) {
                const bool first_mib = (cell_info.flags & nr::CellInfo::kFlagValidMib) == 0u;
                cell_info.sfn = pbch.sfn;
                cell_info.ssb_index = pbch.ssb_index;
                cell_info.common_scs_khz = pbch.common_scs_khz;
                cell_info.k_ssb = pbch.k_ssb;
                cell_info.dmrs_type_a_pos = pbch.dmrs_type_a_pos;
                cell_info.coreset0 = pbch.coreset0;
                cell_info.search_space0 = pbch.search_space0;
                cell_info.flags |= pbch.flags;
                live_sfn = pbch.sfn;
                live_ssb_index = pbch.ssb_index;
                sync_state = nr::SyncState::MibLock;
                if (first_mib) {
                    should_push = true;
                }
            } else if ((cell_info.flags & nr::CellInfo::kFlagValidMib) != 0u) {
                live_sfn = static_cast<uint16_t>((live_sfn + 2u) & 0x3FFu);
                cell_info.sfn = live_sfn;
            }

            ++track_report_div;
            if (should_push || track_report_div >= 10u) {
                track_report_div = 0u;
                if (gen == tune_gen && !pending_reset) {
                    shared_memory.application_queue.push(NrCellMessage{cell_info, gen});
                }
            }

            const uint64_t per = static_cast<uint64_t>(period_samples());
            uint64_t next_pss = locked_pss_sample + per;
            const uint64_t cur = sample_idx;
            while (next_pss < cur + static_cast<uint64_t>(kTrackPreMargin) + 2048ULL) {
                next_pss += per;
            }
            locked_pss_sample = next_pss;
            request_capture(next_pss - static_cast<uint64_t>(kTrackPreMargin), kTrackCapLen, JobMode::Track, gen);
            return;
        }
        ++missed_tracks;
    }

    if (missed_tracks >= 6u) {
        reset_worker_state();
        return;
    }

    const uint64_t per = static_cast<uint64_t>(period_samples());
    uint64_t next_pss = locked_pss_sample + per;
    const uint64_t cur = sample_idx;
    while (next_pss < cur + static_cast<uint64_t>(kTrackPreMargin) + 2048ULL) {
        next_pss += per;
    }
    locked_pss_sample = next_pss;
    request_capture(next_pss - static_cast<uint64_t>(kTrackPreMargin), kTrackCapLen, JobMode::Track, gen);
}

void NrRxProcessor::worker_run() {
    while (!chThdShouldTerminate()) {
        if (pending_reset) {
            pending_reset = false;
            reset_worker_state();
        }

        if (settle_blocks > 0u) {
            chThdSleepMilliseconds(4);
            continue;
        }

        if (!cap_active && !job_ready) {
            if (!signal_present && sync_state == nr::SyncState::Searching) {
                chThdSleepMilliseconds(5);
                continue;
            }
            const uint16_t gen = tune_gen;
            const uint64_t per = static_cast<uint64_t>(period_samples());
            const uint64_t cur = sample_idx;
            while (acq_epoch + static_cast<uint64_t>(acq_phase_offset) < cur + 512ULL) {
                acq_epoch += per;
            }
            request_capture(acq_epoch + static_cast<uint64_t>(acq_phase_offset), kAcqCapLen, JobMode::Acquire, gen);
        }

        chBSemWaitTimeout(&worker_sem_, MS2ST(25));
        if (chThdShouldTerminate()) {
            break;
        }

        if (pending_reset) {
            pending_reset = false;
            reset_worker_state();
            continue;
        }

        if (job_ready) {
            job_ready = false;
            mem_barrier();
            if (cap_mode == JobMode::Acquire) {
                process_acquire(cap_gen);
            } else {
                process_track(cap_gen);
            }
        }
    }
}

void NrRxProcessor::publish_telemetry() {
    const NrTelemetryMessage msg{
        sync_state,
        rssi_dbm,
        rsrp_dbm,
        rsrq_db,
        snr_db,
        cfo_hz,
        live_pci,
        live_sfn,
        pss_quality,
        tune_gen,
        live_ssb_index,
        signal_present};
    shared_memory.application_queue.push(msg);
    peak_rssi_dbm = -120;
}

void NrRxProcessor::execute(const buffer_c8_t& buffer) {
    if (!configured) {
        return;
    }

    const size_t n = buffer.count;
    const complex8_t* const src = buffer.p;
    const uint64_t block_base = sample_idx;
    const uint64_t block_end = block_base + n;

    if (settle_blocks > 0u) {
        --settle_blocks;
    } else {
        uint32_t blk_pwr = 0u;
        for (size_t i = 0u; i < n; i += 8u) {
            const int32_t ri = src[i].real();
            const int32_t rq = src[i].imag();
            blk_pwr += static_cast<uint32_t>(ri * ri + rq * rq);
        }

        pwr_acc += blk_pwr >> 3;
        ++pwr_blocks;
        if (pwr_blocks >= 4u) {
            const int8_t blk_dbm = adc_power_to_dbm(pwr_acc >> 7);
            if (blk_dbm > peak_rssi_dbm) {
                peak_rssi_dbm = blk_dbm;
            }
            rssi_dbm = peak_rssi_dbm;
            signal_present = (peak_rssi_dbm >= squelch_dbm);
            pwr_acc = 0u;
            pwr_blocks = 0u;
        }

        if (cap_active && block_end > cap_start_sample) {
            size_t src_off = 0u;
            if (cap_filled == 0u) {
                if (cap_start_sample > block_base) {
                    src_off = static_cast<size_t>(cap_start_sample - block_base);
                }
                cap_actual_start = block_base + src_off;
            }
            const size_t avail = n - src_off;
            const size_t remain = cap_target_len - cap_filled;
            const size_t to_copy = (avail < remain) ? avail : remain;
            if (to_copy > 0u) {
                std::memcpy(&cap_buf[cap_filled], &src[src_off], to_copy * sizeof(complex8_t));
                cap_filled += to_copy;
            }
            if (cap_filled >= cap_target_len) {
                cap_active = false;
                mem_barrier();
                job_ready = true;
                chBSemSignal(&worker_sem_);
            }
        }
    }

    sample_idx = block_end;

    ++telemetry_blocks;
    const uint32_t telem_div = (scs_khz == 30u) ? 75u : 38u;
    if (telemetry_blocks >= telem_div) {
        telemetry_blocks = 0u;
        publish_telemetry();
    }
}

void NrRxProcessor::on_message(const Message* const message) {
    if (message->id != Message::ID::NrRxConfigure) {
        return;
    }
    const auto& cfg = *reinterpret_cast<const NrRxConfigureMessage*>(message);
    carrier_hz = cfg.carrier_hz;
    squelch_dbm = cfg.squelch_dbm;
    const uint8_t new_scs = (cfg.scs_khz == 15u) ? 15u : 30u;
    const bool scs_changed = (new_scs != scs_khz);
    scs_khz = new_scs;
    if (scs_changed) {
        baseband_thread.set_sampling_rate((new_scs == 30u) ? nr::kFs30k : nr::kFs15k);
    }
    tune_gen = cfg.tune_gen;
    if (cfg.reset_sync || scs_changed) {
        cap_active = false;
        job_ready = false;
        settle_blocks = (new_scs == 30u) ? 24u : 12u;
        pwr_acc = 0u;
        pwr_blocks = 0u;
        peak_rssi_dbm = -120;
        telemetry_blocks = 0u;
        rssi_dbm = -120;
        signal_present = false;
        pending_reset = true;
        mem_barrier();
        chBSemSignal(&worker_sem_);
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<NrRxProcessor>()};
    event_dispatcher.run();
    return 0;
}

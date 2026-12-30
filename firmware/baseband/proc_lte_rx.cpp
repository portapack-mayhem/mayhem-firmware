#include "proc_lte_rx.hpp"

#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

#include <cstring>

namespace {

alignas(LteRxProcessor) static uint8_t lte_processor_storage[sizeof(LteRxProcessor)];

WORKING_AREA(lte_worker_wa, 2048);

msg_t lte_worker_main(void* arg) {
    static_cast<LteRxProcessor*>(arg)->worker_run();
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

void* LteRxProcessor::operator new(size_t size) {
    (void)size;
    std::memset(lte_processor_storage, 0, sizeof(lte_processor_storage));
    return lte_processor_storage;
}

void LteRxProcessor::operator delete(void* ptr) noexcept {
    (void)ptr;
}

LteRxProcessor::LteRxProcessor() {
    lte::init_pss_templates(pss_tpl, scratch);
    reset_worker_state();
    chBSemInit(&worker_sem_, TRUE);
    worker_thread_ = chThdCreateStatic(lte_worker_wa, sizeof(lte_worker_wa), NORMALPRIO - 10, lte_worker_main, this);
    configured = true;
    baseband_thread.start();
}

LteRxProcessor::~LteRxProcessor() {
    configured = false;
    if (worker_thread_) {
        chThdTerminate(worker_thread_);
        chBSemSignal(&worker_sem_);
        chThdWait(worker_thread_);
        worker_thread_ = nullptr;
    }
}

void LteRxProcessor::reset_worker_state() {
    cap_active = false;
    job_ready = false;
    sync_state = lte::SyncState::Searching;
    locked_pss_sample = 0ULL;
    sfn_frame_sample = 0ULL;
    locked_pci = 0u;
    locked_nid2 = 0u;
    locked_tdd = false;
    locked_ext_cp = false;
    missed_tracks = 0u;
    track_report_div = 0u;
    live_pci = 0u;
    live_sfn = 0u;
    pss_quality = 0u;
    cfo_hz = 0;
    rsrp_dbm = -140;
    rsrq_db = -20;
    snr_db = 0;
    cell_info = lte::CellInfo{};
    cell_info.rssi_dbm = rssi_dbm;
}

void LteRxProcessor::request_capture(uint64_t start_sample, size_t len, JobMode mode, uint16_t gen) {
    cap_start_sample = start_sample;
    cap_target_len = len;
    cap_filled = 0u;
    cap_mode = mode;
    cap_gen = gen;
    job_ready = false;
    mem_barrier();
    cap_active = true;
}

void LteRxProcessor::process_acquire(uint16_t gen) {
    if (gen != tune_gen || pending_reset) {
        return;
    }

    const auto pss = lte::detect_pss(
        cap_buf.data(),
        kAcqCapLen,
        pss_tpl,
        kPreMargin,
        kPreMargin + static_cast<int32_t>(lte::kHalfFrameSamples),
        scratch);

    if (gen != tune_gen || pending_reset) {
        return;
    }

    if (!pss.found) {
        sync_state = lte::SyncState::Searching;
        pss_quality = 0u;
        return;
    }

    pss_quality = pss.quality;
    cfo_hz = pss.cfo_hz;
    sync_state = lte::SyncState::PssLock;

    const auto sss = lte::decode_sss(cap_buf.data(), kAcqCapLen, pss_tpl, pss, scratch);
    if (gen != tune_gen || pending_reset) {
        return;
    }

    if (!sss.found) {
        return;
    }

    locked_pci = sss.pci;
    locked_nid2 = sss.nid2;
    locked_tdd = sss.is_tdd;
    locked_ext_cp = sss.ext_cp;
    locked_pss_sample = cap_actual_start + static_cast<uint64_t>(pss.peak_pos);
    missed_tracks = 0u;
    live_pci = sss.pci;
    snr_db = sss.snr_db;
    sync_state = lte::SyncState::SssLock;

    cell_info.pci = sss.pci;
    cell_info.nid1 = sss.nid1;
    cell_info.nid2 = sss.nid2;
    cell_info.cfo_hz = pss.cfo_hz;
    cell_info.rssi_dbm = rssi_dbm;
    cell_info.snr_db = sss.snr_db;
    cell_info.flags |= lte::CellInfo::kFlagValidSss;
    if (sss.is_tdd) {
        cell_info.flags |= lte::CellInfo::kFlagTdd;
    } else {
        cell_info.flags &= static_cast<uint8_t>(~lte::CellInfo::kFlagTdd);
    }
    if (sss.ext_cp) {
        cell_info.flags |= lte::CellInfo::kFlagExtCp;
    } else {
        cell_info.flags &= static_cast<uint8_t>(~lte::CellInfo::kFlagExtCp);
    }

    lte::CrsMetrics crs{};
    lte::PbchResult pbch{};
    lte::process_crs_and_pbch(
        cap_buf.data(),
        kAcqCapLen,
        pss.peak_pos,
        pss.cfo_step_32,
        sss,
        scratch,
        crs,
        pbch);

    if (crs.valid) {
        rsrp_dbm = crs.rsrp_dbm;
        rsrq_db = crs.rsrq_db;
        snr_db = crs.snr_db;
        cell_info.rsrp_dbm = crs.rsrp_dbm;
        cell_info.rsrq_db = crs.rsrq_db;
        cell_info.snr_db = crs.snr_db;
    }

    if (pbch.valid) {
        cell_info.bw_idx = pbch.bw_idx;
        cell_info.tx_antennas = pbch.tx_antennas;
        cell_info.phich_dur = pbch.phich_dur;
        cell_info.phich_ng = pbch.phich_ng;
        cell_info.sfn = pbch.sfn;
        cell_info.flags |= lte::CellInfo::kFlagValidMib;
        live_sfn = pbch.sfn;
        sfn_frame_sample = (sss.subframe == 0u) ? locked_pss_sample : (locked_pss_sample - lte::kHalfFrameSamples);
        sync_state = lte::SyncState::MibLock;
    }

    if (gen == tune_gen && !pending_reset) {
        shared_memory.application_queue.push(LteCellMessage{cell_info, gen});
    }

    uint64_t next_sf0_pss = locked_pss_sample + ((sss.subframe == 0u) ? lte::kFrameSamples : lte::kHalfFrameSamples);
    const uint64_t cur = sample_idx;
    while (next_sf0_pss < cur + static_cast<uint64_t>(kPreMargin) + 2048ULL) {
        next_sf0_pss += lte::kFrameSamples;
    }
    locked_pss_sample = next_sf0_pss;
    request_capture(next_sf0_pss - static_cast<uint64_t>(kPreMargin), kTrackCapLen, JobMode::Track, gen);
}

void LteRxProcessor::process_track(uint16_t gen) {
    if (gen != tune_gen || pending_reset) {
        return;
    }

    const auto pss = lte::track_pss_fine(
        cap_buf.data(),
        kTrackCapLen,
        pss_tpl,
        locked_nid2,
        kPreMargin,
        24);

    if (!pss.found) {
        ++missed_tracks;
    } else {
        const auto sss = lte::decode_sss(cap_buf.data(), kTrackCapLen, pss_tpl, pss, scratch);
        if (sss.found && sss.pci == locked_pci) {
            missed_tracks = 0u;
            cfo_hz = pss.cfo_hz;
            pss_quality = pss.quality;
            locked_pss_sample = cap_actual_start + static_cast<uint64_t>(pss.peak_pos);
            const uint64_t frame_sample =
                (sss.subframe == 0u) ? locked_pss_sample : (locked_pss_sample - lte::kHalfFrameSamples);

            lte::CrsMetrics crs{};
            lte::PbchResult pbch{};
            lte::process_crs_and_pbch(
                cap_buf.data(),
                kTrackCapLen,
                pss.peak_pos,
                pss.cfo_step_32,
                sss,
                scratch,
                crs,
                pbch);

            if (crs.valid) {
                rsrp_dbm = crs.rsrp_dbm;
                rsrq_db = crs.rsrq_db;
                snr_db = crs.snr_db;
                cell_info.rsrp_dbm = crs.rsrp_dbm;
                cell_info.rsrq_db = crs.rsrq_db;
                cell_info.snr_db = crs.snr_db;
            }
            cell_info.cfo_hz = pss.cfo_hz;
            cell_info.rssi_dbm = rssi_dbm;

            bool should_push = false;
            if (pbch.valid) {
                const bool first_mib = (cell_info.flags & lte::CellInfo::kFlagValidMib) == 0u;
                cell_info.bw_idx = pbch.bw_idx;
                cell_info.tx_antennas = pbch.tx_antennas;
                cell_info.phich_dur = pbch.phich_dur;
                cell_info.phich_ng = pbch.phich_ng;
                cell_info.sfn = pbch.sfn;
                cell_info.flags |= lte::CellInfo::kFlagValidMib;
                live_sfn = pbch.sfn;
                sfn_frame_sample = frame_sample;
                sync_state = lte::SyncState::MibLock;
                if (first_mib) {
                    should_push = true;
                }
            } else if ((cell_info.flags & lte::CellInfo::kFlagValidMib) != 0u) {
                if (frame_sample >= sfn_frame_sample) {
                    const uint64_t delta = frame_sample - sfn_frame_sample;
                    const uint32_t elapsed_frames = static_cast<uint32_t>(
                        (delta + (lte::kFrameSamples / 2u)) / lte::kFrameSamples);
                    live_sfn = static_cast<uint16_t>((live_sfn + elapsed_frames) & 0x3FFu);
                    cell_info.sfn = live_sfn;
                }
                sfn_frame_sample = frame_sample;
            }

            ++track_report_div;
            if (should_push || track_report_div >= 10u) {
                track_report_div = 0u;
                if (gen == tune_gen && !pending_reset) {
                    shared_memory.application_queue.push(LteCellMessage{cell_info, gen});
                }
            }

            uint64_t next_sf0_pss = locked_pss_sample + ((sss.subframe == 0u) ? (lte::kFrameSamples * 2u) : lte::kHalfFrameSamples);
            const uint64_t cur = sample_idx;
            while (next_sf0_pss < cur + static_cast<uint64_t>(kPreMargin) + 2048ULL) {
                next_sf0_pss += lte::kFrameSamples;
            }
            locked_pss_sample = next_sf0_pss;
            request_capture(next_sf0_pss - static_cast<uint64_t>(kPreMargin), kTrackCapLen, JobMode::Track, gen);
            return;
        }
        ++missed_tracks;
    }

    if (missed_tracks >= 6u) {
        reset_worker_state();
        return;
    }

    uint64_t next_sf0_pss = locked_pss_sample + lte::kFrameSamples * 2u;
    const uint64_t cur = sample_idx;
    while (next_sf0_pss < cur + static_cast<uint64_t>(kPreMargin) + 2048ULL) {
        next_sf0_pss += lte::kFrameSamples;
    }
    locked_pss_sample = next_sf0_pss;
    request_capture(next_sf0_pss - static_cast<uint64_t>(kPreMargin), kTrackCapLen, JobMode::Track, gen);
}

void LteRxProcessor::worker_run() {
    while (!chThdShouldTerminate()) {
        if (pending_reset) {
            pending_reset = false;
            reset_worker_state();
        }

        if (settle_blocks > 0u) {
            chThdSleepMilliseconds(10);
            continue;
        }

        if (!cap_active && !job_ready) {
            if (!signal_present && sync_state == lte::SyncState::Searching) {
                chThdSleepMilliseconds(20);
                continue;
            }
            const uint16_t gen = tune_gen;
            request_capture(sample_idx + 2048ULL, kAcqCapLen, JobMode::Acquire, gen);
        }

        chBSemWaitTimeout(&worker_sem_, MS2ST(50));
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

void LteRxProcessor::publish_telemetry() {
    const LteTelemetryMessage msg{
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
        signal_present};
    shared_memory.application_queue.push(msg);
}

void LteRxProcessor::execute(const buffer_c8_t& buffer) {
    if (!configured) {
        return;
    }

    const size_t n = buffer.count;
    const complex8_t* const src = buffer.p;
    const uint64_t block_base = sample_idx;
    const uint64_t block_end = block_base + n;

    uint32_t blk_pwr = 0u;
    for (size_t i = 0u; i < n; i += 4u) {
        const int32_t ri = src[i].real();
        const int32_t rq = src[i].imag();
        blk_pwr += static_cast<uint32_t>(ri * ri + rq * rq);
    }

    pwr_acc += blk_pwr >> 4;
    ++pwr_blocks;
    if (pwr_blocks >= 4u) {
        rssi_dbm = adc_power_to_dbm(pwr_acc >> 7);
        signal_present = (rssi_dbm >= squelch_dbm);
        pwr_acc = 0u;
        pwr_blocks = 0u;
    }

    if (settle_blocks > 0u) {
        --settle_blocks;
    } else if (cap_active && block_end > cap_start_sample) {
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

    sample_idx = block_end;

    ++telemetry_blocks;
    if (telemetry_blocks >= kTelemetryBlocks) {
        telemetry_blocks = 0u;
        publish_telemetry();
    }
}

void LteRxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::LteRxConfigure) {
        const auto cfg = static_cast<const LteRxConfigureMessage*>(message);
        carrier_hz = cfg->carrier_hz;
        squelch_dbm = cfg->squelch_dbm;
        tune_gen = cfg->tune_gen;
        if (cfg->reset_sync) {
            cap_active = false;
            job_ready = false;
            settle_blocks = 12u;
            pending_reset = true;
            chBSemSignal(&worker_sem_);
        }
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<LteRxProcessor>()};
    event_dispatcher.run();
    return 0;
}

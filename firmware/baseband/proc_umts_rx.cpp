#include "proc_umts_rx.hpp"

#include <cstring>

#include "ch.h"
#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

namespace {

alignas(8) uint8_t umts_processor_storage[sizeof(UmtsRxProcessor)];
WORKING_AREA(umts_worker_wa, 2048);

msg_t umts_worker_entry(void* arg) {
    static_cast<UmtsRxProcessor*>(arg)->worker_run();
    return 0;
}

}  // namespace

void* UmtsRxProcessor::operator new(size_t) {
    return umts_processor_storage;
}

void UmtsRxProcessor::operator delete(void*) noexcept {
}

UmtsRxProcessor::UmtsRxProcessor() {
    chBSemInit(&worker_sem_, TRUE);
    worker_thread_ = chThdCreateStatic(
        umts_worker_wa,
        sizeof(umts_worker_wa),
        NORMALPRIO - 1,
        umts_worker_entry,
        this);
}

UmtsRxProcessor::~UmtsRxProcessor() {
    if (worker_thread_ != nullptr) {
        chThdTerminate(worker_thread_);
        chBSemSignal(&worker_sem_);
        chThdWait(worker_thread_);
        worker_thread_ = nullptr;
    }
}

void UmtsRxProcessor::reset_worker_state() {
    cap_mode = CapMode::Idle;
    job_ready = false;
    bch_slot_ready = false;
    bch_timing_nudge = 0;

    sync_state = umts::SyncState::Searching;
    psch_pass = 0u;
    locked_scg = 0u;
    locked_psc = 0u;
    use_sttd = false;
    bch_frame_count = 0u;
    bch_parity_lock_val = 0u;
    low_cpich_frames = 0u;
    bch_report_div = 0u;

    live_psc = 0u;
    live_sfn = 0u;
    psch_quality = 0u;
    cfo_hz = 0;
    rscp_dbm = -140;
    ecio_db = -24;
    snr_db = 0;

    rrc_state.reset();
    cell_info = {};
    scratch.bch.vit.running = false;
    umts::psch_clear_acc(scratch.psch.acc);
}

void UmtsRxProcessor::request_psch_capture(uint64_t start_sample, uint16_t gen) {
    cap_mode = CapMode::Idle;
    job_ready = false;
    cap_gen = gen;
    cap_target_len = kCapBufLen;
    cap_filled = 0u;
    cap_start_sample = start_sample;
    cap_mode = CapMode::Psch;
}

void UmtsRxProcessor::request_ssch_capture(uint64_t first_slot_sample, uint16_t gen) {
    cap_mode = CapMode::Idle;
    job_ready = false;
    cap_gen = gen;
    ssch_slot_idx = 0u;
    ssch_slot_filled = 0u;
    ssch_next_sample = first_slot_sample;
    cap_mode = CapMode::Ssch;
}

void UmtsRxProcessor::request_cpich_capture(uint64_t frame_start_sample, uint16_t gen) {
    cap_mode = CapMode::Idle;
    job_ready = false;
    cap_gen = gen;
    cap_target_len = umts::kSamplesPerSlot * 2u;
    cap_filled = 0u;
    cap_start_sample = frame_start_sample;
    cap_mode = CapMode::Cpich;
}

void UmtsRxProcessor::start_bch_stream(uint64_t first_slot_sample, uint16_t gen) {
    cap_mode = CapMode::Idle;
    job_ready = false;
    bch_slot_ready = false;
    cap_gen = gen;
    bch_next_sample = first_slot_sample;
    bch_slot_idx = 0u;
    bch_ping = 0u;
    bch_filled = 0u;
    bch_timing_nudge = 0;
    cap_mode = CapMode::Bch;
}

void UmtsRxProcessor::execute(const buffer_c8_t& buffer) {
    const size_t n = buffer.count;
    const uint64_t block_start = sample_idx;
    sample_idx = block_start + n;

    if (!configured) {
        return;
    }

    if (settle_blocks > 0u) {
        --settle_blocks;
        return;
    }

    int32_t sum_i = 0;
    int32_t sum_q = 0;
    uint32_t block_pwr = 0u;
    const size_t step = 8u;
    const size_t cnt = n / step;
    for (size_t i = 0u; i < n; i += step) {
        const int32_t ri = buffer.p[i].real();
        const int32_t rq = buffer.p[i].imag();
        sum_i += ri;
        sum_q += rq;
        block_pwr += static_cast<uint32_t>(ri * ri + rq * rq);
    }

    if (cnt > 0u) {
        const int32_t mean_i_q12 = (sum_i << 12) / static_cast<int32_t>(cnt);
        const int32_t mean_q_q12 = (sum_q << 12) / static_cast<int32_t>(cnt);
        dc_i_q12 += (mean_i_q12 - dc_i_q12) >> 4;
        dc_q_q12 += (mean_q_q12 - dc_q_q12) >> 4;
        dc_i_q4 = static_cast<int16_t>(dc_i_q12 >> 8);
        dc_q_q4 = static_cast<int16_t>(dc_q_q12 >> 8);

        const uint32_t mean_pwr = block_pwr / static_cast<uint32_t>(cnt);
        const int8_t inst_dbm = umts::rssi_dbm_from_power(mean_pwr);
        if (inst_dbm > peak_rssi_dbm) {
            peak_rssi_dbm = inst_dbm;
        }
        pwr_acc += mean_pwr;
        ++pwr_blocks;
        if (pwr_blocks >= 32u) {
            const uint32_t avg_pwr = pwr_acc >> 5;
            const int8_t avg_dbm = umts::rssi_dbm_from_power(avg_pwr);
            rssi_dbm = (peak_rssi_dbm > avg_dbm) ? peak_rssi_dbm : avg_dbm;
            signal_present = (rssi_dbm >= squelch_dbm);
            pwr_acc = 0u;
            pwr_blocks = 0u;
            peak_rssi_dbm = -120;
        }
    }

    ++telemetry_blocks;
    if (telemetry_blocks >= 225u) {
        telemetry_blocks = 0u;
        publish_telemetry();
    }

    const CapMode mode = cap_mode;
    if (mode == CapMode::Idle) {
        return;
    }

    if (mode == CapMode::Psch || mode == CapMode::Cpich) {
        if (cap_filled == 0u) {
            const uint64_t target = cap_start_sample;
            if (target == 0ULL) {
                cap_actual_start = block_start;
                const size_t take = (n < cap_target_len) ? n : cap_target_len;
                std::memcpy(cap_buf.data(), buffer.p, take * sizeof(complex8_t));
                cap_filled = take;
            } else if (block_start + n > target) {
                uint64_t adj_target = target;
                if (adj_target < block_start && mode == CapMode::Psch) {
                    const uint32_t late = static_cast<uint32_t>((block_start - adj_target) & 0xFFFFFFFFULL);
                    const uint32_t k = (late + umts::kSamplesPerSlot - 1u) / umts::kSamplesPerSlot;
                    adj_target += static_cast<uint64_t>(k) * umts::kSamplesPerSlot;
                }
                if (block_start + n > adj_target) {
                    const size_t off = (adj_target > block_start) ? static_cast<size_t>(adj_target - block_start) : 0u;
                    cap_actual_start = block_start + off;
                    const size_t avail = n - off;
                    const size_t take = (avail < cap_target_len) ? avail : cap_target_len;
                    std::memcpy(cap_buf.data(), buffer.p + off, take * sizeof(complex8_t));
                    cap_filled = take;
                }
            }
        } else {
            const size_t rem = cap_target_len - cap_filled;
            const size_t take = (n < rem) ? n : rem;
            std::memcpy(cap_buf.data() + cap_filled, buffer.p, take * sizeof(complex8_t));
            cap_filled += take;
        }

        if (cap_filled >= cap_target_len) {
            cap_mode = CapMode::Idle;
            job_ready = true;
            chBSemSignal(&worker_sem_);
        }
        return;
    }

    if (mode == CapMode::Ssch) {
        size_t pos = 0u;
        while (pos < n && cap_mode == CapMode::Ssch) {
            const uint64_t cur_s = block_start + pos;
            const uint64_t target = ssch_next_sample + ssch_slot_filled;
            if (cur_s + (n - pos) <= target) {
                break;
            }
            if (cur_s < target) {
                pos += static_cast<size_t>(target - cur_s);
                continue;
            }
            const size_t rem = umts::kHeaderSamples - ssch_slot_filled;
            const size_t avail = n - pos;
            const size_t take = (avail < rem) ? avail : rem;
            const size_t dst = static_cast<size_t>(ssch_slot_idx) * umts::kHeaderSamples + ssch_slot_filled;
            std::memcpy(cap_buf.data() + dst, buffer.p + pos, take * sizeof(complex8_t));
            ssch_slot_filled += take;
            pos += take;

            if (ssch_slot_filled >= umts::kHeaderSamples) {
                ssch_slot_filled = 0u;
                ssch_next_sample += umts::kSamplesPerSlot;
                ++ssch_slot_idx;
                if (ssch_slot_idx >= umts::kSlotsPerFrame) {
                    cap_mode = CapMode::Idle;
                    job_ready = true;
                    chBSemSignal(&worker_sem_);
                    break;
                }
            }
        }
        return;
    }

    if (mode == CapMode::Bch) {
        size_t pos = 0u;
        while (pos < n && cap_mode == CapMode::Bch) {
            const uint64_t cur_s = block_start + pos;
            const uint64_t target = bch_next_sample + bch_filled;
            if (cur_s + (n - pos) <= target) {
                break;
            }
            if (cur_s < target) {
                pos += static_cast<size_t>(target - cur_s);
                continue;
            }
            const size_t rem = umts::kSamplesPerSlot - bch_filled;
            const size_t avail = n - pos;
            const size_t take = (avail < rem) ? avail : rem;
            const size_t dst = static_cast<size_t>(bch_ping) * umts::kSamplesPerSlot + bch_filled;
            std::memcpy(cap_buf.data() + dst, buffer.p + pos, take * sizeof(complex8_t));
            bch_filled += take;
            pos += take;

            if (bch_filled >= umts::kSamplesPerSlot) {
                bch_filled = 0u;
                const int8_t nudge = bch_timing_nudge;
                bch_timing_nudge = 0;
                bch_next_sample = static_cast<uint64_t>(
                    static_cast<int64_t>(bch_next_sample + umts::kSamplesPerSlot) + nudge);
                bch_ready_ping = bch_ping;
                bch_ready_slot = bch_slot_idx;
                bch_slot_idx = static_cast<uint8_t>((bch_slot_idx + 1u) % umts::kSlotsPerFrame);
                bch_ping ^= 1u;
                bch_slot_ready = true;
                chBSemSignal(&worker_sem_);
            }
        }
    }
}

void UmtsRxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::UmtsRxConfigure) {
        const auto& cfg = *reinterpret_cast<const UmtsRxConfigureMessage*>(message);
        carrier_hz = cfg.carrier_hz;
        squelch_dbm = cfg.squelch_dbm;
        tune_gen = cfg.tune_gen;
        if (cfg.reset_sync || !configured) {
            configured = true;
            settle_blocks = 16u;
            pwr_acc = 0u;
            pwr_blocks = 0u;
            peak_rssi_dbm = -120;
            rssi_dbm = -120;
            signal_present = false;
            pending_reset = true;
            cap_mode = CapMode::Idle;
            chBSemSignal(&worker_sem_);
        }
    }
}

void UmtsRxProcessor::publish_telemetry() {
    const UmtsTelemetryMessage msg{
        sync_state,
        rssi_dbm,
        rscp_dbm,
        ecio_db,
        snr_db,
        cfo_hz,
        live_psc,
        live_sfn,
        psch_quality,
        tune_gen,
        signal_present};
    shared_memory.application_queue.push(msg);
}

void UmtsRxProcessor::publish_cell() {
    const UmtsCellMessage msg{cell_info, tune_gen};
    shared_memory.application_queue.push(msg);
}

void UmtsRxProcessor::process_psch(uint16_t gen) {
    if (gen != tune_gen || pending_reset) {
        return;
    }

    if (psch_pass == 0u) {
        umts::psch_clear_acc(scratch.psch.acc);
        psch_epoch_sample = cap_actual_start;
    }

    umts::psch_accumulate_2slots(
        cap_buf.data(),
        kCapBufLen,
        dc_i_q4,
        dc_q_q4,
        scratch.psch.acc,
        scratch.psch.inner_i,
        scratch.psch.inner_q);
    ++psch_pass;

    if (psch_pass < 3u) {
        const uint64_t now = sample_idx + 2048u;
        const uint64_t diff = (now > psch_epoch_sample) ? (now - psch_epoch_sample) : 0ULL;
        const uint32_t diff32 = static_cast<uint32_t>(diff & 0xFFFFFFFFULL);
        const uint32_t rem = diff32 % umts::kSamplesPerSlot;
        const uint64_t next_start = now + ((rem == 0u) ? 0u : (umts::kSamplesPerSlot - rem));
        request_psch_capture(next_start, gen);
        return;
    }

    const umts::PschResult pr = umts::psch_find_peak(
        cap_buf.data(),
        kCapBufLen,
        dc_i_q4,
        dc_q_q4,
        scratch.psch.acc,
        6u);
    psch_quality = pr.quality;
    psch_pass = 0u;

    if (!pr.found) {
        sync_state = umts::SyncState::Searching;
        return;
    }

    cfo_hz = pr.coarse_cfo_hz;
    sync_state = umts::SyncState::SlotLock;

    const uint64_t base_slot = psch_epoch_sample + pr.lag;
    const uint64_t now = sample_idx + 2048u;
    uint64_t next_slot = base_slot;
    if (now > base_slot) {
        const uint32_t diff32 = static_cast<uint32_t>((now - base_slot) & 0xFFFFFFFFULL);
        const uint32_t k = (diff32 + umts::kSamplesPerSlot - 1u) / umts::kSamplesPerSlot;
        next_slot = base_slot + static_cast<uint64_t>(k) * umts::kSamplesPerSlot;
    }
    slot_anchor_sample = next_slot;
    request_ssch_capture(next_slot, gen);
}

void UmtsRxProcessor::process_ssch(uint16_t gen) {
    if (gen != tune_gen || pending_reset) {
        return;
    }

    const umts::SschResult sr = umts::detect_ssch(
        cap_buf.data(),
        dc_i_q4,
        dc_q_q4,
        cfo_hz,
        scratch);

    if (!sr.found) {
        sync_state = umts::SyncState::Searching;
        return;
    }

    locked_scg = sr.scg;
    use_sttd = sr.sttd;
    cfo_hz = sr.refined_cfo_hz;
    sync_state = umts::SyncState::FrameLock;

    const uint64_t f0 = slot_anchor_sample + static_cast<uint64_t>(sr.slot0_offset) * umts::kSamplesPerSlot;
    const uint64_t now = sample_idx + 2048u;
    uint64_t next_frame = f0;
    if (now > f0) {
        const uint32_t diff32 = static_cast<uint32_t>((now - f0) & 0xFFFFFFFFULL);
        const uint32_t m = (diff32 + umts::kSamplesPerFrame - 1u) / umts::kSamplesPerFrame;
        next_frame = f0 + static_cast<uint64_t>(m) * umts::kSamplesPerFrame;
    }
    frame_anchor_sample = next_frame;
    request_cpich_capture(next_frame, gen);
}

void UmtsRxProcessor::process_cpich(uint16_t gen) {
    if (gen != tune_gen || pending_reset) {
        return;
    }

    const umts::CpichResult cr = umts::detect_cpich_psc(
        cap_buf.data(),
        umts::kSamplesPerSlot * 2u,
        dc_i_q4,
        dc_q_q4,
        locked_scg,
        cfo_hz,
        rssi_dbm);

    if (!cr.found) {
        sync_state = umts::SyncState::Searching;
        return;
    }

    locked_psc = cr.psc;
    live_psc = cr.psc;
    cfo_hz = cr.fine_cfo_hz;
    rscp_dbm = cr.rscp_dbm;
    ecio_db = cr.ecio_db;
    snr_db = cr.snr_db;
    if (cr.sttd) {
        use_sttd = true;
    }

    cell_info = {};
    cell_info.psc = locked_psc;
    cell_info.scg = locked_scg;
    cell_info.rscp_dbm = rscp_dbm;
    cell_info.ecio_db = ecio_db;
    cell_info.rssi_dbm = rssi_dbm;
    cell_info.snr_db = snr_db;
    cell_info.cfo_hz = cfo_hz;
    cell_info.psch_quality = psch_quality;
    cell_info.flags = use_sttd ? umts::kFlagSttd : 0u;

    sync_state = umts::SyncState::PscLock;
    publish_cell();

    rrc_state.reset();
    scratch.bch.vit.running = false;
    bch_frame_count = 0u;
    low_cpich_frames = 0u;
    bch_report_div = 0u;

    umts::init_frame_code(locked_psc, scratch.bch.frame_code);

    const uint64_t now = sample_idx + 2048u;
    const uint32_t diff32 = (now > frame_anchor_sample)
                                ? static_cast<uint32_t>((now - frame_anchor_sample) & 0xFFFFFFFFULL)
                                : 0u;
    const uint32_t m = (diff32 + umts::kSamplesPerFrame - 1u) / umts::kSamplesPerFrame;
    const uint64_t next_frame = frame_anchor_sample + static_cast<uint64_t>(m) * umts::kSamplesPerFrame;
    start_bch_stream(next_frame, gen);
}

void UmtsRxProcessor::process_bch_slot(uint16_t gen, uint8_t ping_idx, uint8_t slot_idx) {
    if (gen != tune_gen || pending_reset) {
        return;
    }

    const complex8_t* sp = cap_buf.data() + static_cast<size_t>(ping_idx) * umts::kSamplesPerSlot;
    const uint8_t fbuf = static_cast<uint8_t>(bch_frame_count & 1u);
    int8_t* slot_llrs = scratch.bch.frame_llrs[fbuf] + static_cast<size_t>(slot_idx) * 18u;

    umts::SlotDemodMetrics m{};
    umts::demod_slot_cpich_pccpch(
        sp,
        umts::kSamplesPerSlot,
        dc_i_q4,
        dc_q_q4,
        scratch.bch.frame_code + static_cast<size_t>(slot_idx) * 160u,
        cfo_hz,
        use_sttd,
        (slot_idx == 0u),
        slot_llrs,
        rssi_dbm,
        m);

    if (m.cpich_h1_pwr > 8) {
        int32_t new_cfo = static_cast<int32_t>(cfo_hz) + (m.cfo_err_hz >> 3);
        if (new_cfo > 25000) new_cfo = 25000;
        if (new_cfo < -25000) new_cfo = -25000;
        cfo_hz = static_cast<int16_t>(new_cfo);

        rscp_dbm = static_cast<int16_t>((rscp_dbm * 3 + m.rscp_dbm) >> 2);
        ecio_db = static_cast<int8_t>((ecio_db * 3 + m.ecio_db) >> 2);
        snr_db = static_cast<int8_t>((snr_db * 3 + m.snr_db) >> 2);
    }

    if (slot_idx == 0u && m.timing_err != 0) {
        bch_timing_nudge = m.timing_err;
    }

    if (scratch.bch.vit.running) {
        scratch.bch.vit.run_steps(18u);
    }

    if (slot_idx == umts::kSlotsPerFrame - 1u) {
        if (m.cpich_h1_pwr < 6) {
            ++low_cpich_frames;
        } else {
            low_cpich_frames = 0u;
        }

        if (scratch.bch.vit.running) {
            const bool crc_ok = scratch.bch.vit.finish(scratch.bch.dec_bits);
            if (crc_ok) {
                const uint8_t old_flags = cell_info.flags;
                const uint16_t old_mcc = cell_info.mcc;
                const uint16_t old_mnc = cell_info.mnc;
                const uint16_t old_lac = cell_info.lac;
                const uint32_t old_cid = cell_info.cell_id;

                if (umts::parse_bch_rrc(scratch.bch.dec_bits, rrc_state, cell_info)) {
                    live_sfn = cell_info.sfn;
                    sync_state = umts::SyncState::BchLock;
                    bch_parity_lock_val = static_cast<uint8_t>((bch_frame_count - 1u) & 1u);
                    cell_info.rscp_dbm = rscp_dbm;
                    cell_info.ecio_db = ecio_db;
                    cell_info.rssi_dbm = rssi_dbm;
                    cell_info.snr_db = snr_db;
                    cell_info.cfo_hz = cfo_hz;

                    const bool changed = (cell_info.flags != old_flags) ||
                                         (cell_info.mcc != old_mcc) ||
                                         (cell_info.mnc != old_mnc) ||
                                         (cell_info.lac != old_lac) ||
                                         (cell_info.cell_id != old_cid);
                    ++bch_report_div;
                    if (changed || bch_report_div >= 10u) {
                        bch_report_div = 0u;
                        publish_cell();
                    }
                }
            }
        }

        ++bch_frame_count;
        if (bch_frame_count >= 2u) {
            const uint8_t cur_end_parity = static_cast<uint8_t>((bch_frame_count - 1u) & 1u);
            const bool should_decode = (!rrc_state.parity_locked) ||
                                       (cur_end_parity == bch_parity_lock_val);
            if (should_decode) {
                const uint8_t f0 = static_cast<uint8_t>(cur_end_parity ^ 1u);
                const uint8_t f1 = cur_end_parity;
                scratch.bch.vit.start(scratch.bch.frame_llrs[f0], scratch.bch.frame_llrs[f1]);
            }
        }

        if (low_cpich_frames >= 25u) {
            reset_worker_state();
        }
    }
}

void UmtsRxProcessor::worker_run() {
    while (!chThdShouldTerminate()) {
        if (pending_reset) {
            pending_reset = false;
            reset_worker_state();
        }

        if (!configured) {
            chBSemWaitTimeout(&worker_sem_, MS2ST(20));
            continue;
        }

        if (bch_slot_ready) {
            bch_slot_ready = false;
            process_bch_slot(cap_gen, bch_ready_ping, bch_ready_slot);
            continue;
        }

        if (job_ready) {
            job_ready = false;
            const uint16_t gen = cap_gen;
            if (sync_state == umts::SyncState::Searching) {
                process_psch(gen);
            } else if (sync_state == umts::SyncState::SlotLock) {
                process_ssch(gen);
            } else if (sync_state == umts::SyncState::FrameLock) {
                process_cpich(gen);
            }
            continue;
        }

        if (cap_mode == CapMode::Idle && sync_state == umts::SyncState::Searching && settle_blocks == 0u) {
            if (signal_present) {
                request_psch_capture(0ULL, tune_gen);
            } else {
                chBSemWaitTimeout(&worker_sem_, MS2ST(10));
                continue;
            }
        }

        chBSemWaitTimeout(&worker_sem_, MS2ST(15));
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<UmtsRxProcessor>()};
    event_dispatcher.run();
    return 0;
}

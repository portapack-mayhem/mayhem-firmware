#include "proc_gsm_rx.hpp"

#include "event_m4.hpp"
#include "fxpt_atan2.hpp"
#include "portapack_shared_memory.hpp"
#include "sine_table_int8.hpp"

#include <cstring>

namespace {

alignas(GsmRxProcessor) static uint8_t gsm_processor_storage[sizeof(GsmRxProcessor)];

WORKING_AREA(gsm_worker_wa, 2048);

msg_t gsm_worker_main(void* arg) {
    static_cast<GsmRxProcessor*>(arg)->worker_run();
    return 0;
}

inline void mem_barrier() {
    __asm__ volatile("" ::: "memory");
}

static constexpr std::array<int16_t, 24> kTapsGsmDecim0{{-18, -88, -208, -330, -359, -166, 355, 1236,
                                                         2393, 3627, 4670, 5269, 5269, 4670, 3627, 2393,
                                                         1236, 355, -166, -359, -330, -208, -88, -18}};

static constexpr uint32_t kMaxFn = 2715648u;
static constexpr int32_t kFcchNominalDphi = 8192;
static constexpr uint32_t kFcchRatioStart = 450u;
static constexpr uint32_t kFcchRatioEnd = 340u;

int8_t power_to_dbm(uint32_t mean_pwr_shifted) {
    if (mean_pwr_shifted == 0u) {
        return -120;
    }
    uint32_t v = mean_pwr_shifted;
    int32_t msb = 0;
    while (v > 1u) {
        v >>= 1;
        ++msb;
    }
    const int32_t frac = (msb >= 2) ? static_cast<int32_t>(((mean_pwr_shifted >> (msb - 2)) & 3u) * 3u / 4u) : 0;
    int32_t dbm = -114 + msb * 3 + frac;
    if (dbm > -25) dbm = -25;
    if (dbm < -120) dbm = -120;
    return static_cast<int8_t>(dbm);
}

uint32_t compute_fcch_ratio(int32_t si, int32_t sq, int32_t se) {
    if (se <= 64) {
        return 0u;
    }
    int32_t shift = 0;
    while ((se >> shift) > 1023) {
        ++shift;
    }
    const int32_t a = si >> shift;
    const int32_t b = sq >> shift;
    const int32_t e = se >> shift;
    if (e <= 0) {
        return 0u;
    }
    const uint32_t mag2 = static_cast<uint32_t>(a * a + b * b);
    const uint32_t eng2 = static_cast<uint32_t>(e * e);
    return (mag2 * 1000u) / eng2;
}

}  // namespace

void* GsmRxProcessor::operator new(size_t size) {
    (void)size;
    std::memset(gsm_processor_storage, 0, sizeof(gsm_processor_storage));
    return gsm_processor_storage;
}

void GsmRxProcessor::operator delete(void* ptr) noexcept {
    (void)ptr;
}

GsmRxProcessor::GsmRxProcessor() {
    decim_0.configure(kTapsGsmDecim0, dsp::decimate::c8_to_c32_sat_scalar, dsp::decimate::FIRC8xR16x24FS4Decim4::Shift::Down);
    reset_sync_state();
    chBSemInit(&worker_sem_, TRUE);
    worker_thread_ = chThdCreateStatic(gsm_worker_wa, sizeof(gsm_worker_wa), NORMALPRIO - 10, gsm_worker_main, this);
    configured = true;
    baseband_thread.start();
}

GsmRxProcessor::~GsmRxProcessor() {
    configured = false;
    if (worker_thread_) {
        chThdTerminate(worker_thread_);
        chBSemSignal(&worker_sem_);
        chThdWait(worker_thread_);
        worker_thread_ = nullptr;
    }
}

void GsmRxProcessor::clear_fcch_state() {
    fcch_ring.fill({0, 0, 0});
    fcch_pos = 0u;
    fcch_filled = 0u;
    fcch_sum_i = 0;
    fcch_sum_q = 0;
    fcch_sum_e = 0;
    prev_ci = 0;
    prev_cq = 0;
    fcch_active = false;
    fcch_best_ratio = 0u;
    fcch_best_si = 0;
    fcch_best_sq = 0;
    fcch_start_sample = 0ULL;
    fcch_best_sample = 0ULL;
}

void GsmRxProcessor::reset_sync_state() {
    clear_fcch_state();
    fcch_clear_req = false;

    nco_phase = 0u;
    nco_step = 0;
    cfo_dphi_16 = 0;
    cfo_hz = 0;
    iq_inverted = false;

    capture_kind = CaptureKind::None;
    capture_count = 0u;
    capture_target_len = 0u;
    job_pending = false;

    sync_state = gsm::SyncState::Searching;
    next_frame_sample = 0ULL;
    next_fn = 0u;
    current_fn = 0u;
    bsic = 0u;
    bcc = 0u;
    bcch_burst_idx = 0u;
    bcch_valid_mask = 0u;
    missed_sch = 0u;
    corr_quality = 0u;
    snr_db = 0;
    pwr_acc = 0u;
    pwr_blocks = 0u;
    telemetry_blocks = 0u;
    settle_blocks = 16u;

    cell_info = gsm::CellInfo{};
    cell_info.rssi_dbm = rssi_dbm;
}

void GsmRxProcessor::schedule_next_frame() {
    for (;;) {
        next_frame_sample += gsm::kFrameSamples;
        next_fn = (next_fn + 1u) % kMaxFn;
        const uint32_t fn51 = next_fn % 51u;

        if (fn51 == 1u || fn51 == 11u || fn51 == 21u || fn51 == 31u || fn51 == 41u) {
            capture_start_sample = (next_frame_sample > 16ULL) ? (next_frame_sample - 16ULL) : next_frame_sample;
            capture_target_len = 328u;
            mem_barrier();
            capture_kind = CaptureKind::SchTrack;
            return;
        }

        if ((fn51 >= 2u && fn51 <= 5u) || (fn51 >= 6u && fn51 <= 9u)) {
            const uint8_t bidx = static_cast<uint8_t>((fn51 <= 5u) ? (fn51 - 2u) : (fn51 - 6u));
            if (bidx == 0u) {
                bcch_valid_mask = 0u;
            }
            bcch_burst_idx = bidx;
            capture_start_sample = (next_frame_sample > 10ULL) ? (next_frame_sample - 10ULL) : next_frame_sample;
            capture_target_len = 316u;
            mem_barrier();
            capture_kind = CaptureKind::BcchBurst;
            return;
        }
    }
}

void GsmRxProcessor::process_job() {
    const CaptureKind kind = job_kind;
    const size_t len = job_len;
    const uint64_t start_sample = job_start_sample;
    const uint16_t gen = job_gen;

    if (gen != tune_gen || pending_reset) {
        return;
    }

    if (kind == CaptureKind::SchAcquire || kind == CaptureKind::SchTrack) {
        int8_t soft_78[78];
        const int32_t s_end = static_cast<int32_t>(len) - 296;
        const auto sync = gsm::correlate_and_demod_sch(job_buf.data(), len, 0, s_end, soft_78);

        if (gen != tune_gen || pending_reset) {
            return;
        }

        if (sync.found) {
            corr_quality = sync.corr_quality;
            snr_db = sync.snr_db;
            const auto sch = gsm::decode_sch(soft_78);
            if (sch.valid) {
                cfo_dphi_16 += sync.residual_dphi;
                nco_step = cfo_dphi_16 << 16;
                cfo_hz = static_cast<int16_t>((static_cast<int64_t>(cfo_dphi_16) * static_cast<int64_t>(gsm::kChannelFs)) >> 16);

                bsic = sch.bsic;
                bcc = sch.bcc;
                current_fn = sch.frame_number;
                next_fn = sch.frame_number;
                next_frame_sample = start_sample + static_cast<uint64_t>(sync.best_offset);
                missed_sch = 0u;

                if (sync_state != gsm::SyncState::BcchLock) {
                    sync_state = gsm::SyncState::SchLock;
                }

                cell_info.bsic = sch.bsic;
                cell_info.frame_number = sch.frame_number;
                cell_info.cfo_hz = cfo_hz;
                cell_info.rssi_dbm = rssi_dbm;
                cell_info.snr_db = sync.snr_db;
                cell_info.flags |= gsm::CellInfo::kFlagValidSch;

                if (kind == CaptureKind::SchAcquire) {
                    shared_memory.application_queue.push(GsmCellMessage{cell_info, gen});
                }

                schedule_next_frame();
                return;
            }
        }

        if (kind == CaptureKind::SchAcquire) {
            fcch_clear_req = true;
            mem_barrier();
            sync_state = gsm::SyncState::Searching;
            return;
        }

        ++missed_sch;
        if (missed_sch >= 5u) {
            fcch_clear_req = true;
            mem_barrier();
            sync_state = gsm::SyncState::Searching;
            return;
        }
        schedule_next_frame();
        return;
    }

    if (kind == CaptureKind::BcchBurst) {
        const auto nb = gsm::correlate_and_demod_normal(
            job_buf.data(),
            len,
            10,
            8,
            bcc,
            bcch_soft[bcch_burst_idx]);

        if (gen != tune_gen || pending_reset) {
            return;
        }

        if (nb.found) {
            snr_db = nb.snr_db;
            current_fn = next_fn;

            int32_t nudge = nb.timing_offset;
            if (nudge > 2) nudge = 2;
            if (nudge < -2) nudge = -2;
            next_frame_sample = static_cast<uint64_t>(static_cast<int64_t>(next_frame_sample) + nudge);

            const int32_t afc_adj = nb.phase_err / 128;
            if (afc_adj != 0) {
                cfo_dphi_16 += afc_adj;
                nco_step = cfo_dphi_16 << 16;
                cfo_hz = static_cast<int16_t>((static_cast<int64_t>(cfo_dphi_16) * static_cast<int64_t>(gsm::kChannelFs)) >> 16);
            }

            bcch_valid_mask |= static_cast<uint8_t>(1u << bcch_burst_idx);

            if (bcch_burst_idx == 3u && bcch_valid_mask == 0x0Fu) {
                uint8_t l2_block[23];
                if (gsm::decode_bcch_block(bcch_soft, l2_block)) {
                    sync_state = gsm::SyncState::BcchLock;
                    const auto l3 = gsm::parse_bcch_l3(l2_block, cell_info);
                    cell_info.bsic = bsic;
                    cell_info.frame_number = current_fn;
                    cell_info.cfo_hz = cfo_hz;
                    cell_info.rssi_dbm = rssi_dbm;
                    cell_info.snr_db = snr_db;

                    if (l3.updated_cell) {
                        shared_memory.application_queue.push(GsmCellMessage{cell_info, gen});
                    }
                    if (l3.has_neighbors) {
                        shared_memory.application_queue.push(GsmNeighborMessage{l3.neighbors, gen});
                    }
                }
            }
        }

        schedule_next_frame();
    }
}

void GsmRxProcessor::worker_run() {
    while (!chThdShouldTerminate()) {
        chBSemWait(&worker_sem_);
        if (chThdShouldTerminate()) {
            break;
        }
        if (job_pending) {
            job_pending = false;
            mem_barrier();
            process_job();
        }
    }
}

void GsmRxProcessor::publish_telemetry() {
    const GsmTelemetryMessage msg{
        sync_state,
        rssi_dbm,
        snr_db,
        cfo_hz,
        bsic,
        current_fn,
        corr_quality,
        tune_gen,
        signal_present};
    shared_memory.application_queue.push(msg);
}

void GsmRxProcessor::execute(const buffer_c8_t& buffer) {
    if (!configured) {
        return;
    }

    if (pending_reset) {
        pending_reset = false;
        reset_sync_state();
    }

    const auto decim_0_out = decim_0.execute(buffer, dst_buffer_0);
    const size_t n = decim_0_out.count;
    const complex16_t* const src = decim_0_out.p;

    int32_t l_dc_i = dc_i;
    int32_t l_dc_q = dc_q;

    if (settle_blocks > 0u) {
        --settle_blocks;
        uint32_t blk_pwr = 0u;
        for (size_t idx = 0u; idx < n; idx += 4u) {
            const int32_t ri = src[idx].real();
            const int32_t rq = src[idx].imag();
            l_dc_i += ri - (l_dc_i >> 6);
            l_dc_q += rq - (l_dc_q >> 6);
            const int32_t xi = ri - (l_dc_i >> 6);
            const int32_t xq = rq - (l_dc_q >> 6);
            blk_pwr += static_cast<uint32_t>(xi * xi + xq * xq) >> 8;
        }
        dc_i = l_dc_i;
        dc_q = l_dc_q;
        sample_idx += n;
        pwr_acc += blk_pwr;
        ++pwr_blocks;
        if (pwr_blocks >= 2u) {
            rssi_dbm = power_to_dbm(pwr_acc >> 8);
            signal_present = (rssi_dbm >= squelch_dbm);
            pwr_acc = 0u;
            pwr_blocks = 0u;
        }
        return;
    }

    if (sync_state == gsm::SyncState::Searching) {
        if (fcch_clear_req) {
            fcch_clear_req = false;
            clear_fcch_state();
        }

        int16_t d0i = hb_i[0], d1i = hb_i[1], d2i = hb_i[2], d3i = hb_i[3], d4i = hb_i[4], d5i = hb_i[5];
        int16_t d0q = hb_q[0], d1q = hb_q[1], d2q = hb_q[2], d3q = hb_q[3], d4q = hb_q[4], d5q = hb_q[5];
        int32_t p_ci = prev_ci;
        int32_t p_cq = prev_cq;
        int32_t s_i = fcch_sum_i;
        int32_t s_q = fcch_sum_q;
        int32_t s_e = fcch_sum_e;
        size_t fpos = fcch_pos;
        uint32_t ffill = fcch_filled;
        uint32_t blk_pwr = 0u;
        const uint64_t block_base = sample_idx;
        const bool sig_ok = signal_present;
        FcchRingEntry* const ring = fcch_ring.data();

        for (size_t idx = 0u; idx < n; ++idx) {
            const int32_t raw_i = src[idx].real();
            const int32_t raw_q = src[idx].imag();
            l_dc_i += raw_i - (l_dc_i >> 8);
            l_dc_q += raw_q - (l_dc_q >> 8);
            const int16_t xi = static_cast<int16_t>(raw_i - (l_dc_i >> 8));
            const int16_t xq = static_cast<int16_t>(raw_q - (l_dc_q >> 8));

            const int32_t fi = ((static_cast<int32_t>(xi) + d5i) * -525 +
                                (static_cast<int32_t>(d1i) + d3i) * 4649 +
                                static_cast<int32_t>(d2i) * 8137) >>
                               14;
            const int32_t fq = ((static_cast<int32_t>(xq) + d5q) * -525 +
                                (static_cast<int32_t>(d1q) + d3q) * 4649 +
                                static_cast<int32_t>(d2q) * 8137) >>
                               14;

            d5i = d4i;
            d4i = d3i;
            d3i = d2i;
            d2i = d1i;
            d1i = d0i;
            d0i = xi;
            d5q = d4q;
            d4q = d3q;
            d3q = d2q;
            d2q = d1q;
            d1q = d0q;
            d0q = xq;

            if ((idx & 3u) == 0u) {
                blk_pwr += static_cast<uint32_t>(fi * fi + fq * fq) >> 8;
            }

            const int32_t ci = fi >> 2;
            const int32_t cq = fq >> 2;
            const int32_t pi = (ci * p_ci + cq * p_cq) >> 6;
            const int32_t pq = (cq * p_ci - ci * p_cq) >> 6;
            const int32_t pe = (ci * ci + cq * cq) >> 6;
            p_ci = ci;
            p_cq = cq;

            FcchRingEntry& slot = ring[fpos];
            s_i += pi - slot.pi;
            s_q += pq - slot.pq;
            s_e += pe - slot.pe;
            slot.pi = pi;
            slot.pq = pq;
            slot.pe = pe;
            fpos = (fpos + 1u) & (kFcchWinLen - 1u);

            if (ffill < kFcchWinLen) {
                ++ffill;
            } else if ((idx & 31u) == 31u) {
                const uint64_t cur_s = block_base + idx + 1ULL;
                const int32_t aq = (s_q < 0) ? -s_q : s_q;
                const bool in_band = sig_ok && (s_i > 0) && (aq > (s_i >> 2)) && (s_i > (aq >> 2));
                const uint32_t ratio = in_band ? compute_fcch_ratio(s_i, s_q, s_e) : 0u;

                if (!fcch_active) {
                    if (ratio >= kFcchRatioStart) {
                        fcch_active = true;
                        fcch_best_ratio = ratio;
                        fcch_best_si = s_i;
                        fcch_best_sq = s_q;
                        fcch_start_sample = cur_s;
                        fcch_best_sample = cur_s;
                    }
                } else {
                    if (ratio > fcch_best_ratio) {
                        fcch_best_ratio = ratio;
                        fcch_best_si = s_i;
                        fcch_best_sq = s_q;
                        fcch_best_sample = cur_s;
                    }
                    if (ratio + 100u < fcch_best_ratio || ratio < kFcchRatioEnd || (cur_s - fcch_start_sample) > 360ULL) {
                        fcch_active = false;
                        const bool inv = (fcch_best_sq < 0);
                        iq_inverted = inv;
                        int32_t bi = fcch_best_si;
                        int32_t bq = inv ? -fcch_best_sq : fcch_best_sq;
                        while (bi > 16383 || bq > 16383) {
                            bi >>= 1;
                            bq >>= 1;
                        }
                        const int16_t ang = fxpt_atan2(static_cast<int16_t>(bq), static_cast<int16_t>(bi));
                        cfo_dphi_16 = static_cast<int32_t>(ang) - kFcchNominalDphi;
                        nco_step = cfo_dphi_16 << 16;
                        nco_phase = 0u;
                        cfo_hz = static_cast<int16_t>((static_cast<int64_t>(cfo_dphi_16) * static_cast<int64_t>(gsm::kChannelFs)) >> 16);

                        const uint64_t expected_sch = fcch_best_sample + 2224ULL;
                        uint64_t cap_start = (expected_sch > 160ULL) ? (expected_sch - 160ULL) : (cur_s + 1ULL);
                        if (cap_start <= cur_s) {
                            cap_start = cur_s + 1ULL;
                        }
                        capture_start_sample = cap_start;
                        capture_target_len = 616u;
                        capture_count = 0u;
                        mem_barrier();
                        capture_kind = CaptureKind::SchAcquire;
                        sync_state = gsm::SyncState::FcchLock;
                        break;
                    }
                }
            }
        }

        sample_idx = block_base + n;
        dc_i = l_dc_i;
        dc_q = l_dc_q;
        hb_i[0] = d0i;
        hb_i[1] = d1i;
        hb_i[2] = d2i;
        hb_i[3] = d3i;
        hb_i[4] = d4i;
        hb_i[5] = d5i;
        hb_q[0] = d0q;
        hb_q[1] = d1q;
        hb_q[2] = d2q;
        hb_q[3] = d3q;
        hb_q[4] = d4q;
        hb_q[5] = d5q;
        prev_ci = p_ci;
        prev_cq = p_cq;
        fcch_sum_i = s_i;
        fcch_sum_q = s_q;
        fcch_sum_e = s_e;
        fcch_pos = fpos;
        fcch_filled = ffill;

        pwr_acc += blk_pwr;
        ++pwr_blocks;
        if (pwr_blocks >= 2u) {
            rssi_dbm = power_to_dbm(pwr_acc >> 8);
            signal_present = (rssi_dbm >= squelch_dbm);
            pwr_acc = 0u;
            pwr_blocks = 0u;
        }
    } else {
        const uint64_t block_base = sample_idx;
        const uint64_t block_end = block_base + n;
        const CaptureKind ck = capture_kind;
        const uint64_t cap_start = capture_start_sample;
        const bool need_capture = (ck != CaptureKind::None) && (block_end + 8ULL >= cap_start);
        uint32_t blk_pwr = 0u;

        if (!need_capture) {
            nco_phase += static_cast<uint32_t>(nco_step) * static_cast<uint32_t>(n);
            for (size_t idx = 0u; idx < n; idx += 4u) {
                const int32_t ri = src[idx].real() - (l_dc_i >> 8);
                const int32_t rq = src[idx].imag() - (l_dc_q >> 8);
                blk_pwr += static_cast<uint32_t>(ri * ri + rq * rq) >> 8;
            }
            sample_idx = block_end;
        } else {
            int16_t d0i = hb_i[0], d1i = hb_i[1], d2i = hb_i[2], d3i = hb_i[3], d4i = hb_i[4], d5i = hb_i[5];
            int16_t d0q = hb_q[0], d1q = hb_q[1], d2q = hb_q[2], d3q = hb_q[3], d4q = hb_q[4], d5q = hb_q[5];
            uint32_t ph = nco_phase;
            const uint32_t step = static_cast<uint32_t>(nco_step);
            const bool inv = iq_inverted;
            const size_t target_len = capture_target_len;

            for (size_t idx = 0u; idx < n; ++idx) {
                const int32_t raw_i = src[idx].real();
                const int32_t raw_q = src[idx].imag();
                l_dc_i += raw_i - (l_dc_i >> 8);
                l_dc_q += raw_q - (l_dc_q >> 8);
                const int16_t xi = static_cast<int16_t>(raw_i - (l_dc_i >> 8));
                const int16_t xq = static_cast<int16_t>(raw_q - (l_dc_q >> 8));

                const int32_t fi = ((static_cast<int32_t>(xi) + d5i) * -525 +
                                    (static_cast<int32_t>(d1i) + d3i) * 4649 +
                                    static_cast<int32_t>(d2i) * 8137) >>
                                   14;
                const int32_t fq = ((static_cast<int32_t>(xq) + d5q) * -525 +
                                    (static_cast<int32_t>(d1q) + d3q) * 4649 +
                                    static_cast<int32_t>(d2q) * 8137) >>
                                   14;

                d5i = d4i;
                d4i = d3i;
                d3i = d2i;
                d2i = d1i;
                d1i = d0i;
                d0i = xi;
                d5q = d4q;
                d4q = d3q;
                d3q = d2q;
                d2q = d1q;
                d1q = d0q;
                d0q = xq;

                if ((idx & 3u) == 0u) {
                    blk_pwr += static_cast<uint32_t>(fi * fi + fq * fq) >> 8;
                }

                ph += step;
                const uint64_t cur_s = block_base + idx + 1ULL;
                if (capture_kind != CaptureKind::None && cur_s >= cap_start) {
                    const uint8_t sin_idx = static_cast<uint8_t>((ph >> 24) & 0xFFu);
                    const uint8_t cos_idx = static_cast<uint8_t>((sin_idx + 64u) & 0xFFu);
                    const int32_t cs = sine_table_i8[cos_idx];
                    const int32_t sn = sine_table_i8[sin_idx];
                    const int32_t q_eff = inv ? -fq : fq;
                    const int32_t ri = (fi * cs + q_eff * sn) >> 7;
                    const int32_t rq = (q_eff * cs - fi * sn) >> 7;

                    if (capture_count < target_len) {
                        capture_buf[capture_count++] = {static_cast<int16_t>(ri), static_cast<int16_t>(rq)};
                    }
                    if (capture_count >= target_len) {
                        const CaptureKind done_ck = capture_kind;
                        capture_kind = CaptureKind::None;
                        capture_count = 0u;
                        if (!job_pending) {
                            std::memcpy(job_buf.data(), capture_buf.data(), target_len * sizeof(complex16_t));
                            job_kind = done_ck;
                            job_len = target_len;
                            job_start_sample = cap_start;
                            job_gen = tune_gen;
                            mem_barrier();
                            job_pending = true;
                            chBSemSignal(&worker_sem_);
                        }
                    }
                }
            }

            nco_phase = ph;
            sample_idx = block_end;
            dc_i = l_dc_i;
            dc_q = l_dc_q;
            hb_i[0] = d0i;
            hb_i[1] = d1i;
            hb_i[2] = d2i;
            hb_i[3] = d3i;
            hb_i[4] = d4i;
            hb_i[5] = d5i;
            hb_q[0] = d0q;
            hb_q[1] = d1q;
            hb_q[2] = d2q;
            hb_q[3] = d3q;
            hb_q[4] = d4q;
            hb_q[5] = d5q;
        }

        pwr_acc += blk_pwr;
        ++pwr_blocks;
        if (pwr_blocks >= 2u) {
            rssi_dbm = power_to_dbm(pwr_acc >> 8);
            signal_present = (rssi_dbm >= squelch_dbm);
            pwr_acc = 0u;
            pwr_blocks = 0u;
        }
    }

    ++telemetry_blocks;
    if (telemetry_blocks >= kTelemetryBlocks) {
        telemetry_blocks = 0u;
        publish_telemetry();
    }
}

void GsmRxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::GsmRxConfigure) {
        const auto cfg = static_cast<const GsmRxConfigureMessage*>(message);
        carrier_hz = cfg->carrier_hz;
        squelch_dbm = cfg->squelch_dbm;
        tune_gen = cfg->tune_gen;
        if (cfg->reset_sync) {
            pending_reset = true;
        }
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<GsmRxProcessor>()};
    event_dispatcher.run();
    return 0;
}

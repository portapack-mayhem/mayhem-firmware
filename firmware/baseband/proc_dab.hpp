/*
 * Copyright (C) 2026 Mayhem firmware contributors
 *
 * This file is part of PortaPack.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; see the file COPYING.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301, USA.
 */

/* DAB mode I receiver at the native 2.048 Msps, no decimation. The front end
 * puts the block fs/4 above centre; carrier extraction absorbs it as a bin
 * offset. The FIC is always decoded, the MSC only once a subchannel is chosen.
 *
 * Two threads. execute() (the baseband thread) keeps to work that fits one DMA
 * transfer: the null hunt, symbol timing, the frequency estimate and copying
 * out the symbols that need a transform. The worker, below the baseband and
 * event threads, takes those as jobs in order and runs the transforms, the
 * demap, both trellises, Reed-Solomon and the AAC decoder in what time is left.
 * State is owned by one thread or the other; what the other needs travels in a
 * job, or is a word the owner writes and the other only reads. */

#ifndef __PROC_DAB_H__
#define __PROC_DAB_H__

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#ifdef PRALINE
#include "rssi_thread.hpp"
#endif
#include "message.hpp"
#include "dab/dab_messages.hpp"

#include "dab/dab_common.hpp"
#include "dab/dab_fec.hpp"
#include "dab/dab_ofdm.hpp"
#include "dab/dab_aac.hpp"
#include "dab/dab_plus.hpp"
#ifdef PRALINE
#include "dab/dab_sbr.hpp"
#endif

#include <ch.h>

#include <array>
#include <cstdint>

class DabProcessor : public BasebandProcessor {
   public:
    static void* operator new(size_t size);
    static void operator delete(void* ptr) noexcept;

    DabProcessor();
    ~DabProcessor();
    DabProcessor(const DabProcessor&) = delete;
    DabProcessor& operator=(const DabProcessor&) = delete;

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

    /* One job, or one slice of decoding; false when there is nothing to do. */
    bool worker_step();
    void worker_run();

   private:
    enum class State : uint8_t {
        Searching,  // hunting for the null symbol
        Sync,       // null found, waiting for the frame to start
        Symbols,
    };

    /* A DabConfigureMessage, latched by on_message() and applied by execute(). */
    struct PendingConfig {
        uint16_t start_cu;
        uint16_t size_cu;
        uint8_t protection_level;
        bool protection_option_b;
        bool is_dab_plus;
        bool restart;
        uint32_t carrier_hz;
    };

    /* ---- Work handed from execute() to the worker, in symbol order ---- */

    enum class JobKind : uint8_t {
        Transform,   // a symbol's window: transform, demap, accumulate
        Prs,         // symbol 0's window: the phase reference correlation
        DecodeCif,   // the last symbol of a CIF has been accumulated
        FrameStart,  // symbol 0 follows
        FrameEnd,    // the last symbol has been sent: publish the frame
        Status,      // unlocked status while hunting
        Corrector,   // this frame's frequency correction and boost
        Configure,   // a new subchannel, or none
        Reset,       // acquisition restarted
    };
    static constexpr uint8_t kNoSlot = 0xFF;
    /* Job flags (Transform / Reset / Corrector). */
    static constexpr uint8_t kJobFic = 1;           // Transform: symbol is part of this frame's FIC codeword
    static constexpr uint8_t kJobFicLast = 2;       // Transform: ...and its last (r4 complete)
    static constexpr uint8_t kJobRehunt = 4;        // Reset: after a failed grid, not a release
    static constexpr uint8_t kJobSetOffset = 0x80;  // Corrector: offset_hz is primed (low nibble = boost)
    struct Job {
        JobKind kind;
        uint8_t slot;   // window, or kNoSlot for a symbol that has none
        uint8_t index;  // frame symbol, or FrameStart fic_rotate
        uint8_t flags;  // Transform/Reset flags, Prs epoch, or Corrector boost|kJobSetOffset
        union {
            float offset_hz;
            uint32_t packed_config;
        } arg;
    };
    static_assert(sizeof(Job) == 8, "Job must stay compact");
    /* A power of two. Transforms are bounded by the slots, so 16 easily holds
     * a full frame's small jobs. */
    static constexpr size_t kJobs = 16;
    std::array<Job, kJobs> jobs_;
    volatile uint32_t jobs_head_;  // written by execute()
    volatile uint32_t jobs_tail_;  // written by the worker
    bool push_job(const Job& job);
    /* Room for `n` more jobs; the worker only ever frees more. */
    bool job_room(size_t n) const { return jobs_head_ - jobs_tail_ + n <= kJobs; }

    /* Transform windows awaiting the worker, which then demaps into them. A
     * slot is execute()'s while its count is zero and the worker's until the
     * jobs using it bring it back. Three: the most a subchannel of two
     * symbols a CIF has out at once (host model, also with the worker 1.4x
     * slower), and what fits the heap at 84 CU. A missing one erases a symbol. */
#if defined(PORTAPACK_M4_RAM_SIZE) && PORTAPACK_M4_RAM_SIZE > 90112
    static constexpr size_t kSlots = 4; /* TEST: room for three-symbol subchannels */
#else
    static constexpr size_t kSlots = 3;
#endif
    alignas(4) std::array<std::array<dab::Iq8, dab::kFftSize>, kSlots> slots_;
    static_assert(sizeof(dab::Iq8) * dab::kFftSize >= 2 * dab::kCarriers, "a slot holds a symbol's soft bits");
    std::array<volatile uint8_t, kSlots> slot_refs_;
    uint8_t find_free_slot() const;
    void release_slot(uint8_t slot);

    BinarySemaphore worker_sem_;
    Thread* worker_thread_;
    volatile bool worker_stop_;

    /* ---- execute(): the sample path ---- */

    void execute_fast(const buffer_c8_t& buffer);

    /* Advances the null envelope by one power block; true when it was quiet. */
    bool consume_power_block(uint32_t block);
    void on_power_block(bool quiet);
    void begin_symbol();
    void on_symbol_complete();
    void end_of_frame();
    void set_fft_boost();
    /* False, changing nothing, while the worker is too far behind to take
     * its jobs: a dropped Configure would leave the pick dead. */
    bool apply_configure(const PendingConfig& config);
    /* `rehunt`: the grid failed, as against a release. */
    void restart_acquisition(bool rehunt = false);

    PendingConfig pending_config_;
    volatile bool pending_config_valid_;
    /* execute()'s copy, held until apply_configure() takes it. */
    PendingConfig owed_config_;
    bool config_owed_;

    static constexpr size_t baseband_fs = dab::kSampleRate;

    /* The null is 2656 samples of near silence. A 196608-sample frame will not
     * fit in RAM, so the detector looks for a sustained dip in a decimated
     * power envelope. */
    static constexpr size_t kPowerBlock = 64;
    static constexpr size_t kNullBlocks = dab::kNullSamples / kPowerBlock;

    static constexpr size_t kMscSymbolsPerCif = dab::kMscSymbols / dab::kCifsPerFrame;
    static constexpr size_t kSoftBitsPerSymbol = 2 * dab::kCarriers;

    State state_;

    /* idle_samples_ paces status while unsynchronised. */
    static constexpr size_t kSamplesPerFrame = (dab::kSampleRate * dab::kFrameDurationMs) / 1000;
    size_t idle_samples_;

    uint32_t block_power_;
    size_t block_fill_;
    uint32_t reference_power_{1};

    /* reference = reference - (reference >> 12) + (window >> 12) in a scaled
     * accumulator so neither shift truncates, else a window under 4,096 adds
     * nothing and the quiet test depends on input level. uint64: the scaled
     * sum (~2.6e9) is too near uint32's limit. */
    uint64_t reference_acc_{1u << 12};

    /* One 64-sample block of OFDM is near Rayleigh and says little, so the
     * detector sums a window of half the null: it then sits wholly inside the
     * null for ~1,400 samples, where a full-length one may never fit at all. */
    static constexpr size_t kNullWindowBlocks = kNullBlocks / 2;

    std::array<uint32_t, kNullWindowBlocks> block_history_;
    size_t history_write_;
    uint32_t window_power_;
    bool window_filled_;

    /* The deepest envelope dip this frame against the reference: the null's
     * depth, (S+N)/N. */
    uint32_t frame_dip_window_{0xFFFFFFFF};
    uint32_t frame_dip_reference_{1};
    uint16_t null_dip_ratio_;

    /* Which symbol the FIC starts on (dab::fic_offset). */
    uint8_t fic_start_ = 1;

    /* Doublings the corrector applies to each data symbol, set per frame from
     * symbol 0's power: corrector and transform truncate in fixed LSBs, so a
     * weak window lost its SNR to them. 0 above a mean power
     * of kFftBoostPower / 4, where the receiver runs bit for bit as before. */
    static constexpr uint32_t kFftBoostPower = 1024; /* mean i^2 + q^2 */
    static constexpr uint8_t kFftBoostMax = 4;
    uint8_t fft_boost_;

    /* How far inside the guard the transform window sits, in samples. Decoding
     * holds for window errors of about -600..+100 and falls off a cliff late,
     * so aim early; the gate settles the boundary at +32..+192. */
    static constexpr size_t kFftWindowBias = 192;
    static_assert(kFftWindowBias <= dab::kGuardSamples,
                  "the transform window would start before the symbol");
    static constexpr size_t kWindowStart = dab::kGuardSamples - kFftWindowBias;

    /* Added to guard_energy()'s base, moving the early-late gate's fixed point
     * earlier by about as much: the gate stops at the late edge of a 252-sample
     * plateau, not the peak. The far tap is 64 + kGateBias + 64 + 252 + kFftSize,
     * so 123, the measured best, is the largest that stays
     * inside symbol_. */
    static constexpr int32_t kGateBias = 123;
    static_assert(kGateBias >= 0 && 64 + kGateBias + 64 + 252 + static_cast<int32_t>(dab::kFftSize) <
                                        static_cast<int32_t>(dab::kSymbolSamples),
                  "the early-late gate would read past the end of symbol_");

    /* Constellation tightness above which the timing gate stops trimming. */
    static constexpr uint16_t kTimingFreezeR4 = 350;
    /* Samples the grid is nudged by at the end of the next frame, and the
     * total trim since the null last placed the frame. */
    int32_t timing_adjust_;
    int32_t timing_total_;
    static constexpr int32_t kTimingTrimLimit = 1000; /* under half a symbol, so it cannot reach the neighbour */

    /* The frequency estimate is gated on the guard correlation that produced
     * it and then smoothed: its median is right and its tail is not. */
    static constexpr uint16_t kCorrectorGate = 300;
    static constexpr float kCorrectorIir = 32.0f;
    float corrector_offset_;
    bool corrector_primed_;

    /* Guard correlation summed over a frame's data symbols, as the reference
     * receivers estimate the offset. */
    int32_t freq_acc_re_;
    int32_t freq_acc_im_;
    uint16_t freq_acc_n_;
    static constexpr uint16_t kFreqAccMinSymbols = 32;

    uint16_t guard_quality_;

    /* Bits to drop from the input samples: 0 at the native 8-bit scale. */
    static constexpr int kInputShift = 0;

    size_t symbol_fill_;
    size_t symbol_index_;

    /* The null ends inside a power block, so the transition is always a little
     * late. Late timing eats the next symbol and cannot be undone; early only
     * reaches into the guard, a phase slope the differential cancels. */
    static constexpr size_t kPreRollSamples = 2 * kPowerBlock;
    std::array<dab::Iq8, kPreRollSamples> preroll_;
    size_t preroll_write_;

    /* Guard interval [0..503] of the current symbol; the useful window
     * [kWindowStart..kWindowStart+kFftSize) streams straight into slots_[write_slot_]
     * when needed, and guard correlations run on the fly over [2048..2551].
     * Eliminates the 5.1 KB symbol_ buffer and claim_slot() copy. */
    alignas(4) std::array<dab::Iq8, dab::kGuardSamples> guard_;
    uint8_t write_slot_{kNoSlot};
    bool sym_want_fic_;
    bool sym_want_fic_last_;
    bool sym_want_msc_;
    bool sym_want_prs_;
    int32_t sym_freq_re_;
    int32_t sym_freq_im_;
    uint32_t sym0_en_;
    uint32_t sym0_power_sum_;
    int32_t gate_re_[3];
    int32_t gate_im_[3];

    /* The subchannel as execute() sees it: which symbols to send. */
    bool msc_on_;
    dab::FrameSymbolMask msc_wanted_;
    bool msc_symbol_wanted(size_t index) const { return msc_wanted_.test(index); }

    /* Which FIC codeword this frame decodes, and the frames between FIC
     * decodes while a subchannel runs. Higher saves cycles but fills the
     * service list slower (FIG 0/1). Not 0: r4 is measured only on FIC
     * symbols and frames_since_fib_ would never reset. */
    uint8_t fic_rotate_;
    static constexpr uint8_t kFicDutyFrames = 4;
    uint8_t fic_duty_;

    /* The phase reference correlation runs one frame in kPrsFrameDivider; the
     * offset being looked for does not move. Its result comes back as
     * prs_timing_error_ with prs_timing_seq_ bumped, tagged with the grid
     * (epoch) the window was taken on. */
    static constexpr uint8_t kPrsFrameDivider = 4;
    uint8_t prs_frame_;
    uint8_t grid_epoch_;
    uint32_t prs_timing_used_;
    /* The measured window error is applied a few times per acquisition rather
     * than as a servo, which saturates at kTimingTrimLimit. Errors reach ~1,100
     * samples, so three shots of kPrsMaxStep. */
    static constexpr uint8_t kPrsTimingShots = 3;
    uint8_t prs_timing_shots_;

    /* Null samples still to run when the window went quiet. Counted down:
     * waiting for the window to clear lags by its own length. */
    uint32_t null_remaining_;

    /* Frames free-run since the last search. A periodic re-hunt bounds how long
     * a wrong lock persists without a search every frame, and needs nothing to
     * have decoded, which a wrong timing never does. Long enough for the
     * timing trim to converge and stay converged. */
    static constexpr uint16_t kFramesBeforeRehunt = 256;
    uint16_t frames_since_hunt_;

    /* Frames since a FIB last passed CRC: tells a real lock from one that is
     * merely tight, for the keep-lock test. The worker counts FIBs, this
     * catches up on the count once a frame. */
    uint16_t frames_since_fib_;
    uint32_t fib_ok_seen_;

    /* Keep a lock the constellation says is real at the periodic re-hunt,
     * which can turn a good lock bad. Noise reads r4 15-25, a working receiver
     * 600+. */
    static constexpr uint16_t kRehuntKeepR4 = 250;
    /* Frames r4 must stay under kRehuntKeepR4 before an expired grid is
     * re-hunted. */
    static constexpr uint8_t kRehuntGrace = 12;
    /* Samples a frame drifts per Hz of carrier offset (kSamplesPerFrame /
     * carrier), 0 until configured; and the fraction of a sample owed. */
    float drift_per_hz_;
    float drift_owed_;
    /* The accumulated steer below a power block: pre-roll samples the next
     * symbol phase skips. */
    uint8_t fine_phase_;
    uint8_t r4_low_frames_;

    /* Re-roll the grid after this many frames with no FIB, on a hunt at least
     * as old: a working grid decodes within a frame or two. */
    static constexpr uint16_t kFibHuntFrames = 48;

    /* ---- The worker ---- */

    void run_job(const Job& job);
    void transform_job(const Job& job);
    void prs_job(const Job& job);
    void configure_job(const PendingConfig& config);
    void reset_job(bool rehunt);

    static constexpr int16_t kPrsSweep = 4;
    /* Peak-to-mean, in tenths, below which the correlation is not trusted to
     * steer the frame. The noise floor of a max over 2048 bins is near 11x. */
    static constexpr uint32_t kPrsTrustPeak = 400;
    /* Largest single correction; kTimingTrimLimit bounds the sum. 500 is worse:
     * two shots reach the limit and the third is rejected whole. */
    static constexpr int32_t kPrsMaxStep = 400;
    volatile int32_t prs_timing_error_;
    volatile uint8_t prs_timing_epoch_;
    volatile uint32_t prs_timing_seq_;
    int16_t prs_shift_{-kPrsSweep};
    uint16_t prs_sweep_best_;
    int16_t prs_sweep_best_shift_;
    /* Re-roll the grid when the correlation peak stays under kPrsHuntMin for
     * kPrsHuntSweeps sweeps: symbol 0 is not the phase reference. Misnumbered
     * grids peak near 100, working ones at 1,800+, and guard and r4 cannot tell
     * them apart. */
    static constexpr uint16_t kPrsHuntMin = 500;
    static constexpr uint8_t kPrsHuntSweeps = 2;
    volatile uint8_t prs_low_sweeps_;
    bool count_prs_low();

    /* Once a sweep wins at shift 0 above kPrsHuntMin, stop sweeping, so the
     * hunt gate gets a verdict every correlation (4 frames), not every sweep (36). */
    bool prs_pinned_;

    /* The pin survives a re-hunt (the carrier offset belongs to the tuner, not
     * the grid); after kPrsPinRetries re-hunts without a good correlation the
     * offset is the suspect, so unpin. */
    static constexpr uint8_t kPrsPinRetries = 2;
    uint8_t prs_pinned_hunts_;

    /* Best peak-to-mean over a complete sweep, or the last one when pinned. */
    uint16_t prs_peak_;

    /* The last symbol that produced carriers, for the differential: a pair is
     * demapped only when its symbols are consecutive in one frame. */
    bool have_reference_;
    uint8_t reference_index_;

    void accumulate_fic(size_t pair, const int8_t* soft);
    void accumulate_msc(size_t index_in_cif, const int8_t* soft);
    void start_fic_codeword();
    void finish_fic_decode();
    void finish_msc_decode();

    /* Trellis steps per slice: short, so a waiting job starts within ~30k cycles. */
    static constexpr size_t kViterbiSlice = 64;
    void decode_cif();

    /* A CIF completing while the trellis is busy waits in msc_in_ until
     * advance_viterbi() finishes the current codeword. */
    bool msc_pending_;
    bool start_msc_codeword();
    bool advance_viterbi();

    enum class ViterbiOwner : uint8_t {
        None,
        Fic,
        Msc,
    };
    ViterbiOwner viterbi_owner_;
    dab::DepunctureStream depuncture_;

    void handle_logical_frame(const uint8_t* data, size_t length);
    /* True when the unit reached the audio path. */
    bool decode_audio(const uint8_t* frame, size_t length);
    /* One pending audio unit per free playout slot. */
    bool advance_audio_decode();
#ifdef PRALINE
    void emit_pad(const uint8_t* frame, size_t length);
    void emit_aac_pad(const uint8_t* unit, size_t length);
#endif
    void publish_status(bool locked);
    uint8_t report_fib_errors() const;

    /* Constellation tightness of the last FIC symbol pair. */
    float r4_acc_re_;
    float r4_acc_im_;
    uint32_t r4_count_;

    volatile uint16_t constellation_r4_;

    /* Transform working array, natural order in and out. Word aligned: the
     * AAC decoder borrows it as float scratch, and the FPU faults on an
     * unaligned load. */
    alignas(4) std::array<dab::FftComplex, dab::kFftSize> fft_;

    /* Single block-scaled Iq8 reference symbol updated in place during demap:
     * saves 9.2 KB over two Iq16 buffers and avoids the 3 KB frequency_map BSS. */
    std::array<dab::Iq8, dab::kCarriers> carriers_;
    int32_t carriers_mean_mag_;

    /* FIC codeword as 3-bit packed soft codes (8 codes per 3 bytes); +4 because
     * the streaming depuncturer fetches words. */
    alignas(4) std::array<uint8_t, dab::kFicPuncturedBits / 8 * 3 + 4> fic_soft_;
    size_t fic_fill_;
    uint8_t fic_codeword_;

    /* A completed FIC codeword awaiting the shared Viterbi decoder. */
    bool fic_ready_;

    /* Subchannel soft bits of the CIF being assembled, deinterleaved in place,
     * as 4-bit packed codes (dab_fec.hpp). */
    alignas(4) std::array<uint8_t, dab::kMaxCodedBitsPerCif / 2 + 4> msc_in_;

    /* 3-bit packed snapshot of the deinterleaved CIF while the shared trellis
     * streams from it on the fly (37% the size of a full mother_ array). */
    alignas(4) std::array<uint8_t, dab::kMaxCodedBitsPerCif / 8 * 3 + 4> msc_coded_;

    /* Deinterleaver history. Not in the AHB bank the linker calls the USB
     * buffer: that region overlaps the M0's RAM. */
    std::array<uint8_t, dab::TimeDeinterleaver::storage_bytes_for(dab::kMaxCodedBitsPerCif)> deinterleaver_storage_;

    static constexpr size_t kMaxMotherBits =
        (dab::kFicMotherBits > 4 * (dab::kViterbiMaxPayloadBits + 6))
            ? dab::kFicMotherBits
            : 4 * (dab::kViterbiMaxPayloadBits + 6);

    /* Shared trellis output (FIC 96 B, MSC up to 336 B). */
    alignas(4) std::array<uint8_t, dab::kViterbiMaxPayloadBits / 8> decoded_;

    dab::FrequencyCorrector corrector_;
    dab::ViterbiDecoder viterbi_;
    dab::TimeDeinterleaver deinterleaver_;
    /* Produces the 24 kHz core; the ring interpolates it to 48 kHz. */
    dab::AacLcDecoder aac_lc_;
    bool aac_lc_configured_;
    /* The last superframe header asks for a core the decoder lacks (32 or
     * 48 kHz, AAC-LC without SBR). */
    bool audio_unsupported_;
    uint32_t aac_core_rate_;
    uint8_t aac_channels_;
#ifdef PRALINE
    /* SBR on a 24 kHz core of a subchannel spanning at most three symbols
     * (on air: 0% lost on all of them at 30 dB, DAB-IMPL 6.147). Emits 48 kHz
     * into two ring slots. */
    dab::SbrDecoder sbr_;
    bool sbr_active_;
    /* A unit whose core is in the ring pair, its SBR the worker's next audio
     * step: transforms and the trellis run in between (fft_ is free again). */
    bool sbr_pending_{false};
    bool sbr_play_{false};
    int16_t* sbr_first_{nullptr};
    int16_t* sbr_slot_{nullptr};
    void finish_sbr();
#endif
    alignas(4) std::array<int16_t, dab::AudioRing::kStorage> aac_pcm_;
    /* aac_pcm_ as 960-sample slots, drained by the audio DMA interrupt. */
    dab::AudioRing audio_ring_;
    uint32_t audio_ring_dry_last_;
    static_assert(dab::AudioRing::kCore == dab::kAacFrameLength, "a ring slot holds one AAC frame");
    dab::SuperframeAssembler superframe_;

    /* The subchannel as the worker decodes it; size_cu 0 means the FIC only. */
    bool msc_enabled_;
    bool msc_is_dab_plus_;
    uint16_t msc_start_cu_;
    uint16_t msc_size_cu_;
    dab::MscSchedule msc_schedule_;
    uint8_t audio_tier_;

    /* Indices into superframe_.audio_units(), one per playout slot, valid
     * until the next superframe parses 120 ms later. */
    uint8_t pending_unit_count_;
    uint8_t pending_unit_next_;
    /* Audio units decoded per report: none for a while means a retry. */
    uint8_t msc_units_dec_;

    uint8_t fib_errors_;
    /* FIBs put to the CRC this frame; one not evaluated counts as failed. */
    uint8_t fibs_seen_;
    /* FIBs that passed CRC, ever; execute() reads it for frames_since_fib_. */
    volatile uint32_t fib_ok_count_;

    /* Threads must be the last members, started from the constructor body:
     * started from their own constructors they run before EventDispatcher::run()
     * sets shared_memory.baseband_ready ("Baseband Sync Fail" on the M0). */
    BasebandThread baseband_thread{baseband_fs, this, baseband::Direction::Receive,
                                   /*auto_start*/ false};
#ifdef PRALINE
    RSSIThread rssi_thread{/*auto_start*/ false};
#endif
};

#endif /*__PROC_DAB_H__*/

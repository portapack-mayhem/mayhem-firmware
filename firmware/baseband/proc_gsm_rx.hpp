#ifndef __PROC_GSM_RX_HPP__
#define __PROC_GSM_RX_HPP__

#include <ch.h>

#include <array>
#include <cstddef>
#include <cstdint>

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "dsp_decimate.hpp"
#include "gsm_defs.hpp"
#include "gsm_l1_l2_l3.hpp"
#include "message.hpp"

class GsmRxProcessor : public BasebandProcessor {
   public:
    static void* operator new(size_t size);
    static void operator delete(void* ptr) noexcept;

    GsmRxProcessor();
    ~GsmRxProcessor() override;
    GsmRxProcessor(const GsmRxProcessor&) = delete;
    GsmRxProcessor& operator=(const GsmRxProcessor&) = delete;

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;
    void worker_run();

   private:
    static constexpr size_t baseband_fs = gsm::kBasebandFs;
    static constexpr size_t kFcchWinLen = 256u;
    static constexpr size_t kCaptureBufLen = 640u;
    static constexpr uint32_t kTelemetryBlocks = 42u;

    enum class CaptureKind : uint8_t {
        None = 0,
        SchAcquire = 1,
        SchTrack = 2,
        BcchBurst = 3,
    };

    struct FcchRingEntry {
        int32_t pi;
        int32_t pq;
        int32_t pe;
    };

    void reset_sync_state();
    void clear_fcch_state();
    void schedule_next_frame();
    void process_job();
    void publish_telemetry();

    std::array<complex16_t, 512> dst_0{};
    const buffer_c16_t dst_buffer_0{dst_0.data(), dst_0.size()};
    dsp::decimate::FIRC8xR16x24FS4Decim4 decim_0{};

    int32_t dc_i{0};
    int32_t dc_q{0};
    int16_t hb_i[6]{};
    int16_t hb_q[6]{};

    std::array<FcchRingEntry, kFcchWinLen> fcch_ring{};
    size_t fcch_pos{0u};
    uint32_t fcch_filled{0u};
    int32_t fcch_sum_i{0};
    int32_t fcch_sum_q{0};
    int32_t fcch_sum_e{0};
    int32_t prev_ci{0};
    int32_t prev_cq{0};
    bool fcch_active{false};
    uint32_t fcch_best_ratio{0u};
    int32_t fcch_best_si{0};
    int32_t fcch_best_sq{0};
    uint64_t fcch_start_sample{0ULL};
    uint64_t fcch_best_sample{0ULL};

    uint32_t nco_phase{0u};
    volatile int32_t nco_step{0};
    int32_t cfo_dphi_16{0};
    volatile int16_t cfo_hz{0};
    uint32_t carrier_hz{935000000u};
    volatile bool iq_inverted{false};

    std::array<complex16_t, kCaptureBufLen> capture_buf{};
    std::array<complex16_t, kCaptureBufLen> job_buf{};
    uint64_t sample_idx{0ULL};
    volatile uint64_t capture_start_sample{0ULL};
    volatile size_t capture_target_len{0u};
    size_t capture_count{0u};
    volatile CaptureKind capture_kind{CaptureKind::None};

    volatile bool job_pending{false};
    CaptureKind job_kind{CaptureKind::None};
    size_t job_len{0u};
    uint64_t job_start_sample{0ULL};
    uint16_t job_gen{0u};

    volatile gsm::SyncState sync_state{gsm::SyncState::Searching};
    uint64_t next_frame_sample{0ULL};
    uint32_t next_fn{0u};
    volatile uint32_t current_fn{0u};
    volatile uint8_t bsic{0u};
    uint8_t bcc{0u};
    uint8_t bcch_burst_idx{0u};
    uint8_t bcch_valid_mask{0u};
    uint8_t missed_sch{0u};
    volatile uint16_t corr_quality{0u};
    volatile int8_t snr_db{0};
    volatile int8_t rssi_dbm{-120};
    volatile int8_t squelch_dbm{-108};
    volatile uint16_t tune_gen{0u};
    volatile bool signal_present{false};

    uint32_t pwr_acc{0u};
    uint8_t pwr_blocks{0u};
    uint32_t telemetry_blocks{0u};
    uint32_t settle_blocks{0u};

    int8_t bcch_soft[4][114]{};
    gsm::CellInfo cell_info{};

    BinarySemaphore worker_sem_{};
    Thread* worker_thread_{nullptr};

    bool configured{false};
    volatile bool pending_reset{false};
    volatile bool fcch_clear_req{false};

    BasebandThread baseband_thread{baseband_fs, this, baseband::Direction::Receive, false};
};

#endif

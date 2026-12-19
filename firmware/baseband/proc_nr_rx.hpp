#ifndef __PROC_NR_RX_HPP__
#define __PROC_NR_RX_HPP__

#include <array>
#include <cstddef>
#include <cstdint>

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "message.hpp"
#include "nr_defs.hpp"
#include "nr_dsp.hpp"

class NrRxProcessor : public BasebandProcessor {
   public:
    NrRxProcessor();
    ~NrRxProcessor() override;

    NrRxProcessor(const NrRxProcessor&) = delete;
    NrRxProcessor& operator=(const NrRxProcessor&) = delete;

    static void* operator new(size_t size);
    static void operator delete(void* ptr) noexcept;

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

    void worker_run();

   private:
    static constexpr size_t baseband_fs = nr::kFs30k;
    static constexpr size_t kAcqCapLen = 13312u;
    static constexpr int32_t kAcqPostMargin = 1152;
    static constexpr size_t kTrackCapLen = 2048u;
    static constexpr int32_t kTrackPreMargin = 256;

    enum class JobMode : uint8_t {
        Acquire = 0,
        Track = 1,
    };

    void reset_worker_state();
    void request_capture(uint64_t start_sample, size_t len, JobMode mode, uint16_t gen);
    void process_acquire(uint16_t gen);
    void process_track(uint16_t gen);
    void publish_telemetry();
    uint32_t period_samples() const;
    uint32_t acq_phase_step() const;

    nr::PssTemplates pss_tpl{};
    nr::WorkScratch scratch{};
    std::array<complex8_t, kAcqCapLen> cap_buf{};

    volatile uint64_t sample_idx{0ULL};
    volatile uint64_t cap_start_sample{0ULL};
    volatile uint64_t cap_actual_start{0ULL};
    volatile size_t cap_target_len{0u};
    volatile size_t cap_filled{0u};
    volatile bool cap_active{false};
    volatile bool job_ready{false};
    volatile JobMode cap_mode{JobMode::Acquire};
    volatile uint16_t cap_gen{0u};

    volatile nr::SyncState sync_state{nr::SyncState::Searching};
    uint64_t locked_pss_sample{0ULL};
    uint64_t acq_epoch{0ULL};
    uint32_t acq_phase_offset{0u};
    uint16_t locked_pci{0u};
    uint8_t locked_nid2{0u};
    uint8_t missed_tracks{0u};
    uint8_t track_report_div{0u};

    volatile uint16_t live_pci{0u};
    volatile uint16_t live_sfn{0u};
    volatile uint16_t pss_quality{0u};
    volatile int16_t cfo_hz{0};
    volatile int16_t rsrp_dbm{-140};
    volatile int8_t rssi_dbm{-120};
    volatile int8_t rsrq_db{-20};
    volatile int8_t snr_db{0};
    volatile uint8_t live_ssb_index{0u};
    volatile uint8_t scs_khz{30u};
    volatile int8_t squelch_dbm{-108};
    volatile uint16_t tune_gen{0u};
    volatile bool signal_present{false};

    uint32_t carrier_hz{3501120000u};
    uint32_t pwr_acc{0u};
    uint8_t pwr_blocks{0u};
    int8_t peak_rssi_dbm{-120};
    uint32_t telemetry_blocks{0u};
    volatile uint8_t settle_blocks{0u};

    nr::CellInfo cell_info{};

    BinarySemaphore worker_sem_{};
    Thread* worker_thread_{nullptr};

    bool configured{false};
    volatile bool pending_reset{false};

    BasebandThread baseband_thread{baseband_fs, this, baseband::Direction::Receive, false};
};

#endif

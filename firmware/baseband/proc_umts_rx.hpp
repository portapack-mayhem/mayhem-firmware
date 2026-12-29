#ifndef __PROC_UMTS_RX_HPP__
#define __PROC_UMTS_RX_HPP__

#include <array>
#include <cstddef>
#include <cstdint>

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "message.hpp"
#include "umts_defs.hpp"
#include "umts_dsp.hpp"

class UmtsRxProcessor : public BasebandProcessor {
   public:
    UmtsRxProcessor();
    ~UmtsRxProcessor() override;

    UmtsRxProcessor(const UmtsRxProcessor&) = delete;
    UmtsRxProcessor& operator=(const UmtsRxProcessor&) = delete;

    static void* operator new(size_t size);
    static void operator delete(void* ptr) noexcept;

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

    void worker_run();

   private:
    static constexpr size_t baseband_fs = umts::kFs;
    static constexpr size_t kCapBufLen = umts::kSamplesPerSlot * 2u + umts::kHeaderSamples;

    enum class CapMode : uint8_t {
        Idle = 0,
        Psch = 1,
        Ssch = 2,
        Cpich = 3,
        Bch = 4,
    };

    void reset_worker_state();
    void request_psch_capture(uint64_t start_sample, uint16_t gen);
    void request_ssch_capture(uint64_t first_slot_sample, uint16_t gen);
    void request_cpich_capture(uint64_t frame_start_sample, uint16_t gen);
    void start_bch_stream(uint64_t first_slot_sample, uint16_t gen);

    void process_psch(uint16_t gen);
    void process_ssch(uint16_t gen);
    void process_cpich(uint16_t gen);
    void process_bch_slot(uint16_t gen, uint8_t ping_idx, uint8_t slot_idx);
    void publish_telemetry();
    void publish_cell();

    umts::WorkScratch scratch{};
    alignas(4) std::array<complex8_t, kCapBufLen> cap_buf{};

    volatile uint64_t sample_idx{0ULL};
    volatile uint64_t cap_start_sample{0ULL};
    volatile uint64_t cap_actual_start{0ULL};
    volatile size_t cap_target_len{0u};
    volatile size_t cap_filled{0u};
    volatile CapMode cap_mode{CapMode::Idle};
    volatile uint16_t cap_gen{0u};
    volatile bool job_ready{false};

    volatile uint8_t ssch_slot_idx{0u};
    volatile size_t ssch_slot_filled{0u};
    volatile uint64_t ssch_next_sample{0ULL};

    volatile uint64_t bch_next_sample{0ULL};
    volatile uint8_t bch_slot_idx{0u};
    volatile uint8_t bch_ping{0u};
    volatile size_t bch_filled{0u};
    volatile uint8_t bch_ready_ping{0u};
    volatile uint8_t bch_ready_slot{0u};
    volatile bool bch_slot_ready{false};
    volatile int8_t bch_timing_nudge{0};

    volatile umts::SyncState sync_state{umts::SyncState::Searching};
    uint64_t psch_epoch_sample{0ULL};
    uint64_t slot_anchor_sample{0ULL};
    uint64_t frame_anchor_sample{0ULL};
    uint8_t psch_pass{0u};
    uint8_t locked_scg{0u};
    uint16_t locked_psc{0u};
    bool use_sttd{false};
    uint32_t bch_frame_count{0u};
    uint8_t bch_parity_lock_val{0u};
    uint8_t low_cpich_frames{0u};
    uint8_t bch_report_div{0u};

    int32_t dc_i_q12{0};
    int32_t dc_q_q12{0};
    volatile int16_t dc_i_q4{0};
    volatile int16_t dc_q_q4{0};

    volatile uint16_t live_psc{0u};
    volatile uint16_t live_sfn{0u};
    volatile uint16_t psch_quality{0u};
    volatile int16_t cfo_hz{0};
    volatile int16_t rscp_dbm{-140};
    volatile int8_t ecio_db{-24};
    volatile int8_t rssi_dbm{-120};
    volatile int8_t snr_db{0};
    volatile int8_t squelch_dbm{-112};
    volatile uint16_t tune_gen{0u};
    volatile bool signal_present{false};

    uint32_t carrier_hz{2112400000u};
    uint32_t pwr_acc{0u};
    uint8_t pwr_blocks{0u};
    int8_t peak_rssi_dbm{-120};
    uint32_t telemetry_blocks{0u};
    volatile uint8_t settle_blocks{0u};

    umts::RrcState rrc_state{};
    umts::CellInfo cell_info{};

    BinarySemaphore worker_sem_{};
    Thread* worker_thread_{nullptr};

    bool configured{false};
    volatile bool pending_reset{false};

    BasebandThread baseband_thread{
        baseband_fs,
        this,
        baseband::Direction::Receive};
};

#endif

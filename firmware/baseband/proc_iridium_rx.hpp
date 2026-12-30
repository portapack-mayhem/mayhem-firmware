#ifndef __PROC_IRIDIUM_RX_HPP__
#define __PROC_IRIDIUM_RX_HPP__

#include <array>
#include <cstddef>
#include <cstdint>

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "iridium_defs.hpp"
#include "iridium_dsp.hpp"
#include "message.hpp"

class IridiumRxProcessor : public BasebandProcessor {
   public:
    IridiumRxProcessor();
    ~IridiumRxProcessor() override;

    IridiumRxProcessor(const IridiumRxProcessor&) = delete;
    IridiumRxProcessor& operator=(const IridiumRxProcessor&) = delete;

    static void* operator new(size_t size);
    static void operator delete(void* ptr) noexcept;

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

    void worker_run();

   private:
    static constexpr size_t baseband_fs = iridium::kFs;
    static constexpr size_t kPreRingLen = 512u;
    static constexpr size_t kPreCopyLen = 256u;
    static constexpr size_t kDetWinLen = 128u;

    void reset_state();
    void publish_telemetry();

    iridium::WorkScratch scratch{};
    std::array<complex16_t, kPreRingLen> pre_ring{};
    std::array<std::array<complex16_t, iridium::kBurstCapLen>, 2> cap_buf{};

    size_t pre_wr{0u};
    uint8_t decim_cnt{0u};
    int32_t decim_i{0};
    int32_t decim_q{0};

    int32_t dc_i_q12{0};
    int32_t dc_q_q12{0};
    complex16_t prev_decim{0, 0};

    uint32_t det_cnt{0u};
    int32_t det_c1_re{0};
    int32_t det_c1_im{0};
    uint32_t det_pwr{0u};
    uint32_t noise_pwr{100u};
    uint32_t holdoff_samples{0u};

    uint8_t cap_wr_idx{0u};
    size_t cap_filled{0u};
    bool cap_active{false};
    int8_t cap_rssi_dbm[2]{-120, -120};
    volatile bool buf_ready[2]{false, false};

    uint32_t rssi_pwr_acc{0u};
    uint16_t rssi_blocks{0u};
    uint32_t telemetry_blocks{0u};

    volatile int8_t rssi_dbm{-120};
    volatile int8_t peak_rssi_dbm{-120};
    volatile int8_t squelch_dbm{-108};
    volatile uint16_t bursts_seen{0u};
    volatile uint16_t ira_decoded{0u};
    volatile int32_t last_doppler_hz{0};
    volatile uint16_t tune_gen{0u};
    volatile bool pending_reset{false};
    bool configured{false};

    BinarySemaphore worker_sem_{};
    Thread* worker_thread_{nullptr};

    BasebandThread baseband_thread{
        baseband_fs,
        this,
        baseband::Direction::Receive};
};

#endif

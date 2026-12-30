#ifndef __PROC_ANTPLUS_TX_HPP__
#define __PROC_ANTPLUS_TX_HPP__

#include <cstddef>
#include <cstdint>

#include "antplus_defs.hpp"
#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "complex.hpp"
#include "message.hpp"

class AntPlusTxProcessor : public BasebandProcessor {
   public:
    AntPlusTxProcessor();

    AntPlusTxProcessor(const AntPlusTxProcessor&) = delete;
    AntPlusTxProcessor& operator=(const AntPlusTxProcessor&) = delete;

    static void* operator new(size_t size);
    static void operator delete(void* ptr) noexcept;

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

   private:
    static constexpr size_t kFrameBytes = 18u;
    static constexpr size_t kFrameBits = kFrameBytes * 8u;
    static constexpr size_t kSamplesPerBit = 4u;
    static constexpr size_t kFrameSamples = kFrameBits * kSamplesPerBit;
    static constexpr size_t kPadSamples = 8u;
    static constexpr size_t kBurstSamples = kFrameSamples + kPadSamples * 2u;
    static constexpr uint32_t kPeriodBlocks = 488u;

    void build_next_packet();
    void fill_payload(uint8_t data[8]);
    void modulate_frame(const uint8_t frame[kFrameBytes]);
    static uint16_t crc16_ccitt(const uint8_t* data, size_t len);
    static int8_t sin256(uint8_t idx);
    static int8_t cos256(uint8_t idx);

    uint16_t device_id_{12345u};
    uint16_t mfr_id_{1u};
    uint16_t val1_{72u};
    uint16_t val2_{85u};
    int16_t temp_x10_{220};
    uint8_t device_type_{antplus::kDevHrm};
    uint8_t battery_pct_{85u};
    bool tx_enabled_{false};

    complex8_t burst_iq_[kBurstSamples]{};
    uint32_t block_counter_{0u};
    uint32_t pkts_sent_{0u};
    uint32_t msg_seq_{0u};

    uint8_t hrm_beat_cnt_{0u};
    uint16_t hrm_beat_time_{0u};
    uint16_t hrm_prev_beat_time_{0u};
    uint32_t hrm_beat_acc_ms_{0u};
    uint8_t hrm_toggle_{0u};

    uint8_t pwr_event_cnt_{0u};
    uint16_t pwr_acc_w_{0u};

    uint16_t bsc_cad_time_{0u};
    uint16_t bsc_cad_rev_{0u};
    uint32_t bsc_cad_acc_{0u};
    uint16_t bsc_spd_time_{0u};
    uint16_t bsc_spd_rev_{0u};
    uint32_t bsc_spd_acc_{0u};

    uint8_t env_event_cnt_{0u};
    uint8_t sdm_stride_cnt_{0u};
    uint32_t sdm_stride_acc_{0u};

    TXProgressMessage txprogress_msg_{};

    BasebandThread baseband_thread{
        antplus::kFs,
        this,
        baseband::Direction::Transmit,
        false};
};

#endif

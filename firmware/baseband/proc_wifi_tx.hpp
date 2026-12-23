#ifndef __PROC_WIFI_TX_HPP__
#define __PROC_WIFI_TX_HPP__

#include <cstddef>
#include <cstdint>

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "complex.hpp"
#include "message.hpp"
#include "wifi_defs.hpp"

class WifiTxProcessor : public BasebandProcessor {
   public:
    WifiTxProcessor();

    WifiTxProcessor(const WifiTxProcessor&) = delete;
    WifiTxProcessor& operator=(const WifiTxProcessor&) = delete;

    static void* operator new(size_t size);
    static void operator delete(void* ptr) noexcept;

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

   private:
    static constexpr size_t kMaxPsduBytes = 168u;
    static constexpr size_t kMaxPhaseBitBytes = 196u;
    static constexpr uint32_t kGapBlocks = 96u;
    static constexpr uint32_t kBurstPeriodUs = 19000u;

    enum class TxState : uint8_t {
        Idle = 0,
        Frame = 1,
        Gap = 2,
    };

    void prepare_frame();
    static uint16_t compute_plcp_hec(const uint8_t* hdr4);
    static uint32_t compute_crc32_ieee(const uint8_t* data, size_t len);
    static size_t append_security_ies(uint8_t* dst, wifi::Security sec);

    char cfg_ssid_[33]{};
    uint8_t cfg_bssid_[6]{};
    uint8_t cfg_ssid_len_{0u};
    uint8_t cfg_channel_{1u};
    wifi::Security cfg_security_{wifi::Security::Wpa2Psk};
    bool tx_enabled_{false};
    bool cfg_dirty_{false};

    uint8_t phase_bits_[kMaxPhaseBitBytes]{};
    size_t total_bits_{0u};
    size_t bit_idx_{0u};
    uint8_t chip_idx_{0u};
    uint8_t cur_phase_{0u};

    TxState state_{TxState::Idle};
    uint32_t gap_left_{0u};
    uint16_t seq_num_{0u};
    uint64_t tsf_us_{1000000ULL};
    uint32_t pkts_sent_{0u};
    uint32_t last_reported_{0u};

    TXProgressMessage txprogress_msg_{};

    BasebandThread baseband_thread{
        wifi::kDsssFs,
        this,
        baseband::Direction::Transmit,
        false};
};

#endif

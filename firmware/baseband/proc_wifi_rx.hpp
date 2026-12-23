#ifndef __PROC_WIFI_RX_HPP__
#define __PROC_WIFI_RX_HPP__

#include <cstddef>
#include <cstdint>

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "complex.hpp"
#include "message.hpp"
#include "wifi_defs.hpp"
#include "wifi_dsp.hpp"

class WifiRxProcessor : public BasebandProcessor {
   public:
    WifiRxProcessor();

    WifiRxProcessor(const WifiRxProcessor&) = delete;
    WifiRxProcessor& operator=(const WifiRxProcessor&) = delete;

    static void* operator new(size_t size);
    static void operator delete(void* ptr) noexcept;

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

   private:
    static constexpr size_t kBlockSamples = 2048u;
#if defined(PORTAPACK_M4_RAM_SIZE) && PORTAPACK_M4_RAM_SIZE > 90112
    static constexpr size_t kMaxCaptureBlocks = 23u;
#else
    static constexpr size_t kMaxCaptureBlocks = 13u;
#endif
    static constexpr size_t kMaxCaptureSamples = kBlockSamples * kMaxCaptureBlocks;
    static constexpr size_t baseband_fs = wifi::kDsssFs;

    static void on_beacon_cb(const wifi::BeaconPacket& pkt, void* ctx);
    void handle_beacon(const wifi::BeaconPacket& pkt);

    complex8_t cap_buf_[kMaxCaptureSamples]{};
    wifi::BeaconDecoder decoder_{};

    size_t cap_idx_{0u};
    uint32_t noise_pwr_{64u};
    uint32_t idle_blocks_{0u};
    uint32_t stats_max_sq_{0u};
    uint32_t stats_blocks_{0u};
    int32_t dc_i_{0};
    int32_t dc_q_{0};
    uint16_t tune_gen_{0u};
    uint8_t rx_channel_{1u};
    uint8_t cooldown_{0u};
    uint8_t pre_slot_{0u};
    bool pre_valid_{false};
    bool capturing_{false};
    bool configured_{false};

    BasebandThread baseband_thread{
        baseband_fs,
        this,
        baseband::Direction::Receive,
        false};
};

#endif

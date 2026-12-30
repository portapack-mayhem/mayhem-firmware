#ifndef __PROC_GPS_TX_HPP__
#define __PROC_GPS_TX_HPP__

#include <cstddef>
#include <cstdint>

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "complex.hpp"
#include "message.hpp"

class GpsTxProcessor : public BasebandProcessor {
   public:
    GpsTxProcessor();

    GpsTxProcessor(const GpsTxProcessor&) = delete;
    GpsTxProcessor& operator=(const GpsTxProcessor&) = delete;

    static void* operator new(size_t size);
    static void operator delete(void* ptr) noexcept;

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

   private:
    static constexpr uint32_t kFs = 2046000u;
    static constexpr size_t kMaxSvs = 5u;
    static constexpr size_t kBlockSamples = 256u;
    static constexpr uint32_t kOrbitStepSamples = 40920u;
    static constexpr uint32_t kFullOrbitSamples = 204600u;

    struct SvChannel {
        uint32_t ca_code[32]{};
        uint32_t sf_words[5][10]{};
        int32_t m0_sc{0};
        int32_t omega0_sc{0};
        int32_t i0_sc{0};
        uint8_t prn{1u};
        bool configured{false};

        int64_t rho_mm{0};
        int64_t rho_next_mm{0};
        int64_t last_rx_ms{100};
        uint32_t total_ms{0u};
        int64_t slip_acc{0};
        int32_t dopp_samp_step{0};
        uint32_t carr_phi{0u};
        int32_t carr_step{0};

        uint32_t chip_word{0u};
        uint32_t nav_mask{0u};
        uint8_t word_idx{0u};
        uint8_t bits_left{0u};
        uint8_t half_chip{0u};

        uint8_t ms_in_bit{0u};
        uint16_t bit_in_sf{0u};
        uint8_t sf_idx{0u};
        uint32_t how_tow{1u};
        int16_t doppler_hz{0};
    };

    void init_iq_lut();
    static void generate_ca_code(uint8_t prn, uint32_t out_words[32]);
    static uint32_t encode_gps_word(uint32_t data24, uint32_t prev_word, bool solve_d29_d30);
    static int32_t sin_q30(uint32_t ang);
    static int32_t cos_q30(uint32_t ang);
    static uint64_t isqrt64(uint64_t x);

    int64_t compute_pseudorange_mm(const SvChannel& sv, int64_t t_rx_ms) const;
    void init_simulation();
    void update_one_sv_orbit();
    static void advance_word_and_nav(SvChannel& sv);
    static void advance_one_chip(SvChannel& sv);

    template <uint8_t Mode>
    [[gnu::noinline]] void mix_sv_block(SvChannel& sv, uint32_t* acc, complex8_t* out_buf, size_t count);

    SvChannel svs_[kMaxSvs]{};
    alignas(4) uint32_t iq_lut_[256]{};
    alignas(4) uint32_t acc_buf_[kBlockSamples]{};

    int64_t user_x_mm_{0};
    int64_t user_y_mm_{0};
    int64_t user_z_mm_{0};
    uint8_t num_svs_{5u};
    bool tx_enabled_{false};

    int64_t sim_rx_ms_{100};
    uint32_t samples_to_step_{0u};
    uint8_t next_update_sv_{0u};
    uint8_t status_ticks_{0u};

    GpsTxStatusMessage status_msg_{};

    BasebandThread baseband_thread{
        kFs,
        this,
        baseband::Direction::Transmit,
        false};
};

#endif

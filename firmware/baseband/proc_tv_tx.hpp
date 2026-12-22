#ifndef __PROC_TV_TX_HPP__
#define __PROC_TV_TX_HPP__

#include <cstddef>
#include <cstdint>

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "complex.hpp"
#include "message.hpp"

class TvTxProcessor : public BasebandProcessor {
   public:
    TvTxProcessor();

    TvTxProcessor(const TvTxProcessor&) = delete;
    TvTxProcessor& operator=(const TvTxProcessor&) = delete;

    static void* operator new(size_t size);
    static void operator delete(void* ptr) noexcept;

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

   private:
    static constexpr uint32_t kFs = 10000000u;
    static constexpr size_t kImgW = 168u;
    static constexpr size_t kImgH = 126u;
    static constexpr size_t kChromaW = kImgW / 2u;
    static constexpr size_t kChromaH = kImgH / 2u;
    static constexpr size_t kMaxLineSamples = 640u;

    static constexpr int8_t kSyncLevel = 120;
    static constexpr int8_t kBlankLevel = 90;
    static constexpr int8_t kPalBlack = 90;
    static constexpr int8_t kNtscBlack = 86;
    static constexpr int8_t kBurstAmp = 15;

    static constexpr uint32_t kPalScStep = 1904224844u;
    static constexpr uint32_t kNtscScStep = 1537402759u;

    enum class LineType : uint8_t {
        BroadBroad = 0,
        BroadShort = 1,
        ShortShort = 2,
        ShortBroad = 3,
        ShortBlank = 4,
        BlankShort = 5,
        Blank = 6,
        Active = 7,
    };

    void init_sin_lut();
    void fill_color_bars();
    void render_line();
    void render_sync_halves(size_t line_len, size_t half_len, size_t p0, size_t p1);
    void render_normal_line(size_t line_len, bool is_active, uint16_t active_idx, uint16_t active_total);
    void fill_iq(size_t start, size_t count, int8_t level);

    uint8_t y_buf_[kImgH][kImgW]{};
    int8_t u_buf_[kChromaH][kChromaW]{};
    int8_t v_buf_[kChromaH][kChromaW]{};
    int8_t sin_lut_[320]{};
    complex8_t line_buf_[kMaxLineSamples]{};

    size_t line_len_{640u};
    size_t line_pos_{640u};
    uint16_t line_num_{0u};
    uint8_t ntsc_frac_{0u};
    uint32_t sc_phase_{0u};
    int8_t pal_v_sign_{1};

    uint8_t standard_{0u};
    uint8_t color_mode_{1u};
    bool tx_enabled_{false};

    uint32_t frames_sent_{0u};
    uint32_t report_counter_{0u};
    TXProgressMessage txprogress_msg_{};

    BasebandThread baseband_thread{
        kFs,
        this,
        baseband::Direction::Transmit,
        false};
};

#endif

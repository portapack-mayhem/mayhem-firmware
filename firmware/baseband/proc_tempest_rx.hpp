#ifndef __PROC_TEMPEST_RX_HPP__
#define __PROC_TEMPEST_RX_HPP__

#include <cstddef>
#include <cstdint>

#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "complex.hpp"
#include "message.hpp"

class TempestRxProcessor : public BasebandProcessor {
   public:
    TempestRxProcessor();

    TempestRxProcessor(const TempestRxProcessor&) = delete;
    TempestRxProcessor& operator=(const TempestRxProcessor&) = delete;

    static void* operator new(size_t size);
    static void operator delete(void* ptr) noexcept;

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

   private:
    static constexpr uint32_t kFs = 6000000u;
    static constexpr size_t kFbW = 128u;
    static constexpr size_t kFbH = 128u;
    static constexpr size_t kRowsPerSlice = 4u;

    void clear_framebuffer();
    void update_contrast_and_score();
    void export_slice(uint8_t slice_idx);

    uint16_t fb_[kFbH][kFbW]{};
    uint32_t h_prof_[kFbW]{};

    uint32_t x_phase_{0u};
    uint32_t y_phase_{0u};
    uint32_t x_step_{48318382u};
    uint32_t y_line_step_{3817749u};

    uint8_t avg_shift_{2u};
    uint8_t x_shift_{0u};
    uint8_t y_shift_{0u};
    bool invert_{false};

    uint16_t agc_min_{0u};
    uint16_t agc_span_{1024u};
    uint16_t scan_score_{0u};
    uint32_t scan_lines_{0u};

    BasebandThread baseband_thread{
        kFs,
        this,
        baseband::Direction::Receive,
        false};
};

#endif

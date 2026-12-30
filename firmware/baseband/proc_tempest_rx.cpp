#include "proc_tempest_rx.hpp"

#include <cstring>

#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

namespace {

alignas(8) uint8_t tempest_rx_storage[sizeof(TempestRxProcessor)];

inline __attribute__((always_inline)) uint32_t sxtb16(uint32_t v) {
    uint32_t res;
    asm("sxtb16 %0, %1" : "=r"(res) : "r"(v));
    return res;
}

inline __attribute__((always_inline)) uint32_t sxtb16_ror8(uint32_t v) {
    uint32_t res;
    asm("sxtb16 %0, %1, ror #8" : "=r"(res) : "r"(v));
    return res;
}

inline __attribute__((always_inline)) int32_t smulbb(uint32_t a, uint32_t b) {
    int32_t res;
    asm("smulbb %0, %1, %2" : "=r"(res) : "r"(a), "r"(b));
    return res;
}

inline __attribute__((always_inline)) int32_t smlabb(uint32_t a, uint32_t b, int32_t acc) {
    int32_t res;
    asm("smlabb %0, %1, %2, %3" : "=r"(res) : "r"(a), "r"(b), "r"(acc));
    return res;
}

inline __attribute__((always_inline)) int32_t smultt(uint32_t a, uint32_t b) {
    int32_t res;
    asm("smultt %0, %1, %2" : "=r"(res) : "r"(a), "r"(b));
    return res;
}

inline __attribute__((always_inline)) int32_t smlatt(uint32_t a, uint32_t b, int32_t acc) {
    int32_t res;
    asm("smlatt %0, %1, %2, %3" : "=r"(res) : "r"(a), "r"(b), "r"(acc));
    return res;
}

}  // namespace

void* TempestRxProcessor::operator new(size_t) {
    return tempest_rx_storage;
}

void TempestRxProcessor::operator delete(void*) noexcept {
}

TempestRxProcessor::TempestRxProcessor() {
    clear_framebuffer();
    baseband_thread.start();
}

void TempestRxProcessor::clear_framebuffer() {
    std::memset(fb_, 0, sizeof(fb_));
    std::memset(h_prof_, 0, sizeof(h_prof_));
    scan_lines_ = 0u;
    scan_score_ = 0u;
    agc_min_ = 0u;
    agc_span_ = 1024u;
}

void TempestRxProcessor::execute(const buffer_c8_t& buffer) {
    uint32_t xp = x_phase_;
    uint32_t yp = y_phase_;
    const uint32_t xstep = x_step_;
    const uint32_t ystep = y_line_step_;
    const uint8_t shift = avg_shift_;
    uint16_t* row = fb_[yp >> 25];
    uint32_t* const hp = h_prof_;

    const uint32_t* p32 = reinterpret_cast<const uint32_t*>(buffer.p);
    const size_t pairs = buffer.count >> 1;

    if (shift == 0u) {
        for (size_t k = 0u; k < pairs; ++k) {
            const uint32_t w = *p32++;
            const uint32_t iv = sxtb16(w);
            const uint32_t qv = sxtb16_ror8(w);
            const uint32_t p0 = static_cast<uint32_t>(smlabb(qv, qv, smulbb(iv, iv)));
            const uint32_t p1 = static_cast<uint32_t>(smlatt(qv, qv, smultt(iv, iv)));

            const uint32_t x0 = xp >> 25;
            uint32_t prev = xp;
            xp += xstep;
            row[x0] = static_cast<uint16_t>(p0);
            if (xp < prev) {
                yp += ystep;
                row = fb_[yp >> 25];
                ++scan_lines_;
            }

            const uint32_t x1 = xp >> 25;
            prev = xp;
            xp += xstep;
            row[x1] = static_cast<uint16_t>(p1);
            hp[x1] = (hp[x1] - (hp[x1] >> 8)) + p1;
            if (xp < prev) {
                yp += ystep;
                row = fb_[yp >> 25];
                ++scan_lines_;
            }
        }
    } else {
        for (size_t k = 0u; k < pairs; ++k) {
            const uint32_t w = *p32++;
            const uint32_t iv = sxtb16(w);
            const uint32_t qv = sxtb16_ror8(w);
            const int32_t p0 = smlabb(qv, qv, smulbb(iv, iv));
            const int32_t p1 = smlatt(qv, qv, smultt(iv, iv));

            const uint32_t x0 = xp >> 25;
            uint32_t prev = xp;
            xp += xstep;
            const int32_t c0 = row[x0];
            row[x0] = static_cast<uint16_t>(c0 + ((p0 - c0) >> shift));
            if (xp < prev) {
                yp += ystep;
                row = fb_[yp >> 25];
                ++scan_lines_;
            }

            const uint32_t x1 = xp >> 25;
            prev = xp;
            xp += xstep;
            const int32_t c1 = row[x1];
            row[x1] = static_cast<uint16_t>(c1 + ((p1 - c1) >> shift));
            hp[x1] = (hp[x1] - (hp[x1] >> 8)) + static_cast<uint32_t>(p1);
            if (xp < prev) {
                yp += ystep;
                row = fb_[yp >> 25];
                ++scan_lines_;
            }
        }
    }

    x_phase_ = xp;
    y_phase_ = yp;
}

void TempestRxProcessor::update_contrast_and_score() {
    uint16_t mn = 65535u;
    uint16_t mx = 0u;
    for (size_t y = 0u; y < kFbH; y += 2u) {
        const uint16_t* const r = fb_[y];
        for (size_t x = 0u; x < kFbW; x += 2u) {
            const uint16_t v = r[x];
            if (v < mn) mn = v;
            if (v > mx) mx = v;
        }
    }

    uint32_t span = (mx > mn) ? static_cast<uint32_t>(mx - mn) : 1u;
    if (span < 64u) {
        span = 64u;
    }
    agc_min_ = mn;
    agc_span_ = static_cast<uint16_t>((span > 65535u) ? 65535u : span);

    uint32_t hmin = 0xFFFFFFFFu;
    uint32_t hmax = 0u;
    uint64_t hsum = 0ULL;
    for (size_t i = 0u; i < 32u; ++i) {
        const size_t base = i * 4u;
        const uint32_t v = h_prof_[base] + h_prof_[base + 1u] + h_prof_[base + 2u] + h_prof_[base + 3u];
        if (v < hmin) hmin = v;
        if (v > hmax) hmax = v;
        hsum += v;
    }
    const uint32_t hmean = static_cast<uint32_t>(hsum >> 5);
    if (hmean > 64u && hmax > hmin) {
        const uint32_t contrast = ((hmax - hmin) * 100u) / hmean;
        scan_score_ = static_cast<uint16_t>((contrast > 999u) ? 999u : contrast);
    } else {
        scan_score_ = 0u;
    }
}

void TempestRxProcessor::export_slice(uint8_t slice_idx) {
    if (slice_idx == 0u) {
        update_contrast_and_score();
    }
    if (slice_idx >= 32u) {
        shared_memory.bb_data.data[0] = static_cast<uint8_t>(scan_score_ & 0xFFu);
        shared_memory.bb_data.data[1] = static_cast<uint8_t>((scan_score_ >> 8) & 0xFFu);
        shared_memory.bb_data.data[2] = static_cast<uint8_t>(scan_lines_ & 0xFFu);
        shared_memory.bb_data.data[3] = static_cast<uint8_t>((scan_lines_ >> 8) & 0xFFu);
        return;
    }

    const uint32_t mn = agc_min_;
    const uint32_t inv = (255u << 16) / static_cast<uint32_t>(agc_span_);
    const uint8_t xs = x_shift_;
    const uint8_t ys = y_shift_;
    const bool inv_pol = invert_;
    uint8_t* dst = shared_memory.bb_data.data;

    for (size_t dr = 0u; dr < kRowsPerSlice; ++dr) {
        const size_t y = (static_cast<size_t>(slice_idx) * kRowsPerSlice + dr + ys) & (kFbH - 1u);
        const uint16_t* const src = fb_[y];
        for (size_t x = 0u; x < kFbW; ++x) {
            const uint16_t raw = src[(x + xs) & (kFbW - 1u)];
            uint32_t v = (raw > mn) ? ((static_cast<uint32_t>(raw - mn) * inv) >> 16) : 0u;
            if (v > 255u) v = 255u;
            if (inv_pol) v = 255u - v;
            *dst++ = static_cast<uint8_t>(v);
        }
    }
}

void TempestRxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::TempestConfigure) {
        const auto& cfg = *reinterpret_cast<const TempestConfigureMessage*>(message);
        if (cfg.x_step != 0u) {
            x_step_ = cfg.x_step;
        }
        if (cfg.y_line_step != 0u) {
            y_line_step_ = cfg.y_line_step;
        }
        avg_shift_ = (cfg.avg_shift <= 4u) ? cfg.avg_shift : 4u;
        x_shift_ = cfg.x_shift & 0x7Fu;
        y_shift_ = cfg.y_shift & 0x7Fu;
        invert_ = cfg.invert;
        if (cfg.clear_fb) {
            clear_framebuffer();
        } else if (cfg.reset_scan) {
            std::memset(h_prof_, 0, sizeof(h_prof_));
            scan_lines_ = 0u;
            scan_score_ = 0u;
        }
    } else if (message->id == Message::ID::TempestSliceReq) {
        const auto& req = *reinterpret_cast<const TempestSliceReqMessage*>(message);
        export_slice(req.slice_idx);
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<TempestRxProcessor>()};
    event_dispatcher.run();
    return 0;
}

#include "proc_tv_tx.hpp"

#include <cstring>

#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

namespace {

alignas(8) uint8_t tv_tx_storage[sizeof(TvTxProcessor)];

constexpr int8_t kSinQuarter127[65] = {
    0, 3, 6, 9, 12, 16, 19, 22,
    25, 28, 31, 34, 37, 40, 43, 46,
    49, 51, 54, 57, 60, 63, 65, 68,
    71, 73, 76, 78, 81, 83, 85, 88,
    90, 92, 94, 96, 98, 100, 102, 104,
    106, 107, 109, 111, 112, 113, 115, 116,
    117, 118, 120, 121, 122, 122, 123, 124,
    125, 125, 126, 126, 126, 127, 127, 127,
    127};

constexpr uint8_t kEbuBarsRgb[8][3] = {
    {191u, 191u, 191u},
    {191u, 191u, 0u},
    {0u, 191u, 191u},
    {0u, 191u, 0u},
    {191u, 0u, 191u},
    {191u, 0u, 0u},
    {0u, 0u, 191u},
    {0u, 0u, 0u}};

inline __attribute__((always_inline)) int32_t smuad_i16(uint32_t a, uint32_t b) {
    int32_t res;
    asm("smuad %0, %1, %2" : "=r"(res) : "r"(a), "r"(b));
    return res;
}

inline __attribute__((always_inline)) uint32_t pack_i16(int32_t lo, int32_t hi) {
    uint32_t res;
    asm("pkhbt %0, %1, %2, lsl #16" : "=r"(res) : "r"(lo), "r"(hi));
    return res;
}

inline int8_t sin_from_idx(size_t i) {
    const size_t idx = i & 255u;
    const size_t q = idx & 63u;
    const size_t quad = idx >> 6;
    if (quad == 0u) return kSinQuarter127[q];
    if (quad == 1u) return kSinQuarter127[64u - q];
    if (quad == 2u) return static_cast<int8_t>(-kSinQuarter127[q]);
    return static_cast<int8_t>(-kSinQuarter127[64u - q]);
}

inline uint8_t y_to_dac(uint8_t y) {
    return static_cast<uint8_t>(90u - ((static_cast<uint32_t>(y) * 56u) >> 8));
}

void fast_zero_iq(complex8_t* dst, size_t count) {
    uint32_t* p = reinterpret_cast<uint32_t*>(dst);
    size_t words = count >> 1;
    while (words >= 4u) {
        p[0] = 0u;
        p[1] = 0u;
        p[2] = 0u;
        p[3] = 0u;
        p += 4;
        words -= 4u;
    }
    while (words-- > 0u) {
        *p++ = 0u;
    }
}

void fast_copy_iq(complex8_t* dst, const complex8_t* src, size_t count) {
    if (((reinterpret_cast<uintptr_t>(dst) | reinterpret_cast<uintptr_t>(src)) & 3u) == 0u) {
        uint32_t* d32 = reinterpret_cast<uint32_t*>(dst);
        const uint32_t* s32 = reinterpret_cast<const uint32_t*>(src);
        size_t words = count >> 1;
        while (words >= 4u) {
            const uint32_t w0 = s32[0];
            const uint32_t w1 = s32[1];
            const uint32_t w2 = s32[2];
            const uint32_t w3 = s32[3];
            d32[0] = w0;
            d32[1] = w1;
            d32[2] = w2;
            d32[3] = w3;
            s32 += 4;
            d32 += 4;
            words -= 4u;
        }
        while (words-- > 0u) {
            *d32++ = *s32++;
        }
        if (count & 1u) {
            dst[count - 1u] = src[count - 1u];
        }
        return;
    }

    uint16_t* d16 = reinterpret_cast<uint16_t*>(dst);
    const uint16_t* s16 = reinterpret_cast<const uint16_t*>(src);
    while (count >= 4u) {
        const uint16_t v0 = s16[0];
        const uint16_t v1 = s16[1];
        const uint16_t v2 = s16[2];
        const uint16_t v3 = s16[3];
        d16[0] = v0;
        d16[1] = v1;
        d16[2] = v2;
        d16[3] = v3;
        s16 += 4;
        d16 += 4;
        count -= 4u;
    }
    while (count-- > 0u) {
        *d16++ = *s16++;
    }
}

}  // namespace

void* TvTxProcessor::operator new(size_t) {
    return tv_tx_storage;
}

void TvTxProcessor::operator delete(void*) noexcept {
}

TvTxProcessor::TvTxProcessor() {
    init_luts();
    fill_color_bars();
    baseband_thread.start();
}

void TvTxProcessor::init_luts() {
    for (size_t i = 0u; i < 256u; ++i) {
        const int32_t s = sin_from_idx(i);
        const int32_t c = sin_from_idx(i + 64u);
        sc_pos_lut_[i] = pack_i16(s, c);
        sc_neg_lut_[i] = pack_i16(s, -c);
        const int32_t b = (static_cast<int32_t>(kBurstAmp) * s) >> 7;
        burst_lut_[i] = static_cast<int8_t>(kBlankLevel - b);
    }
}

void TvTxProcessor::fill_color_bars() {
    uint8_t y_bar[8];
    int8_t u_bar[8];
    int8_t v_bar[8];
    for (size_t b = 0u; b < 8u; ++b) {
        const int32_t r = kEbuBarsRgb[b][0];
        const int32_t g = kEbuBarsRgb[b][1];
        const int32_t bl = kEbuBarsRgb[b][2];
        const int32_t y = (77 * r + 150 * g + 29 * bl) >> 8;
        const int32_t u = (26 * (bl - y)) >> 8;
        const int32_t v = (46 * (r - y)) >> 8;
        y_bar[b] = y_to_dac(static_cast<uint8_t>(y));
        u_bar[b] = static_cast<int8_t>(u);
        v_bar[b] = static_cast<int8_t>(v);
    }

    for (size_t row = 0u; row < kImgH; ++row) {
        for (size_t x = 0u; x < kImgW; ++x) {
            const size_t b = x / 21u;
            y_dac_buf_[row][x] = y_bar[(b < 8u) ? b : 7u];
        }
    }
    for (size_t cy = 0u; cy < kChromaH; ++cy) {
        for (size_t cx = 0u; cx < kChromaW; ++cx) {
            const size_t b = (cx * 2u) / 21u;
            const size_t bi = (b < 8u) ? b : 7u;
            u_buf_[cy][cx] = u_bar[bi];
            v_buf_[cy][cx] = v_bar[bi];
        }
    }
}

void TvTxProcessor::fill_iq(size_t start, size_t count, int8_t level) {
    if (count == 0u) return;
    complex8_t* p = line_buf_ + start;
    const complex8_t s{level, 0};
    if (start & 1u) {
        *p++ = s;
        --count;
    }
    const uint32_t lv = static_cast<uint8_t>(level);
    const uint32_t pair = lv | (lv << 16);
    uint32_t* p32 = reinterpret_cast<uint32_t*>(p);
    size_t words = count >> 1;
    while (words >= 4u) {
        p32[0] = pair;
        p32[1] = pair;
        p32[2] = pair;
        p32[3] = pair;
        p32 += 4;
        words -= 4u;
    }
    while (words-- > 0u) {
        *p32++ = pair;
    }
    if (count & 1u) {
        *reinterpret_cast<complex8_t*>(p32) = s;
    }
}

void TvTxProcessor::render_sync_halves(size_t line_len, size_t half_len, size_t p0, size_t p1) {
    fill_iq(0u, p0, kSyncLevel);
    fill_iq(p0, half_len - p0, kBlankLevel);
    const size_t rem = line_len - half_len;
    if (p1 > 0u) {
        fill_iq(half_len, p1, kSyncLevel);
        fill_iq(half_len + p1, rem - p1, kBlankLevel);
    } else {
        fill_iq(half_len, rem, kBlankLevel);
    }
    const uint32_t step = (standard_ == 0u) ? kPalScStep : kNtscScStep;
    sc_phase_ += step * static_cast<uint32_t>(line_len);
}

void TvTxProcessor::render_normal_line(size_t line_len, bool is_active, uint16_t active_idx, uint16_t active_total) {
    const bool is_pal = (standard_ == 0u);
    const uint32_t sc_step = is_pal ? kPalScStep : kNtscScStep;
    const size_t hsync_len = 47u;
    const size_t burst_start = is_pal ? 56u : 54u;
    const size_t burst_end = 78u;
    const size_t active_start = is_pal ? 112u : 104u;
    const size_t active_len = kImgW * 3u;
    const size_t active_end = active_start + active_len;

    fill_iq(0u, hsync_len, kSyncLevel);
    fill_iq(hsync_len, burst_start - hsync_len, kBlankLevel);

    uint32_t phi = sc_phase_ + sc_step * static_cast<uint32_t>(burst_start);

    if (color_mode_ != 0u) {
        const uint8_t burst_off = is_pal ? ((pal_v_sign_ > 0) ? 96u : 160u) : 128u;
        const int8_t* const bt = burst_lut_;
        uint32_t* bdst = reinterpret_cast<uint32_t*>(line_buf_ + burst_start);
        const size_t bpairs = (burst_end - burst_start) >> 1;
        for (size_t i = 0u; i < bpairs; ++i) {
            const uint32_t b0 = static_cast<uint8_t>(bt[static_cast<uint8_t>((phi >> 24) + burst_off)]);
            phi += sc_step;
            const uint32_t b1 = static_cast<uint8_t>(bt[static_cast<uint8_t>((phi >> 24) + burst_off)]);
            phi += sc_step;
            *bdst++ = b0 | (b1 << 16);
        }
    } else {
        fill_iq(burst_start, burst_end - burst_start, kBlankLevel);
        phi += sc_step * static_cast<uint32_t>(burst_end - burst_start);
    }

    if (!is_active) {
        fill_iq(burst_end, line_len - burst_end, kBlankLevel);
        sc_phase_ += sc_step * static_cast<uint32_t>(line_len);
        return;
    }

    fill_iq(burst_end, active_start - burst_end, kBlankLevel);
    phi += sc_step * static_cast<uint32_t>(active_start - burst_end);

    uint32_t img_y = (static_cast<uint32_t>(active_idx) * static_cast<uint32_t>(kImgH)) / static_cast<uint32_t>(active_total);
    if (img_y >= kImgH) {
        img_y = kImgH - 1u;
    }
    const uint8_t* y_row = y_dac_buf_[img_y];
    uint32_t* dst32 = reinterpret_cast<uint32_t*>(line_buf_ + active_start);

    if (color_mode_ != 0u) {
        const size_t cy = img_y >> 1;
        const int8_t* u_row = u_buf_[cy];
        const int8_t* v_row = v_buf_[cy];
        const uint32_t* const sc_lut = (is_pal && pal_v_sign_ < 0) ? sc_neg_lut_ : sc_pos_lut_;

        for (size_t cx = 0u; cx < kChromaW; ++cx) {
            const uint32_t uv = pack_i16(*u_row++, *v_row++);
            const int32_t y0 = *y_row++;
            const int32_t y1 = *y_row++;

            const uint32_t s0 = static_cast<uint32_t>(y0 - (smuad_i16(uv, sc_lut[phi >> 24]) >> 7));
            phi += sc_step;
            const uint32_t s1 = static_cast<uint32_t>(y0 - (smuad_i16(uv, sc_lut[phi >> 24]) >> 7));
            phi += sc_step;
            dst32[0] = s0 | (s1 << 16);

            const uint32_t s2 = static_cast<uint32_t>(y0 - (smuad_i16(uv, sc_lut[phi >> 24]) >> 7));
            phi += sc_step;
            const uint32_t s3 = static_cast<uint32_t>(y1 - (smuad_i16(uv, sc_lut[phi >> 24]) >> 7));
            phi += sc_step;
            dst32[1] = s2 | (s3 << 16);

            const uint32_t s4 = static_cast<uint32_t>(y1 - (smuad_i16(uv, sc_lut[phi >> 24]) >> 7));
            phi += sc_step;
            const uint32_t s5 = static_cast<uint32_t>(y1 - (smuad_i16(uv, sc_lut[phi >> 24]) >> 7));
            phi += sc_step;
            dst32[2] = s4 | (s5 << 16);

            dst32 += 3;
        }
    } else {
        for (size_t cx = 0u; cx < kChromaW; ++cx) {
            const uint32_t y0 = *y_row++;
            const uint32_t y1 = *y_row++;
            dst32[0] = y0 | (y0 << 16);
            dst32[1] = y0 | (y1 << 16);
            dst32[2] = y1 | (y1 << 16);
            dst32 += 3;
        }
    }

    fill_iq(active_end, line_len - active_end, kBlankLevel);
    sc_phase_ += sc_step * static_cast<uint32_t>(line_len);
}

void TvTxProcessor::render_line() {
    if (standard_ == 0u) {
        line_len_ = 640u;
        const size_t half = 320u;
        const size_t short_p = 23u;
        const size_t broad_p = 273u;
        const uint16_t ln = line_num_;

        if (ln <= 1u) {
            render_sync_halves(line_len_, half, broad_p, broad_p);
        } else if (ln == 2u) {
            render_sync_halves(line_len_, half, broad_p, short_p);
        } else if (ln <= 4u) {
            render_sync_halves(line_len_, half, short_p, short_p);
        } else if (ln <= 21u) {
            render_normal_line(line_len_, false, 0u, 288u);
        } else if (ln <= 309u) {
            render_normal_line(line_len_, true, static_cast<uint16_t>(ln - 22u), 288u);
        } else if (ln <= 311u) {
            render_sync_halves(line_len_, half, short_p, short_p);
        } else if (ln == 312u) {
            render_sync_halves(line_len_, half, short_p, broad_p);
        } else if (ln <= 314u) {
            render_sync_halves(line_len_, half, broad_p, broad_p);
        } else if (ln <= 316u) {
            render_sync_halves(line_len_, half, short_p, short_p);
        } else if (ln == 317u) {
            render_sync_halves(line_len_, half, short_p, 0u);
        } else if (ln <= 334u) {
            render_normal_line(line_len_, false, 0u, 287u);
        } else if (ln <= 621u) {
            render_normal_line(line_len_, true, static_cast<uint16_t>(ln - 335u), 287u);
        } else if (ln == 622u) {
            render_sync_halves(line_len_, half, 47u, short_p);
        } else {
            render_sync_halves(line_len_, half, short_p, short_p);
        }

        pal_v_sign_ = static_cast<int8_t>(-pal_v_sign_);
        ++line_num_;
        if (line_num_ >= 625u) {
            line_num_ = 0u;
            ++frames_sent_;
            ++report_counter_;
            if (report_counter_ >= 25u) {
                report_counter_ = 0u;
                txprogress_msg_.progress = frames_sent_;
                txprogress_msg_.done = false;
                shared_memory.application_queue.push(txprogress_msg_);
            }
        }
    } else {
        ntsc_frac_ = static_cast<uint8_t>(ntsc_frac_ + 5u);
        if (ntsc_frac_ >= 9u) {
            ntsc_frac_ = static_cast<uint8_t>(ntsc_frac_ - 9u);
            line_len_ = 636u;
        } else {
            line_len_ = 635u;
        }
        const size_t half = 318u;
        const size_t short_p = 23u;
        const size_t broad_p = 271u;
        const uint16_t ln = line_num_;

        if (ln <= 2u) {
            render_sync_halves(line_len_, half, short_p, short_p);
        } else if (ln <= 5u) {
            render_sync_halves(line_len_, half, broad_p, broad_p);
        } else if (ln <= 8u) {
            render_sync_halves(line_len_, half, short_p, short_p);
        } else if (ln <= 19u) {
            render_normal_line(line_len_, false, 0u, 242u);
        } else if (ln <= 261u) {
            render_normal_line(line_len_, true, static_cast<uint16_t>(ln - 20u), 242u);
        } else if (ln == 262u) {
            render_sync_halves(line_len_, half, 47u, short_p);
        } else if (ln <= 264u) {
            render_sync_halves(line_len_, half, short_p, short_p);
        } else if (ln == 265u) {
            render_sync_halves(line_len_, half, short_p, broad_p);
        } else if (ln <= 267u) {
            render_sync_halves(line_len_, half, broad_p, broad_p);
        } else if (ln == 268u) {
            render_sync_halves(line_len_, half, broad_p, short_p);
        } else if (ln <= 270u) {
            render_sync_halves(line_len_, half, short_p, short_p);
        } else if (ln == 271u) {
            render_sync_halves(line_len_, half, short_p, 0u);
        } else if (ln <= 282u) {
            render_normal_line(line_len_, false, 0u, 242u);
        } else {
            render_normal_line(line_len_, true, static_cast<uint16_t>(ln - 283u), 242u);
        }

        ++line_num_;
        if (line_num_ >= 525u) {
            line_num_ = 0u;
            ++frames_sent_;
            ++report_counter_;
            if (report_counter_ >= 30u) {
                report_counter_ = 0u;
                txprogress_msg_.progress = frames_sent_;
                txprogress_msg_.done = false;
                shared_memory.application_queue.push(txprogress_msg_);
            }
        }
    }

    line_pos_ = 0u;
}

void TvTxProcessor::execute(const buffer_c8_t& buffer) {
    if (!tx_enabled_) {
        fast_zero_iq(buffer.p, buffer.count);
        return;
    }

    size_t written = 0u;
    while (written < buffer.count) {
        if (line_pos_ >= line_len_) {
            render_line();
        }
        const size_t avail = line_len_ - line_pos_;
        const size_t need = buffer.count - written;
        const size_t chunk = (avail < need) ? avail : need;
        fast_copy_iq(buffer.p + written, line_buf_ + line_pos_, chunk);
        line_pos_ += chunk;
        written += chunk;
    }
}

void TvTxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::TvTxConfigure) {
        const auto& cfg = *reinterpret_cast<const TvTxConfigureMessage*>(message);
        const bool std_changed = (cfg.standard != standard_);
        standard_ = (cfg.standard != 0u) ? 1u : 0u;
        color_mode_ = (cfg.color_mode != 0u) ? 1u : 0u;
        if (cfg.test_bars != 0u) {
            fill_color_bars();
        }
        const bool was_enabled = tx_enabled_;
        tx_enabled_ = cfg.tx_enable;
        if ((!was_enabled && tx_enabled_) || std_changed) {
            line_num_ = 0u;
            line_pos_ = line_len_;
            ntsc_frac_ = 0u;
            sc_phase_ = 0u;
            pal_v_sign_ = 1;
            if (!was_enabled && tx_enabled_) {
                frames_sent_ = 0u;
                report_counter_ = 0u;
            }
        }
    } else if (message->id == Message::ID::TvTxLine) {
        const auto& lm = *reinterpret_cast<const TvTxLineMessage*>(message);
        if (lm.row < kImgH) {
            const uint8_t* src_y = shared_memory.bb_data.data;
            uint8_t* dst_y = y_dac_buf_[lm.row];
            for (size_t x = 0u; x < kImgW; ++x) {
                dst_y[x] = y_to_dac(src_y[x]);
            }
            if (lm.has_uv != 0u) {
                const size_t cy = static_cast<size_t>(lm.row) >> 1;
                if (cy < kChromaH) {
                    std::memcpy(u_buf_[cy], shared_memory.bb_data.data + kImgW, kChromaW);
                    std::memcpy(v_buf_[cy], shared_memory.bb_data.data + kImgW + kChromaW, kChromaW);
                }
            }
        }
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<TvTxProcessor>()};
    event_dispatcher.run();
    return 0;
}

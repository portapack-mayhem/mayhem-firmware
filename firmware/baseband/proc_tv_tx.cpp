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

inline int8_t clamp_video(int32_t v) {
    if (v < 4) return 4;
    if (v > 114) return 114;
    return static_cast<int8_t>(v);
}

}

void* TvTxProcessor::operator new(size_t) {
    return tv_tx_storage;
}

void TvTxProcessor::operator delete(void*) noexcept {
}

TvTxProcessor::TvTxProcessor() {
    init_sin_lut();
    fill_color_bars();
    baseband_thread.start();
}

void TvTxProcessor::init_sin_lut() {
    for (size_t i = 0u; i < 256u; ++i) {
        const size_t q = i & 63u;
        const size_t quad = i >> 6;
        int8_t v = 0;
        if (quad == 0u) {
            v = kSinQuarter127[q];
        } else if (quad == 1u) {
            v = kSinQuarter127[64u - q];
        } else if (quad == 2u) {
            v = static_cast<int8_t>(-kSinQuarter127[q]);
        } else {
            v = static_cast<int8_t>(-kSinQuarter127[64u - q]);
        }
        sin_lut_[i] = v;
    }
    for (size_t i = 0u; i < 64u; ++i) {
        sin_lut_[256u + i] = sin_lut_[i];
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
        const int32_t u = (30 * (bl - y)) >> 8;
        const int32_t v = (53 * (r - y)) >> 8;
        y_bar[b] = static_cast<uint8_t>(y);
        u_bar[b] = static_cast<int8_t>(u);
        v_bar[b] = static_cast<int8_t>(v);
    }

    for (size_t row = 0u; row < kImgH; ++row) {
        for (size_t x = 0u; x < kImgW; ++x) {
            const size_t b = x / 21u;
            y_buf_[row][x] = y_bar[(b < 8u) ? b : 7u];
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
    complex8_t* p = line_buf_ + start;
    const complex8_t s{level, 0};
    for (size_t i = 0u; i < count; ++i) {
        p[i] = s;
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
    const size_t burst_start = is_pal ? 56u : 53u;
    const size_t burst_end = 78u;
    const size_t active_start = is_pal ? 113u : 105u;
    const size_t active_len = kImgW * 3u;
    const size_t active_end = active_start + active_len;

    fill_iq(0u, hsync_len, kSyncLevel);
    fill_iq(hsync_len, burst_start - hsync_len, kBlankLevel);

    uint32_t phi = sc_phase_ + sc_step * static_cast<uint32_t>(burst_start);

    if (color_mode_ != 0u) {
        const uint8_t burst_off = is_pal ? ((pal_v_sign_ > 0) ? 96u : 160u) : 128u;
        for (size_t i = burst_start; i < burst_end; ++i) {
            const uint8_t idx = static_cast<uint8_t>((phi >> 24) + burst_off);
            const int32_t b = (static_cast<int32_t>(kBurstAmp) * sin_lut_[idx]) >> 7;
            line_buf_[i] = {static_cast<int8_t>(kBlankLevel - b), 0};
            phi += sc_step;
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

    const int32_t black_lvl = is_pal ? kPalBlack : kNtscBlack;
    const int32_t luma_scale = is_pal ? 60 : 56;

    fill_iq(burst_end, active_start - burst_end, static_cast<int8_t>(black_lvl));
    phi += sc_step * static_cast<uint32_t>(active_start - burst_end);

    uint32_t img_y = (static_cast<uint32_t>(active_idx) * static_cast<uint32_t>(kImgH)) / static_cast<uint32_t>(active_total);
    if (img_y >= kImgH) {
        img_y = kImgH - 1u;
    }
    const uint8_t* const y_row = y_buf_[img_y];
    complex8_t* dst = line_buf_ + active_start;

    if (color_mode_ != 0u) {
        const size_t cy = img_y >> 1;
        const int8_t* const u_row = u_buf_[cy];
        const int8_t* const v_row = v_buf_[cy];
        const int8_t* const sin_t = sin_lut_;
        const int8_t* const cos_t = sin_lut_ + 64u;
        const bool neg_v = is_pal && (pal_v_sign_ < 0);

        for (size_t cx = 0u; cx < kChromaW; ++cx) {
            const int32_t u = u_row[cx];
            const int32_t v = neg_v ? -static_cast<int32_t>(v_row[cx]) : static_cast<int32_t>(v_row[cx]);
            const int32_t y0 = black_lvl - ((static_cast<int32_t>(y_row[cx * 2u]) * luma_scale) >> 8);
            const int32_t y1 = black_lvl - ((static_cast<int32_t>(y_row[cx * 2u + 1u]) * luma_scale) >> 8);

            for (size_t k = 0u; k < 3u; ++k) {
                const uint8_t idx = static_cast<uint8_t>(phi >> 24);
                const int32_t c = (u * sin_t[idx] + v * cos_t[idx]) >> 7;
                *dst++ = {clamp_video(y0 - c), 0};
                phi += sc_step;
            }
            for (size_t k = 0u; k < 3u; ++k) {
                const uint8_t idx = static_cast<uint8_t>(phi >> 24);
                const int32_t c = (u * sin_t[idx] + v * cos_t[idx]) >> 7;
                *dst++ = {clamp_video(y1 - c), 0};
                phi += sc_step;
            }
        }
    } else {
        for (size_t x = 0u; x < kImgW; ++x) {
            const int8_t yv = static_cast<int8_t>(black_lvl - ((static_cast<int32_t>(y_row[x]) * luma_scale) >> 8));
            const complex8_t s{yv, 0};
            *dst++ = s;
            *dst++ = s;
            *dst++ = s;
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
        std::memset(static_cast<void*>(buffer.p), 0, buffer.count * sizeof(complex8_t));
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
        std::memcpy(static_cast<void*>(buffer.p + written),
                    static_cast<const void*>(line_buf_ + line_pos_),
                    chunk * sizeof(complex8_t));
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
            std::memcpy(y_buf_[lm.row], shared_memory.bb_data.data, kImgW);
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

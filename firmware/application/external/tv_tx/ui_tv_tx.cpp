#include "ui_tv_tx.hpp"

#include <cstring>

#include "bmp.hpp"
#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_shared_memory.hpp"
#include "spi_image.hpp"
#include "ui_fileman.hpp"

using namespace portapack;

namespace ui::external_app::tv_tx {

namespace {

constexpr char kStdLabels[2][5] = {"PAL", "NTSC"};
constexpr char kBandLabels[2][4] = {"UHF", "VHF"};
constexpr char kAmpLabels[2][4] = {"OFF", "ON"};
constexpr char kColLabels[2][4] = {"B&W", "ON"};

constexpr uint8_t kEbuRgb[8][3] = {
    {191u, 191u, 191u},
    {191u, 191u, 0u},
    {0u, 191u, 191u},
    {0u, 191u, 0u},
    {191u, 0u, 191u},
    {191u, 0u, 0u},
    {0u, 0u, 191u},
    {0u, 0u, 0u}};

struct BmpInfo {
    uint32_t width{0u};
    uint32_t height{0u};
    uint32_t data_offset{0u};
    uint32_t row_stride{0u};
    uint16_t bpp{0u};
    uint8_t bpp_bytes{0u};
    bool is_rgb565{false};
    bool bottom_up{true};
};

[[gnu::noinline]] void set_text_cstr(Text& w, const char* s) {
    w.set(s);
}

[[gnu::noinline]] void set_btn_cstr(Button& w, const char* s) {
    w.set_text(s);
}

char* put_str(char* p, const char* s) {
    while (*s != '\0') {
        *p++ = *s++;
    }
    *p = '\0';
    return p;
}

char* put_uint(char* p, uint32_t v, size_t width = 0u, char pad = ' ') {
    char tmp[12];
    size_t n = 0u;
    do {
        tmp[n++] = static_cast<char>('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u);
    while (n < width) {
        *p++ = pad;
        --width;
    }
    while (n > 0u) {
        *p++ = tmp[--n];
    }
    *p = '\0';
    return p;
}

uint32_t channel_freq_hz(uint8_t std_idx, uint8_t band_idx, int32_t ch) {
    if (std_idx == 0u) {
        if (band_idx == 1u) {
            if (ch <= 4) {
                if (ch < 2) ch = 2;
                return static_cast<uint32_t>(48250000 + (ch - 2) * 7000000);
            }
            if (ch > 12) ch = 12;
            return static_cast<uint32_t>(175250000 + (ch - 5) * 7000000);
        }
        if (ch < 21) ch = 21;
        if (ch > 69) ch = 69;
        return static_cast<uint32_t>(471250000 + (ch - 21) * 8000000);
    }

    if (band_idx == 1u) {
        if (ch <= 4) {
            if (ch < 2) ch = 2;
            return static_cast<uint32_t>(55250000 + (ch - 2) * 6000000);
        }
        if (ch <= 6) {
            return static_cast<uint32_t>(77250000 + (ch - 5) * 6000000);
        }
        if (ch > 13) ch = 13;
        return static_cast<uint32_t>(175250000 + (ch - 7) * 6000000);
    }
    if (ch < 14) ch = 14;
    if (ch > 69) ch = 69;
    return static_cast<uint32_t>(471250000 + (ch - 14) * 6000000);
}

bool parse_bmp_header(File& f, BmpInfo& out) {
    bmp_header_t hdr{};
    f.seek(0);
    auto r = f.read(&hdr, sizeof(hdr));
    if (r.is_error() || r.value() != sizeof(hdr)) {
        return false;
    }
    if (hdr.signature != 0x4D42u || hdr.planes != 1u) {
        return false;
    }
    if (hdr.compression != 0u && hdr.compression != 3u) {
        return false;
    }
    if (hdr.width == 0u || hdr.height == 0) {
        return false;
    }

    out.width = hdr.width;
    out.bottom_up = (hdr.height > 0);
    out.height = out.bottom_up ? static_cast<uint32_t>(hdr.height) : static_cast<uint32_t>(-hdr.height);
    out.data_offset = hdr.image_data;
    out.bpp = hdr.bpp;
    out.is_rgb565 = false;

    if (hdr.bpp == 24u) {
        out.bpp_bytes = 3u;
    } else if (hdr.bpp == 32u) {
        out.bpp_bytes = 4u;
    } else if (hdr.bpp == 16u) {
        out.bpp_bytes = 2u;
        if (hdr.compression == 3u) {
            uint32_t masks[3]{};
            f.seek(sizeof(hdr));
            auto mr = f.read(masks, sizeof(masks));
            if (!mr.is_error() && mr.value() == sizeof(masks) && masks[1] == 0x07E0u) {
                out.is_rgb565 = true;
            }
        }
    } else {
        return false;
    }

    out.row_stride = (out.width * out.bpp_bytes + 3u) & ~3u;
    return true;
}

void decode_pixel_rgb(const uint8_t* p, const BmpInfo& info, uint8_t& r, uint8_t& g, uint8_t& b) {
    if (info.bpp_bytes >= 3u) {
        b = p[0];
        g = p[1];
        r = p[2];
    } else {
        const uint16_t v = static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
        if (info.is_rgb565) {
            const uint8_t r5 = static_cast<uint8_t>((v >> 11) & 0x1Fu);
            const uint8_t g6 = static_cast<uint8_t>((v >> 5) & 0x3Fu);
            const uint8_t b5 = static_cast<uint8_t>(v & 0x1Fu);
            r = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
            g = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
            b = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
        } else {
            const uint8_t r5 = static_cast<uint8_t>((v >> 10) & 0x1Fu);
            const uint8_t g5 = static_cast<uint8_t>((v >> 5) & 0x1Fu);
            const uint8_t b5 = static_cast<uint8_t>(v & 0x1Fu);
            r = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
            g = static_cast<uint8_t>((g5 << 3) | (g5 >> 2));
            b = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
        }
    }
}

struct BmpRowReader {
    File& file;
    const BmpInfo& info;
    uint32_t row_off{0u};
    uint32_t chunk_start{0xFFFFFFFFu};
    uint32_t chunk_len{0u};
    uint8_t chunk[64]{};

    bool read_pixel(uint32_t sx, uint8_t& r, uint8_t& g, uint8_t& b) {
        const uint32_t byte_off = sx * info.bpp_bytes;
        if (chunk_start == 0xFFFFFFFFu || byte_off < chunk_start ||
            (byte_off + info.bpp_bytes) > (chunk_start + chunk_len)) {
            chunk_start = byte_off;
            const uint32_t remain = (info.row_stride > byte_off) ? (info.row_stride - byte_off) : 0u;
            const uint32_t to_read = (remain < sizeof(chunk)) ? remain : sizeof(chunk);
            if (to_read < info.bpp_bytes) {
                return false;
            }
            file.seek(row_off + chunk_start);
            auto rd = file.read(chunk, to_read);
            if (rd.is_error() || rd.value() < info.bpp_bytes) {
                return false;
            }
            chunk_len = static_cast<uint32_t>(rd.value());
        }
        decode_pixel_rgb(chunk + (byte_off - chunk_start), info, r, g, b);
        return true;
    }
};

}  // namespace

void TvPreviewWidget::set_source(const std::filesystem::path* path, bool use_bars, bool color_mode) {
    bmp_path_ = path;
    use_bars_ = use_bars;
    color_mode_ = color_mode;
    set_dirty();
}

void TvPreviewWidget::paint(Painter& painter) {
    const Rect r = screen_rect();
    painter.fill_rectangle(r, Color::black());
    painter.draw_rectangle(r, Color::dark_grey());

    const Dim avail_w = (r.width() > 4) ? static_cast<Dim>(r.width() - 4) : 0;
    const Dim avail_h = (r.height() > 4) ? static_cast<Dim>(r.height() - 4) : 0;
    if (avail_w < 16 || avail_h < 12) {
        return;
    }

    Dim pw = static_cast<Dim>((static_cast<int32_t>(avail_h) * 4) / 3);
    Dim ph = avail_h;
    if (pw > avail_w) {
        pw = avail_w;
        ph = static_cast<Dim>((static_cast<int32_t>(pw) * 3) / 4);
    }
    if (pw > 168) {
        pw = 168;
        ph = 126;
        if (ph > avail_h) {
            ph = avail_h;
            pw = static_cast<Dim>((static_cast<int32_t>(ph) * 4) / 3);
        }
    }

    const Coord ox = static_cast<Coord>(r.left() + (r.width() - pw) / 2);
    const Coord oy = static_cast<Coord>(r.top() + (r.height() - ph) / 2);

    if (use_bars_ || bmp_path_ == nullptr || bmp_path_->empty()) {
        for (size_t b = 0u; b < 8u; ++b) {
            const Coord x0 = static_cast<Coord>(ox + (static_cast<int32_t>(b) * pw) / 8);
            const Coord x1 = static_cast<Coord>(ox + (static_cast<int32_t>(b + 1u) * pw) / 8);
            uint8_t cr = kEbuRgb[b][0];
            uint8_t cg = kEbuRgb[b][1];
            uint8_t cb = kEbuRgb[b][2];
            if (!color_mode_) {
                const uint8_t y = static_cast<uint8_t>((77u * cr + 150u * cg + 29u * cb) >> 8);
                cr = y;
                cg = y;
                cb = y;
            }
            painter.fill_rectangle({x0, oy, static_cast<Dim>(x1 - x0), ph}, Color(cr, cg, cb));
        }
        return;
    }

    File f;
    auto err = f.open(*bmp_path_);
    if (err.is_valid()) {
        painter.draw_string({ox + 4, oy + ph / 2 - 8}, *Theme::getInstance()->fg_red, "BMP open error");
        return;
    }

    BmpInfo info{};
    if (!parse_bmp_header(f, info)) {
        painter.draw_string({ox + 4, oy + ph / 2 - 8}, *Theme::getInstance()->fg_red, "Unsupported BMP");
        return;
    }

    ui::Color line_px[168];

    for (Dim ty = 0; ty < ph; ++ty) {
        const uint32_t sy = static_cast<uint32_t>((static_cast<uint32_t>(ty) * info.height) / static_cast<uint32_t>(ph));
        const uint32_t file_row = info.bottom_up ? (info.height - 1u - sy) : sy;
        BmpRowReader reader{f, info, info.data_offset + file_row * info.row_stride};
        bool ok = true;
        for (Dim tx = 0; tx < pw; ++tx) {
            const uint32_t sx = static_cast<uint32_t>((static_cast<uint32_t>(tx) * info.width) / static_cast<uint32_t>(pw));
            uint8_t cr = 0u;
            uint8_t cg = 0u;
            uint8_t cb = 0u;
            if (!reader.read_pixel(sx, cr, cg, cb)) {
                ok = false;
                break;
            }
            if (color_mode_) {
                line_px[tx] = Color(cr, cg, cb);
            } else {
                const uint8_t y = static_cast<uint8_t>((77u * cr + 150u * cg + 29u * cb) >> 8);
                line_px[tx] = Color(y, y, y);
            }
        }
        if (!ok) {
            break;
        }
        portapack::display.render_line({ox, static_cast<Coord>(oy + ty)}, static_cast<uint16_t>(pw), line_px);
    }
}

TvTxView::TvTxView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &lbl_std,
        &field_std,
        &lbl_gain,
        &field_tx_gain,
        &lbl_amp,
        &field_rf_amp,
        &lbl_band,
        &field_band,
        &lbl_ch,
        &field_ch,
        &lbl_col,
        &field_color,
        &lbl_freq,
        &field_freq,
        &text_ch_info,
        &button_load,
        &button_bars,
        &text_source,
        &preview,
        &text_status,
        &button_tx,
    });

    lbl_std.set_style(Theme::getInstance()->fg_cyan);
    lbl_gain.set_style(Theme::getInstance()->fg_light);
    lbl_amp.set_style(Theme::getInstance()->fg_light);
    lbl_band.set_style(Theme::getInstance()->fg_cyan);
    lbl_ch.set_style(Theme::getInstance()->fg_yellow);
    lbl_col.set_style(Theme::getInstance()->fg_light);
    lbl_freq.set_style(Theme::getInstance()->fg_light);
    text_ch_info.set_style(Theme::getInstance()->fg_medium);
    text_source.set_style(Theme::getInstance()->fg_yellow);
    text_status.set_style(Theme::getInstance()->fg_light);
    button_tx.set_style(Theme::getInstance()->fg_green);

    populate_options();

    if (std_idx_ > 1u) std_idx_ = 0u;
    if (band_idx_ > 1u) band_idx_ = 0u;
    if (color_idx_ > 1u) color_idx_ = 1u;

    if (!settings_.loaded()) {
        transmitter_model.set_tx_gain(35);
    }

    syncing_ = true;
    field_std.set_selected_index(std_idx_, false);
    field_band.set_selected_index(band_idx_, false);
    field_color.set_selected_index(color_idx_, false);
    field_tx_gain.set_value(transmitter_model.tx_gain());
    field_rf_amp.set_selected_index(transmitter_model.rf_amp() ? 1u : 0u, false);
    field_freq.set_step(250000);
    apply_channel_range(!settings_.loaded());
    sync_freq_from_channel();
    syncing_ = false;

    field_std.on_change = [this](size_t idx, OptionsField::value_t) {
        if (syncing_) return;
        std_idx_ = static_cast<uint8_t>(idx);
        syncing_ = true;
        apply_channel_range(true);
        sync_freq_from_channel();
        syncing_ = false;
        if (transmitting_) {
            send_tx_config(true, false);
        }
        refresh_ui();
    };

    field_band.on_change = [this](size_t idx, OptionsField::value_t) {
        if (syncing_) return;
        band_idx_ = static_cast<uint8_t>(idx);
        syncing_ = true;
        apply_channel_range(true);
        sync_freq_from_channel();
        syncing_ = false;
        refresh_ui();
    };

    field_ch.on_change = [this](int32_t v) {
        if (syncing_) return;
        ch_num_ = v;
        syncing_ = true;
        sync_freq_from_channel();
        syncing_ = false;
        refresh_ui();
    };

    field_freq.on_change = [this](rf::Frequency f) {
        if (syncing_) return;
        cur_freq_ = f;
        custom_freq_ = true;
        transmitter_model.set_target_frequency(cur_freq_);
        refresh_ui();
    };

    field_freq.on_edit = [this]() {
        auto new_view = nav_.push<FrequencyKeypadView>(cur_freq_);
        new_view->on_changed = [this](rf::Frequency f) {
            cur_freq_ = f;
            custom_freq_ = true;
            syncing_ = true;
            field_freq.set_value(cur_freq_);
            syncing_ = false;
            transmitter_model.set_target_frequency(cur_freq_);
            refresh_ui();
        };
    };

    field_color.on_change = [this](size_t idx, OptionsField::value_t) {
        if (syncing_) return;
        color_idx_ = static_cast<uint8_t>(idx);
        preview.set_source(&bmp_path_, use_bars_, color_idx_ != 0u);
        if (transmitting_) {
            send_tx_config(true, false);
        }
        refresh_ui();
    };

    field_tx_gain.on_change = [](int32_t v) {
        transmitter_model.set_tx_gain(static_cast<uint8_t>(v));
    };

    field_rf_amp.on_change = [](size_t, OptionsField::value_t v) {
        transmitter_model.set_rf_amp(v != 0);
    };

    button_load.on_select = [this](Button&) {
        auto open_view = nav_.push<FileLoadView>(".BMP");
        open_view->on_changed = [this](std::filesystem::path new_path) {
            if (inspect_bmp(new_path)) {
                bmp_path_ = new_path;
                use_bars_ = false;
                preview.set_source(&bmp_path_, false, color_idx_ != 0u);
                if (transmitting_) {
                    upload_bmp_to_m4();
                    send_tx_config(true, false);
                }
            }
            refresh_ui();
        };
    };

    button_bars.on_select = [this](Button&) {
        use_bars_ = true;
        preview.set_source(&bmp_path_, true, color_idx_ != 0u);
        if (transmitting_) {
            send_tx_config(true, true);
        }
        refresh_ui();
    };

    button_tx.on_select = [this](Button&) {
        if (transmitting_) {
            stop_tx();
        } else {
            start_tx();
        }
    };

    preview.set_source(&bmp_path_, true, color_idx_ != 0u);
    refresh_ui();
}

TvTxView::~TvTxView() {
    stop_tx();
}

void TvTxView::focus() {
    button_tx.focus();
}

void TvTxView::populate_options() {
    auto& s_opts = field_std.options();
    s_opts.reserve(2u);
    for (size_t i = 0u; i < 2u; ++i) {
        s_opts.emplace_back(kStdLabels[i], static_cast<OptionsField::value_t>(i));
    }

    auto& b_opts = field_band.options();
    b_opts.reserve(2u);
    for (size_t i = 0u; i < 2u; ++i) {
        b_opts.emplace_back(kBandLabels[i], static_cast<OptionsField::value_t>(i));
    }

    auto& a_opts = field_rf_amp.options();
    a_opts.reserve(2u);
    for (size_t i = 0u; i < 2u; ++i) {
        a_opts.emplace_back(kAmpLabels[i], static_cast<OptionsField::value_t>(i));
    }

    auto& c_opts = field_color.options();
    c_opts.reserve(2u);
    for (size_t i = 0u; i < 2u; ++i) {
        c_opts.emplace_back(kColLabels[i], static_cast<OptionsField::value_t>(i));
    }
}

void TvTxView::apply_channel_range(bool reset_default) {
    int32_t mn = 21;
    int32_t mx = 69;
    int32_t def = 36;
    if (std_idx_ == 0u) {
        if (band_idx_ == 1u) {
            mn = 2;
            mx = 12;
            def = 5;
        } else {
            mn = 21;
            mx = 69;
            def = 36;
        }
    } else {
        if (band_idx_ == 1u) {
            mn = 2;
            mx = 13;
            def = 3;
        } else {
            mn = 14;
            mx = 69;
            def = 14;
        }
    }
    field_ch.set_range(mn, mx);
    if (reset_default || ch_num_ < mn || ch_num_ > mx) {
        ch_num_ = def;
    }
    field_ch.set_value(ch_num_);
}

void TvTxView::sync_freq_from_channel() {
    cur_freq_ = static_cast<rf::Frequency>(channel_freq_hz(std_idx_, band_idx_, ch_num_));
    custom_freq_ = false;
    field_freq.set_value(cur_freq_);
    transmitter_model.set_target_frequency(cur_freq_);
}

bool TvTxView::inspect_bmp(const std::filesystem::path& path) {
    File f;
    auto err = f.open(path);
    if (err.is_valid()) {
        return false;
    }
    BmpInfo info{};
    if (!parse_bmp_header(f, info)) {
        return false;
    }
    bmp_w_ = info.width;
    bmp_h_ = info.height;
    bmp_bpp_ = info.bpp;
    return true;
}

void TvTxView::send_baseband_msg(const Message& msg) {
    shared_memory.baseband_message = &msg;
    lpc43xx::creg::m0apptxevent::assert_event();
#ifdef PRALINE
    auto count = 200000000u;
#else
    auto count = UINT32_MAX;
#endif
    while (shared_memory.baseband_message && --count) {
    }
}

bool TvTxView::upload_bmp_to_m4() {
    if (bmp_path_.empty()) {
        return false;
    }
    File f;
    auto err = f.open(bmp_path_);
    if (err.is_valid()) {
        return false;
    }
    BmpInfo info{};
    if (!parse_bmp_header(f, info)) {
        return false;
    }

    uint8_t* const y_dst = shared_memory.bb_data.data;
    int8_t* const u_dst = reinterpret_cast<int8_t*>(shared_memory.bb_data.data + kImgW);
    int8_t* const v_dst = reinterpret_cast<int8_t*>(shared_memory.bb_data.data + kImgW + kChromaW);

    for (size_t ty = 0u; ty < kImgH; ++ty) {
        const uint32_t sy = static_cast<uint32_t>((ty * info.height) / kImgH);
        const uint32_t file_row = info.bottom_up ? (info.height - 1u - sy) : sy;
        BmpRowReader reader{f, info, info.data_offset + file_row * info.row_stride};
        const bool send_uv = ((ty & 1u) == 0u);

        for (size_t cx = 0u; cx < kChromaW; ++cx) {
            const size_t x0 = cx * 2u;
            const size_t x1 = x0 + 1u;
            uint8_t r0 = 0u;
            uint8_t g0 = 0u;
            uint8_t b0 = 0u;
            uint8_t r1 = 0u;
            uint8_t g1 = 0u;
            uint8_t b1 = 0u;
            const uint32_t sx0 = static_cast<uint32_t>((x0 * info.width) / kImgW);
            const uint32_t sx1 = static_cast<uint32_t>((x1 * info.width) / kImgW);
            if (!reader.read_pixel(sx0, r0, g0, b0) || !reader.read_pixel(sx1, r1, g1, b1)) {
                return false;
            }
            const int32_t y0 = (77 * static_cast<int32_t>(r0) + 150 * static_cast<int32_t>(g0) + 29 * static_cast<int32_t>(b0)) >> 8;
            const int32_t y1 = (77 * static_cast<int32_t>(r1) + 150 * static_cast<int32_t>(g1) + 29 * static_cast<int32_t>(b1)) >> 8;
            y_dst[x0] = static_cast<uint8_t>(y0);
            y_dst[x1] = static_cast<uint8_t>(y1);
            if (send_uv) {
                const int32_t r_avg = (static_cast<int32_t>(r0) + static_cast<int32_t>(r1)) >> 1;
                const int32_t b_avg = (static_cast<int32_t>(b0) + static_cast<int32_t>(b1)) >> 1;
                const int32_t y_avg = (y0 + y1) >> 1;
                u_dst[cx] = static_cast<int8_t>((26 * (b_avg - y_avg)) >> 8);
                v_dst[cx] = static_cast<int8_t>((46 * (r_avg - y_avg)) >> 8);
            }
        }

        TvTxLineMessage lm{};
        lm.row = static_cast<uint8_t>(ty);
        lm.has_uv = send_uv ? 1u : 0u;
        send_baseband_msg(lm);
    }
    return true;
}

void TvTxView::send_tx_config(bool enable, bool load_bars) {
    TvTxConfigureMessage msg{};
    msg.standard = std_idx_;
    msg.color_mode = color_idx_;
    msg.test_bars = load_bars ? 1u : 0u;
    msg.tx_enable = enable;
    send_baseband_msg(msg);
}

void TvTxView::start_tx() {
    frames_sent_ = 0u;
    transmitting_ = true;

    baseband::run_image(portapack::spi_flash::image_tag_tv_tx);
    transmitter_model.set_sampling_rate(kTvFs);
    transmitter_model.set_baseband_bandwidth(kTvBw);
    transmitter_model.set_target_frequency(cur_freq_);

    bool load_bars = use_bars_;
    if (!use_bars_) {
        if (!upload_bmp_to_m4()) {
            load_bars = true;
            use_bars_ = true;
            preview.set_source(&bmp_path_, true, color_idx_ != 0u);
        }
    }

    transmitter_model.enable();
    send_tx_config(true, load_bars);

    set_btn_cstr(button_tx, "STOP");
    button_tx.set_style(Theme::getInstance()->fg_red);
    refresh_ui();
}

void TvTxView::stop_tx() {
    if (!transmitting_) {
        return;
    }
    transmitting_ = false;
    send_tx_config(false, false);
    transmitter_model.disable();
    baseband::shutdown();

    set_btn_cstr(button_tx, "START");
    button_tx.set_style(Theme::getInstance()->fg_green);
    refresh_ui();
}

void TvTxView::on_tx_progress(const TXProgressMessage* msg) {
    if (!transmitting_) {
        return;
    }
    frames_sent_ = msg->progress;
    refresh_status();
}

void TvTxView::refresh_status() {
    char buf[40];
    if (transmitting_) {
        char* p = put_str(buf, "TX ");
        p = put_str(p, kStdLabels[std_idx_]);
        if (!custom_freq_) {
            p = put_str(p, " Ch");
            p = put_uint(p, static_cast<uint32_t>(ch_num_));
        }
        p = put_str(p, " Frm:");
        put_uint(p, frames_sent_);
        text_status.set_style(Theme::getInstance()->fg_red);
    } else {
        char* p = put_str(buf, "IDLE ");
        p = put_str(p, kStdLabels[std_idx_]);
        p = put_str(p, " ");
        p = put_str(p, (color_idx_ != 0u) ? "Color" : "B&W");
        put_str(p, " 10MSPS");
        text_status.set_style(Theme::getInstance()->fg_light);
    }
    set_text_cstr(text_status, buf);
}

void TvTxView::refresh_ui() {
    char buf[40];
    if (custom_freq_) {
        put_str(buf, "Custom");
    } else if (std_idx_ == 0u) {
        char* p = put_str(buf, (band_idx_ == 1u) ? "PAL-B E" : "PAL-G C");
        put_uint(p, static_cast<uint32_t>(ch_num_));
    } else {
        char* p = put_str(buf, "NTSC C");
        put_uint(p, static_cast<uint32_t>(ch_num_));
    }
    set_text_cstr(text_ch_info, buf);

    if (use_bars_) {
        set_text_cstr(text_source, "Src: EBU 75% Color Bars");
    } else {
        const std::string fn = bmp_path_.filename().string();
        char* p = put_str(buf, "BMP: ");
        size_t n = fn.size();
        if (n > 14u) n = 14u;
        for (size_t i = 0u; i < n; ++i) {
            *p++ = fn[i];
        }
        *p++ = ' ';
        p = put_uint(p, bmp_w_);
        *p++ = 'x';
        put_uint(p, bmp_h_);
        set_text_cstr(text_source, buf);
    }

    refresh_status();
}

}  // namespace ui::external_app::tv_tx

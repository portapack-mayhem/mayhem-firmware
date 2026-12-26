/*
 * Copyright (C) 2026 Villu Sepman
 *
 * This file is part of PortaPack.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; see the file COPYING.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street,
 * Boston, MA 02110-1301, USA.
 */

#include "ui_fpv_rx.hpp"

#include "fpv_ram_code.hpp"

#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_shared_memory.hpp"
#include "spi_image.hpp"
#include "string_format.hpp"

using namespace portapack;

namespace ui::external_app::fpv_rx {

namespace {

/* The 40 analog channels of the 5.8 GHz band, in MHz. */
constexpr char band_letters[] = {'A', 'B', 'E', 'F', 'R'};
constexpr uint16_t channel_mhz[5][8] = {
    /* A */ {5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725},
    /* B */ {5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866},
    /* E */ {5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945},
    /* F */ {5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880},
    /* R */ {5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917},
};

}  // namespace

void Picture::paint(Painter& painter) {
    painter.fill_rectangle(screen_rect(), Theme::getInstance()->bg_darkest->background);
}

bool Picture::on_touch(const TouchEvent event) {
    if (event.type == TouchEvent::Type::End && on_tap) on_tap();
    return true;
}

FullPicture::FullPicture(NavigationView& nav, std::function<void()> on_turn, std::function<void()> on_close)
    : nav_{nav}, on_turn_{std::move(on_turn)}, on_close_{std::move(on_close)} {
    set_focusable(true);
}

FullPicture::~FullPicture() {
    if (on_close_) on_close_();
}

void FullPicture::paint(Painter& painter) {
    painter.fill_rectangle(screen_rect(), ui::Color::black());
}

/* Nothing of this view is touched after pop(): it is gone by then. */
bool FullPicture::on_touch(const TouchEvent event) {
    if (event.type == TouchEvent::Type::End) nav_.pop();
    return true;
}

bool FullPicture::on_key(const KeyEvent key) {
    if (key == KeyEvent::Select) {
        nav_.pop();
        return true;
    }
    if (key == KeyEvent::Back || key == KeyEvent::Dfu) return false;
    if (on_turn_) on_turn_();
    set_dirty();
    return true;
}

bool FullPicture::on_encoder(const EncoderEvent) {
    if (on_turn_) on_turn_();
    set_dirty();
    return true;
}

FpvRxView::FpvRxView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_fpv_rx);

    add_children({
        &field_channel,
        &field_frequency,
        &field_rf_amp,
        &field_lna,
        &field_vga,
        &rssi,
        &text_status,
        &field_colour,
        &field_polarity,
        &picture,
        &text_load,
        &button_scan,
        &button_full,
        &labels_auto,
        &field_afc,
        &field_agc,
        &text_fine,
    });

    for (size_t v = 0; v < grey_.size(); v++) {
        const auto g = static_cast<uint8_t>(v);
        grey_[v] = ui::Color(g, g, g);
    }

    OptionsField::options_t channels;
    channels.reserve(41);
    channels.emplace_back("--", 0);
    for (size_t band = 0; band < 5; band++) {
        for (size_t ch = 0; ch < 8; ch++) {
            const char name[3] = {band_letters[band], static_cast<char>('1' + ch), 0};
            channels.emplace_back(name, channel_mhz[band][ch]);
        }
    }
    field_channel.set_options(std::move(channels));

    /* The frequency of last time; on the first start the commonest channel. */
    {
        const rf::Frequency saved = static_cast<rf::Frequency>(frequency_);
        field_frequency.set_value(saved >= kLowestFrequency ? saved : kDefaultFrequency);
    }
    sync_channel_to_frequency();
    field_channel.on_change = [this](size_t, OptionsField::value_t mhz) {
        cancel_scan();
        on_channel_changed(mhz);
    };

    field_frequency.set_step(1000000);
    field_frequency.updated = [this](rf::Frequency) {
        cancel_scan();
        tune_.reset();
        sync_channel_to_frequency();
    };

    ram_code_make();

    field_afc.set_by_value(afc_ ? 1 : 0);
    field_afc.on_change = [this](size_t, OptionsField::value_t v) {
        afc_ = v ? 1 : 0;
        tune_.reset();
        if (scan_ == Scan::Off) tune_fine();
    };
    field_agc.set_by_value(agc_ ? 1 : 0);
    field_agc.on_change = [this](size_t, OptionsField::value_t v) {
        agc_ = v ? 1 : 0;
        gain_.reset();
    };

    button_scan.on_select = [this](Button&) {
        start_scan();
    };

    button_full.on_select = [this](Button&) {
        open_full();
    };
    picture.on_tap = [this]() {
        open_full();
    };

    fpv::cell_runs(false, FpvRxRows::small_width, runs_small_);
    fpv::cell_runs(true, FpvRxRows::wide_width, runs_wide_);
    field_colour.set_by_value(colour_ ? 1 : 0);
    if (colour_) palette_make();
    field_colour.on_change = [this](size_t, OptionsField::value_t v) {
        set_colour(v != 0);
    };

    field_polarity.set_by_value(polarity_ <= 2 ? polarity_ : 0);
    field_polarity.on_change = [this](size_t, OptionsField::value_t v) {
        polarity_ = static_cast<uint8_t>(v);
        send_config();
    };

    receiver_model.set_sampling_rate(kSamplingRate);
    receiver_model.set_baseband_bandwidth(kBandwidth);
    receiver_model.set_modulation(ReceiverModel::Mode::SpectrumAnalysis);
    receiver_model.enable();

    send_config();
    status_since_ = chTimeNow();

    /* Find the transmitter without being asked. */
    start_scan();
}

FpvRxView::~FpvRxView() {
    frequency_ = static_cast<uint64_t>(field_frequency.value());
    receiver_model.disable();
    baseband::shutdown();
}

void FpvRxView::focus() {
    field_channel.focus();
}

/* The channel field follows the frequency: its name where the frequency is a
 * channel's, "--" anywhere else. */
void FpvRxView::sync_channel_to_frequency() {
    const auto mhz = static_cast<int32_t>(field_frequency.value() / 1000000);
    const bool exact = (field_frequency.value() % 1000000) == 0;
    size_t index = 0;
    if (exact) {
        for (size_t band = 0; band < 5 && !index; band++) {
            for (size_t ch = 0; ch < 8; ch++) {
                if (channel_mhz[band][ch] == mhz) {
                    index = 1 + band * 8 + ch;
                    break;
                }
            }
        }
    }
    if (field_channel.selected_index() != index) {
        field_channel.set_selected_index(index, false);
    }
}

void FpvRxView::on_channel_changed(const int32_t mhz) {
    if (mhz == 0) return;
    field_frequency.set_value(static_cast<rf::Frequency>(mhz) * 1000000);
}

/* The picture by itself, filling the screen. This view stays underneath and
 * goes on drawing: into that one while it is there. */
void FpvRxView::open_full() {
    if (scan_ != Scan::Off || full_) return;
    full_ = nav_.push<FullPicture>(
        [this]() {
            turned_ = turned_ ? 0 : 1;
            send_config();
        },
        [this]() {
            full_ = nullptr;
            send_config();
        });
    send_config();
}

/* The tables are made before the M4 is told, and given back after: a row
 * that arrives with colour while there are none is drawn grey. */
void FpvRxView::set_colour(const bool on) {
    colour_ = on ? 1 : 0;
    if (on && !palette_) palette_make();
    send_config();
    if (!on) palette_.reset();
}

void FpvRxView::send_config() {
    const uint8_t layout = full_ ? (turned_ ? 2 : 1) : 0;
    const FpvRxConfigureMessage message{polarity_, layout, colour_};
    shared_memory.baseband_message = &message;
    lpc43xx::creg::m0apptxevent::assert_event();
    auto count = 200000000u;
    while (shared_memory.baseband_message && --count) {
    }
}

namespace {

constexpr size_t kChannels = 40;
constexpr uint8_t kScanSettle = 2;  /* messages left out after a retune */
constexpr uint8_t kScanCheck = 100; /* messages given to the picture to lock: 1.7 s */
constexpr int32_t kOffCentre = 25;  /* 2.5 MHz: try the channel nearer the signal */

rf::Frequency channel_hz(const size_t index) {
    return static_cast<rf::Frequency>(channel_mhz[index / 8][index % 8]) * 1000000;
}

/* The angle of (dot, cross) with pi counted as 100. Neighbouring samples at
 * 20 MS/s turn by pi for 10 MHz, so this is the signal's mean frequency off
 * the tuned one, in units of 100 kHz. */
int32_t offset_100khz(const int32_t cross, const int32_t dot) {
    const uint32_t ac = cross < 0 ? -cross : cross;
    const uint32_t ad = dot < 0 ? -dot : dot;
    uint32_t hi = ac > ad ? ac : ad;
    uint32_t lo = ac > ad ? ad : ac;
    if (hi == 0) return 0;
    while (hi >= (1u << 20)) {
        hi >>= 1;
        lo >>= 1;
    }
    const uint32_t r = (lo << 10) / hi;                          /* 0..1024 */
    uint32_t a = (r * (804 + ((280 * (1024 - r)) >> 10))) >> 10; /* radians * 1024 */
    if (ac > ad) a = 1608 - a;
    if (dot < 0) a = 3217 - a;
    const int32_t units = (a * 100 + 1608) / 3217;
    return cross < 0 ? -units : units;
}

}  // namespace

void FpvRxView::start_scan() {
    if (scan_ == Scan::Off) scan_return_ = field_frequency.value();
    tune_.reset();
    scan_ = Scan::Sweep;
    scan_index_ = 0;
    scan_best_index_ = 0;
    scan_best_offset_ = 0;
    scan_best_power_ = 0;
    text_status.set("Scanning...");
    scan_tune(channel_hz(0));
}

void FpvRxView::cancel_scan() {
    scan_ = Scan::Off;
}

void FpvRxView::scan_tune(const rf::Frequency frequency) {
    receiver_model.set_target_frequency(frequency);
    scan_wait_ = kScanSettle;
}

void FpvRxView::scan_step(const FpvRxFrameMessage& message) {
    if (scan_ == Scan::Sweep) {
        /* What arrives first was measured partly on the channel before. */
        if (scan_wait_) {
            scan_wait_--;
            return;
        }
        if (message.power > scan_best_power_) {
            scan_best_power_ = message.power;
            scan_best_index_ = scan_index_;
            scan_best_offset_ = static_cast<int8_t>(offset_100khz(message.fm_cross, message.fm_dot));
        }
        if (++scan_index_ < kChannels) {
            scan_tune(channel_hz(scan_index_));
            return;
        }

        /* The strongest reading can come from a neighbour of the right
         * channel: the filter is 14 MHz wide. Where the signal sat well off
         * the tuned frequency, go to the channel nearest to it. */
        size_t best = scan_best_index_;
        if (scan_best_offset_ > kOffCentre || scan_best_offset_ < -kOffCentre) {
            const int32_t at = channel_mhz[best / 8][best % 8] * 10 + scan_best_offset_;
            int32_t nearest = INT32_MAX;
            for (size_t i = 0; i < kChannels; i++) {
                int32_t d = channel_mhz[i / 8][i % 8] * 10 - at;
                if (d < 0) d = -d;
                if (d < nearest) {
                    nearest = d;
                    best = i;
                }
            }
        }
        scan_best_index_ = static_cast<uint8_t>(best);
        scan_ = Scan::Check;
        scan_tune(channel_hz(best));
        scan_wait_ = kScanCheck;
        return;
    }

    /* Check: is there a picture on it? */
    if (message.standard != 0 && message.line_lock >= 60 && scan_wait_ <= kScanCheck - kScanSettle - 2) {
        scan_finish(true);
    } else if (scan_wait_ == 0 || --scan_wait_ == 0) {
        scan_finish(false);
    }
}

void FpvRxView::scan_finish(const bool found) {
    scan_ = Scan::Off;
    /* Through the field, so the screen and the saved setting follow. */
    const rf::Frequency go = found ? channel_hz(scan_best_index_) : scan_return_;
    receiver_model.set_target_frequency(go);
    field_frequency.set_value(go);
    tune_.reset();
    gain_.reset();
    sync_channel_to_frequency();
    text_status.set(found ? "Found" : "No video found");
    status_since_ = chTimeNow();
    pictures_ = 0;
}

/* Takes what the M4 has decoded since the last call and puts it on the screen.
 * Rows of the small picture that follow each other, in the ring and in the
 * picture, go out as one block. A row of the wide picture is a column of the
 * screen, from just under the title bar to the bottom: its first row is the
 * rightmost column, or the leftmost when the picture is turned the other way
 * (the M4 then writes each row from its end). Rows of a picture that is not
 * on show, or that arrive during a scan, are only taken. */
static_assert(sizeof(ui::Color) == sizeof(uint16_t), "a pixel is 16 bits");

/* The two loops of fpv_ram_code.hpp copied to this core's own RAM, where
 * they are run, and what they need to know of the LCD's wiring: its data on
 * GPIO port 3, masked to the eight lines, and WR on GPIO1[10], as
 * portapack::IO has them (lcd_write_data). */
void FpvRxView::palette_make() {
    palette_ = std::make_unique<fpv::Palette>();
    palette_->build();
}

void FpvRxView::ram_code_make() {
    const auto head = reinterpret_cast<const uint32_t*>(reinterpret_cast<uintptr_t>(&fpv::ram_code) & ~uintptr_t{1});
    const size_t words = (head[0] + 3) / 4;
    ram_code_ = std::make_unique<uint32_t[]>(words);
    for (size_t i = 0; i < words; i++) ram_code_[i] = head[2 + i];
    const auto at = reinterpret_cast<uintptr_t>(ram_code_.get()) + 1; /* Thumb */
    grey_row_ = reinterpret_cast<RowLoop>(at);
    colour_row_ = reinterpret_cast<RowLoop>(at + head[1]);
}

/* One row to the screen, where start_pixels() has said. With colour its
 * pixels are made on the way, of the row's greys and its 36 cells of colour. */
void FpvRxView::put_row(const uint8_t* const row, const uint32_t kind, const size_t pixels) {
    fpv::RowJob job;
    job.grey = row;
    job.data = &LPC_GPIO->MPIN[3];
    job.wr_clear = &LPC_GPIO->CLR[1];
    job.wr_set = &LPC_GPIO->SET[1];
    job.wr_bit = 1U << 10;
    if ((kind & FpvRxRows::kind_colour) && palette_) {
        const uint32_t which = kind & FpvRxRows::kind_picture;
        const uint8_t* const cells = row + FpvRxRows::wide_width;
        const uint8_t* const runs = which ? runs_wide_ : runs_small_;
        const bool reversed = which == 2;
        job.cells = reversed ? cells + 2 * (fpv::kChromaCells - 1) : cells;
        job.runs = reversed ? runs + (fpv::kChromaCells - 1) : runs;
        job.step = reversed ? -1 : 1;
        job.sat = palette_->sat();
        job.cell_tables = palette_->cell_tables();
        colour_row_(&job);
    } else {
        job.lut = reinterpret_cast<const uint16_t*>(grey_.data());
        job.pixels = pixels;
        grey_row_(&job);
    }
}

void FpvRxView::draw_rows(FpvRxRows& rows) {
    const auto area = picture.screen_rect();
    const bool small = scan_ == Scan::Off && !full_ && picture.shown() &&
                       area.width() == static_cast<int>(FpvRxRows::small_width);
    const auto whole = full_ ? full_->screen_rect() : Rect{};
    const bool wide = full_ && whole.width() == static_cast<int>(FpvRxRows::wide_height) &&
                      whole.height() >= static_cast<int>(FpvRxRows::wide_width);
    const uint32_t head = rows.head;
    uint32_t tail = rows.tail;
    /* Not more than a picture's worth at once: should the rows ever come
     * faster than they can be drawn, the touch screen, the keys and the
     * serial port still get their turn between two lots. */
    uint32_t most = 256;
    while (tail != head && most--) {
        const uint32_t slot = tail % FpvRxRows::slots;
        const uint32_t y = rows.y[slot];
        const uint32_t kind = rows.kind[slot] & FpvRxRows::kind_picture;
        uint32_t n = 1;
        if (kind == 0) {
            while (tail + n != head && slot + n < FpvRxRows::slots &&
                   (rows.kind[slot + n] & FpvRxRows::kind_picture) == 0 && rows.y[slot + n] == y + n) n++;
            if (small && y + n <= FpvRxRows::small_height) {
                display.start_pixels({area.left(), static_cast<Coord>(area.top() + y), static_cast<Dim>(FpvRxRows::small_width), static_cast<Dim>(n)});
                for (uint32_t k = 0; k < n; k++) {
                    put_row(rows.pixels[slot + k], rows.kind[slot + k], FpvRxRows::small_width);
                }
            }
        } else if (wide && y < FpvRxRows::wide_height) {
            const uint32_t x = (kind == 1) ? FpvRxRows::wide_height - 1 - y : y;
            display.start_pixels({static_cast<Coord>(whole.left() + x), whole.top(), 1, static_cast<Dim>(FpvRxRows::wide_width)});
            put_row(rows.pixels[slot], rows.kind[slot], FpvRxRows::wide_width);
        }
        tail += n;
        rows.tail = tail; /* the M4 may write there again */
    }
}

void FpvRxView::on_frame(const FpvRxFrameMessage& message) {
    if (message.rows) draw_rows(*message.rows);
    if (!message.figures) return;

    if (scan_ != Scan::Off) {
        scan_step(message);
        return;
    }

    auto_step(message);
    pictures_ += message.picture;
    dropped_ += message.dropped;
    if (message.load_peak > peak_) peak_ = message.load_peak;
    if (!full_ && chTimeNow() - status_since_ >= MS2ST(1000)) {
        update_status(message);
    }
}

/* The radio on the set frequency, moved by what fine tuning has found. */
void FpvRxView::tune_fine() {
    const rf::Frequency fine = afc_ ? static_cast<rf::Frequency>(tune_.fine_khz()) * 1000 : 0;
    receiver_model.set_target_frequency(field_frequency.value() + fine);
}

/* Gain and fine tuning by themselves, on each set of the M4's figures. */
void FpvRxView::auto_step(const FpvRxFrameMessage& message) {
    if (agc_) {
        const int32_t vga = receiver_model.vga();
        const int32_t want = gain_.update(message.power, vga);
        if (want != vga) {
            if (full_)
                receiver_model.set_vga(want);
            else
                field_vga.set_value(want);
        }
    }
    if (afc_) {
        const bool locked = message.standard != 0 && message.line_lock >= 80;
        if (tune_.update(locked, message.mid)) tune_fine();
    }
}

void FpvRxView::update_status(const FpvRxFrameMessage& message) {
    const systime_t now = chTimeNow();
    const uint32_t ms = (now - status_since_) * 1000 / CH_FREQUENCY;
    const uint32_t per_second = ms ? (pictures_ * 1000u + ms / 2) / ms : 0;

    std::string line;
    if (message.standard == 1)
        line = "NTSC";
    else if (message.standard == 2)
        line = "PAL";
    else
        line = "No sync";
    if (message.standard) {
        line += " " + to_string_dec_uint(message.line_lock) + "%";
        if (message.inverted) line += " inv";
    }
    line += " " + to_string_dec_uint(per_second) + "/s";
    text_status.set(line);

    /* M4 time used on average and for its slowest buffer, then either the
     * buffers it lost or where the signal sits against the tuned frequency. */
    std::string load = "M4 " + to_string_dec_uint(message.load) + "/" + to_string_dec_uint(peak_) + "%";
    if (dropped_) {
        load += " lost " + to_string_dec_uint(dropped_);
    } else {
        const int32_t offset = offset_100khz(message.fm_cross, message.fm_dot);
        const uint32_t size = offset < 0 ? -offset : offset;
        load += (offset < 0 ? " -" : " +") + to_string_dec_uint(size / 10) + "." + to_string_dec_uint(size % 10) + "MHz";
    }
    /* How much of the colour is shown: less than all of it in noise. */
    if (colour_ && message.standard == 1) load += " c" + to_string_dec_uint(message.colour) + "%";
    text_load.set(load);

    /* What fine tuning has added, and the gain it may have set unseen. */
    if (afc_) {
        const int32_t fine = tune_.fine_khz();
        text_fine.set((fine < 0 ? "-" : "+") + to_string_dec_uint(fine < 0 ? -fine : fine) + " kHz");
    } else {
        text_fine.set("");
    }
    if (field_vga.value() != receiver_model.vga()) field_vga.set_value(receiver_model.vga());

    pictures_ = 0;
    dropped_ = 0;
    peak_ = 0;
    status_since_ = now;
}

}  // namespace ui::external_app::fpv_rx

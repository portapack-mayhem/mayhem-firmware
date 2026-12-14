/*
 * Copyright (C) 2024 HTotoo
 * Copyright (C) 2025 RocketGod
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

#include "ui_fmradio.hpp"

#include "audio.hpp"
#include "rtc_time.hpp"
#include "baseband_api.hpp"
#include "string_format.hpp"
#include "portapack_persistent_memory.hpp"
#include "oversample.hpp"

using namespace portapack;
using namespace modems;
using namespace ui;

namespace ui::external_app::fmradio {

#include "external/ui_grapheq.cpi"

namespace {
constexpr uint16_t kRdsScrollStepFrames = 24;   // ~0.4s per step at 60 Hz
constexpr uint16_t kRdsScrollHoldFrames = 60;   // ~1.0s pause at start/end
constexpr size_t kRdsScrollStepChars = 1;
}  // namespace

void FmRadioView::focus() {
    field_frequency.focus();
}

void FmRadioView::show_hide_gfx(bool show) {
    gr.hidden(!show);
    gr.set_paused(!show);
    waveform.set_paused(show);
    btn_fav_0.hidden(show);
    btn_fav_1.hidden(show);
    btn_fav_2.hidden(show);
    btn_fav_3.hidden(show);
    btn_fav_4.hidden(show);
    btn_fav_5.hidden(show);
    btn_fav_6.hidden(show);
    btn_fav_7.hidden(show);
    btn_fav_8.hidden(show);
    btn_fav_9.hidden(show);
    txt_save_help.hidden(show);
    btn_fav_save.hidden(show);
    field_bw.hidden(show);
    field_modulation.hidden(show);
    text_mode_label.hidden(show);
    set_dirty();
}

void FmRadioView::change_mode(int32_t mod) {
    field_bw.on_change = [this](size_t n, OptionsField::value_t) { (void)n; };

    audio::output::stop();
    receiver_model.disable();
    baseband::shutdown();
    reset_rds_state();

    audio_spectrum_update = false;                       // Reset spectrum update flag
    std::fill(audio_spectrum, audio_spectrum + 128, 0);  // Clear spectrum buffer
    waveform.set_dirty();
    receiver_mode = static_cast<ReceiverModel::Mode>(mod);
    bool is_ssb = (mod == static_cast<int32_t>(ReceiverModel::Mode::AMAudio) &&
                   (field_modulation.selected_index() == 3 || field_modulation.selected_index() == 4));

    switch (mod) {
        case static_cast<int32_t>(ReceiverModel::Mode::AMAudio):
            audio_sampling_rate = audio::Rate::Hz_24000;  // Increased to 24 kHz for better AM/SSB audio
            freqman_set_bandwidth_option(0, field_bw);    // AM_MODULATION
            baseband::run_image(portapack::spi_flash::image_tag_am_audio);
            receiver_mode = ReceiverModel::Mode::AMAudio;
            field_bw.set_by_value(0);  // DSB default
            receiver_model.set_modulation(receiver_mode);
            if (is_ssb) {
                receiver_model.set_am_configuration(field_modulation.selected_index() == 3 ? 1 : 2);  // 1=USB, 2=LSB
            } else {
                receiver_model.set_am_configuration(0);  // DSB
            }
            field_bw.on_change = [this](size_t index, OptionsField::value_t n) {
                radio_bw = index;
                receiver_model.set_am_configuration(n);
            };
            show_hide_gfx(false);
            break;
        case static_cast<int32_t>(ReceiverModel::Mode::NarrowbandFMAudio):
            audio_sampling_rate = audio::Rate::Hz_24000;
            freqman_set_bandwidth_option(1, field_bw);  // NFM_MODULATION
            baseband::run_image(portapack::spi_flash::image_tag_nfm_audio);
            receiver_mode = ReceiverModel::Mode::NarrowbandFMAudio;
            field_bw.set_by_value(2);  // 16k default
            receiver_model.set_nbfm_configuration(field_bw.selected_index_value());
            field_bw.on_change = [this](size_t index, OptionsField::value_t n) {
                radio_bw = index;
                receiver_model.set_nbfm_configuration(n);
            };
            show_hide_gfx(false);
            break;
        case static_cast<int32_t>(ReceiverModel::Mode::WidebandFMAudio):
            audio_sampling_rate = audio::Rate::Hz_48000;
            freqman_set_bandwidth_option(2, field_bw);  // WFM_MODULATION
            baseband::run_image(portapack::spi_flash::image_tag_wfm_audio);
            receiver_mode = ReceiverModel::Mode::WidebandFMAudio;
            field_bw.set_by_value(0);  // 200k default
            receiver_model.set_wfm_configuration(field_bw.selected_index_value());
            field_bw.on_change = [this](size_t index, OptionsField::value_t n) {
                radio_bw = index;
                receiver_model.set_wfm_configuration(n);
            };
            break;
        default:
            break;
    }
    radio_bw = field_bw.selected_index();  // keep in sync with the default selected above

    receiver_model.set_modulation(receiver_mode);

    receiver_model.set_sampling_rate(3072000);
    receiver_model.set_baseband_bandwidth(1750000);
    audio::set_rate(audio_sampling_rate);
    audio::output::start();
    receiver_model.set_headphone_volume(receiver_model.headphone_volume());  // WM8731 hack
    receiver_model.enable();

    if (receiver_mode == ReceiverModel::Mode::WidebandFMAudio) {
        ++rds_generation;
        baseband::reset_wfm_rds(rds_generation);
    }
}

FmRadioView::FmRadioView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_wfm_audio);

    add_children({&field_rf_amp,
                  &field_lna,
                  &field_vga,
                  &field_volume,
                  &field_frequency,
                  &field_bw,
                  &text_mode_label,
                  &field_modulation,
                  &text_rds_rt,
                  &btn_fav_save,
                  &txt_save_help,
                  &btn_fav_0,
                  &btn_fav_1,
                  &btn_fav_2,
                  &btn_fav_3,
                  &btn_fav_4,
                  &btn_fav_5,
                  &btn_fav_6,
                  &btn_fav_7,
                  &btn_fav_8,
                  &btn_fav_9,
                  &audio,
                  &waveform,
                  &rssi,
                  &gr});

    txt_save_help.set_focusable(false);
    txt_save_help.hidden(true);
    text_rds_rt.set_style(Theme::getInstance()->fg_cyan);
    text_rds_rt.hidden(true);
    std::memset(rds_rt, ' ', 64);
    rds_rt[64] = '\0';
    for (uint8_t i = 0; i < 12; ++i) {
        if (freq_fav_list[i].frequency == 0) {
            freq_fav_list[i].frequency = 87000000;
            freq_fav_list[i].modulation = static_cast<int32_t>(ReceiverModel::Mode::WidebandFMAudio);
        }
    }

    if (field_frequency.value() == 0) {
        field_frequency.set_value(87000000);
    }

    field_frequency.set_step(25000);
    field_frequency.updated = [this](rf::Frequency) {
        if (receiver_mode == ReceiverModel::Mode::WidebandFMAudio) {
            ++rds_generation;
            baseband::reset_wfm_rds(rds_generation);
        }
        reset_rds_state();
    };
    change_mode(static_cast<int32_t>(ReceiverModel::Mode::WidebandFMAudio));
    field_modulation.set_by_value(static_cast<int32_t>(ReceiverModel::Mode::WidebandFMAudio));

    btn_fav_0.on_select = [this](Button&) { on_btn_clicked(0); };
    btn_fav_1.on_select = [this](Button&) { on_btn_clicked(1); };
    btn_fav_2.on_select = [this](Button&) { on_btn_clicked(2); };
    btn_fav_3.on_select = [this](Button&) { on_btn_clicked(3); };
    btn_fav_4.on_select = [this](Button&) { on_btn_clicked(4); };
    btn_fav_5.on_select = [this](Button&) { on_btn_clicked(5); };
    btn_fav_6.on_select = [this](Button&) { on_btn_clicked(6); };
    btn_fav_7.on_select = [this](Button&) { on_btn_clicked(7); };
    btn_fav_8.on_select = [this](Button&) { on_btn_clicked(8); };
    btn_fav_9.on_select = [this](Button&) { on_btn_clicked(9); };

    btn_fav_save.on_select = [this](Button&) {
        save_fav = !save_fav;
        txt_save_help.set_text(save_fav ? "Select slot" : "");
        txt_save_help.hidden(!save_fav);
        txt_save_help.set_dirty();
    };

    field_modulation.on_change = [this](size_t index, int32_t mod) {
        change_mode(mod);
        if (index == 3 || index == 4) {                               // USB or LSB
            receiver_model.set_am_configuration(index == 3 ? 1 : 2);  // 1=USB, 2=LSB
        }
    };

    waveform.on_select = [this](Waveform&) {
        if (receiver_mode != ReceiverModel::Mode::WidebandFMAudio) {  // only there is spectrum message
            return;
        }
        show_hide_gfx(!btn_fav_0.hidden());
    };
    gr.set_theme(themes[current_theme].base_color, themes[current_theme].peak_color);
    gr.on_select = [this](GraphEq&) {
        current_theme = (current_theme + 1) % themes.size();
        gr.set_theme(themes[current_theme].base_color, themes[current_theme].peak_color);
        gr.set_paused(false);
    };
    update_fav_btn_texts();
    show_hide_gfx(false);
}

void FmRadioView::on_btn_clicked(uint8_t i) {
    if (save_fav) {
        save_fav = false;
        freq_fav_list[i].frequency = field_frequency.value();
        freq_fav_list[i].modulation = field_modulation.selected_index_value();
        freq_fav_list[i].bandwidth = radio_bw;
        update_fav_btn_texts();
        txt_save_help.hidden(true);
        txt_save_help.set_text("");
        set_dirty();
        return;
    }

    // Clear the previous station's RadioText as soon as a preset is selected.
    reset_rds_state();
    field_frequency.set_value(freq_fav_list[i].frequency);
    field_modulation.set_by_value(freq_fav_list[i].modulation);
    change_mode(freq_fav_list[i].modulation);
    field_bw.set_selected_index(freq_fav_list[i].bandwidth);  // restore saved bandwidth, triggers on_change
}

std::string FmRadioView::to_nice_freq(rf::Frequency freq) {
    std::string nice = to_string_dec_uint(freq / 1000000);
    nice += ".";
    nice += to_string_dec_uint((freq / 10000) % 100);
    return nice;
}

void FmRadioView::update_fav_btn_texts() {
    btn_fav_0.set_text(to_nice_freq(freq_fav_list[0].frequency));
    btn_fav_1.set_text(to_nice_freq(freq_fav_list[1].frequency));
    btn_fav_2.set_text(to_nice_freq(freq_fav_list[2].frequency));
    btn_fav_3.set_text(to_nice_freq(freq_fav_list[3].frequency));
    btn_fav_4.set_text(to_nice_freq(freq_fav_list[4].frequency));
    btn_fav_5.set_text(to_nice_freq(freq_fav_list[5].frequency));
    btn_fav_6.set_text(to_nice_freq(freq_fav_list[6].frequency));
    btn_fav_7.set_text(to_nice_freq(freq_fav_list[7].frequency));
    btn_fav_8.set_text(to_nice_freq(freq_fav_list[8].frequency));
    btn_fav_9.set_text(to_nice_freq(freq_fav_list[9].frequency));
}

FmRadioView::~FmRadioView() {
    receiver_model.disable();
    baseband::shutdown();
    audio::output::stop();
}

void FmRadioView::on_audio_spectrum() {
    if (gr.drawn() && audio_spectrum_data) gr.update_audio_spectrum(*audio_spectrum_data);
    if (audio_spectrum_data && audio_spectrum_data->db.size() <= 128) {
        for (size_t i = 0; i < audio_spectrum_data->db.size(); ++i) {
            audio_spectrum[i] = ((int16_t)audio_spectrum_data->db[i] - 127) * 256;
        }
        waveform.set_dirty();
    } else {
        // Fallback: Clear waveform if no valid data
        std::fill(audio_spectrum, audio_spectrum + 128, 0);
        waveform.set_dirty();
    }
}

void FmRadioView::on_frame_sync() {
    if (audio_spectrum_update) {
        audio_spectrum_update = false;
        on_audio_spectrum();
    }

    if (!rds_rt_valid || text_rds_rt.hidden()) {
        return;
    }

    size_t end = 64;
    for (size_t i = 0; i < 64; ++i) {
        if (rds_rt[i] == '\r') {
            end = i;
            break;
        }
    }
    size_t start = 0;
    while (start < end && rds_rt[start] == ' ') ++start;
    while (end > start && rds_rt[end - 1] == ' ') --end;

    if (end <= start) {
        return;
    }

    const size_t full_len = end - start;
    const size_t max_rt_length = screen_width / 8;

    if (max_rt_length == 0 || full_len <= max_rt_length) {
        rds_scroll_ticks = 0;
        rds_scroll_offset = 0;
        return;
    }

    const size_t max_offset = full_len - max_rt_length;
    if (rds_scroll_offset > max_offset) {
        rds_scroll_offset = 0;
        rds_scroll_ticks = 0;
        update_rds_text();
        return;
    }

    ++rds_scroll_ticks;
    const uint16_t threshold = (rds_scroll_offset == 0 || rds_scroll_offset == max_offset)
                                    ? kRdsScrollHoldFrames
                                    : kRdsScrollStepFrames;
    if (rds_scroll_ticks >= threshold) {
        rds_scroll_ticks = 0;
        if (rds_scroll_offset < max_offset) {
            rds_scroll_offset = std::min(max_offset, rds_scroll_offset + kRdsScrollStepChars);
        } else {
            rds_scroll_offset = 0;
        }
        update_rds_text();
    }
}

void FmRadioView::reset_rds_scroll() {
    rds_scroll_ticks = 0;
    rds_scroll_offset = 0;
}

void FmRadioView::reset_rds_state() {
    rds_last_ab = -1;
    rds_rt_valid = false;
    rds_pi_valid = false;
    rds_pi = 0;
    reset_rds_scroll();
    std::memset(rds_rt, ' ', 64);
    rds_rt[64] = '\0';
    text_rds_rt.set("");
    text_rds_rt.hidden(true);
}

void FmRadioView::update_rds_text() {
    if (!rds_rt_valid) {
        text_rds_rt.hidden(true);
        return;
    }

    size_t end = 64;
    for (size_t i = 0; i < 64; ++i) {
        if (rds_rt[i] == '\r') {
            end = i;
            break;
        }
    }
    size_t start = 0;
    while (start < end && rds_rt[start] == ' ') ++start;
    while (end > start && rds_rt[end - 1] == ' ') --end;

    if (start == end) {
        text_rds_rt.hidden(true);
        return;
    }

    const size_t full_len = end - start;
    const size_t max_rt_length = screen_width / 8;
    if (max_rt_length == 0) {
        text_rds_rt.hidden(true);
        return;
    }

    const size_t max_offset = (full_len > max_rt_length) ? (full_len - max_rt_length) : 0;
    const size_t effective_offset = std::min(rds_scroll_offset, max_offset);
    const size_t length = std::min(full_len - effective_offset, max_rt_length);

    text_rds_rt.set(std::string(rds_rt + start + effective_offset, length));
    text_rds_rt.hidden(false);
}

void FmRadioView::update_rds_rt_segment(
    const char* text,
    size_t length,
    size_t offset) {
    if (length == 0 || offset + length > 64) {
        return;
    }

    bool updated = false;
    for (size_t i = 0; i < length; ++i) {
        if ((text[i] >= 32 && text[i] <= 126) || text[i] == '\r') {
            if (rds_rt[offset + i] != text[i]) {
                rds_rt[offset + i] = text[i];
                updated = true;
            }
            if (text[i] == '\r') {
                std::memset(rds_rt + offset + i + 1, ' ', 64 - (offset + i + 1));
                break;
            }
        }
    }

    rds_rt[64] = '\0';
    if (!rds_rt_valid || updated) {
        rds_rt_valid = true;
        update_rds_text();
    }
}

void FmRadioView::handle_rds_group(const RDSGroupMessage& msg) {
    if (receiver_mode != ReceiverModel::Mode::WidebandFMAudio ||
        msg.is_debug || msg.debug_2 != rds_generation) {
        return;
    }

    if (rds_pi_valid && msg.block_a != rds_pi) {
        // A different programme appeared on this frequency; drop prior PI/RT state.
        reset_rds_state();
    }
    rds_pi = msg.block_a;
    rds_pi_valid = true;

    const uint8_t group_type = (msg.block_b >> 12) & 0x0F;
    if (group_type != 2) {
        return;
    }

    const uint8_t segment = msg.block_b & 0x0F;
    const uint8_t group_version = (msg.block_b >> 11) & 0x01;
    const int8_t ab_flag = static_cast<int8_t>((msg.block_b >> 4) & 0x01);
    if (rds_last_ab != -1 && ab_flag != rds_last_ab) {
        std::memset(rds_rt, ' ', 64);
        rds_rt[64] = '\0';
        rds_rt_valid = false;
        reset_rds_scroll();
        text_rds_rt.set("");
        text_rds_rt.hidden(true);
    }
    rds_last_ab = ab_flag;

    if (group_version == 0 && !msg.is_c_prime) {
        const char text[4] = {
            static_cast<char>((msg.block_c >> 8) & 0xFF),
            static_cast<char>(msg.block_c & 0xFF),
            static_cast<char>((msg.block_d >> 8) & 0xFF),
            static_cast<char>(msg.block_d & 0xFF)};
        update_rds_rt_segment(text, 4, segment * 4);
    } else if (group_version == 1) {
        const char text[2] = {
            static_cast<char>((msg.block_d >> 8) & 0xFF),
            static_cast<char>(msg.block_d & 0xFF)};
        update_rds_rt_segment(text, 2, segment * 2);
    }
}

}  // namespace ui::external_app::fmradio

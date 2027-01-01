/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2018 Furrtek
 * Copyright (C) 2023 Mark Thompson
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

#include "ui_scanner.hpp"

#include "optional.hpp"
#include "ui_fileman.hpp"
#include "ui_freqman.hpp"
#include "file_path.hpp"

using namespace ui;
using namespace portapack;
namespace fs = std::filesystem;

namespace ui::external_app::scanner {

void ScannerView::bigdisplay_update(int32_t v) {
    if (v != bigdisplay_current_color) {
        if (v != -1)
            bigdisplay_current_color = v;  // -1 means refresh display but keep current color

        switch (bigdisplay_current_color) {
            case BDC_GREY:
                big_display.set_style(Theme::getInstance()->fg_medium);
                break;
            case BDC_YELLOW:
                big_display.set_style(Theme::getInstance()->fg_yellow);
                break;
            case BDC_GREEN:
                big_display.set_style(Theme::getInstance()->fg_green);
                break;
            case BDC_RED:
                big_display.set_style(Theme::getInstance()->fg_red);
                break;
            default:
                break;
        }

        // update frequency display
        bigdisplay_current_frequency = current_frequency;
        big_display.set(bigdisplay_current_frequency);
    } else {
        // no style change, but update frequency display if it's changed
        if (current_frequency != bigdisplay_current_frequency) {
            bigdisplay_current_frequency = current_frequency;
            big_display.set(bigdisplay_current_frequency);
        }
    }
}

/* Tunes to the next (1) or previous (-1) frequency, and measures it anew. */
void ScannerView::step_frequency(int32_t step) {
    const int64_t step_hz = field_step.selected_index_value();
    int64_t count = entries.size();
    if (manual_search)
        count = std::max<int64_t>((frequency_range.max - frequency_range.min) / step_hz, 1);
    if (count == 0)
        return;

    current_index += step;
    if (current_index >= count)  // Wrap
        current_index = 0;
    else if (current_index < 0)
        current_index = count - 1;

    current_frequency = manual_search ? frequency_range.min + current_index * step_hz : entries[current_index].freq;
    receiver_model.set_target_frequency(current_frequency);
    baseband::restart_channel_stats();

    freq_lock = 0;
    bigdisplay_update(BDC_GREY);

    if (!manual_search) {
        field_current_index.set_text(to_string_dec_uint(current_index + 1, 3));

        const auto& description = entries[current_index].description;
        const std::string desc = description.size() > 1 ? description : loaded_filename();
        if (desc != text_current_desc.get())
            text_current_desc.set(desc);
    }
}

void ScannerView::handle_encoder(EncoderEvent delta) {
    step_frequency(delta > 0 ? 1 : -1);

    // Restart the timers when frequency changes.
    browse_timer = 0;
    lock_timer = 0;
}

std::string ScannerView::loaded_filename() const {
    auto filename = freqman_file;
    if (filename.length() > 23) {  // Truncate long file name.
        filename.resize(22);
        filename = filename + "+";
    }

    return filename;
}

void ScannerView::focus() {
    button_load.focus();
}

ScannerView::~ScannerView() {
    audio::output::stop();
    receiver_model.disable();
    baseband::shutdown();
    radio::set_fast_retune(false);
    baseband::set_channel_stats_interval(baseband::default_channel_stats_interval);
}

void ScannerView::show_max_index() {  // show total number of freqs to scan
    field_current_index.set_text("<->");

    if (entries.size() == FREQMAN_MAX_PER_FILE) {
        text_max_index.set_style(Theme::getInstance()->fg_red);
        text_max_index.set("/ " + to_string_dec_uint(FREQMAN_MAX_PER_FILE) + " (DB MAX!)");
    } else {
        text_max_index.set_style(Theme::getInstance()->fg_medium);
        text_max_index.set("/ " + to_string_dec_uint(entries.size()));
    }
}

ScannerView::ScannerView(
    NavigationView& nav)
    : nav_{nav} {
    add_children({
        &labels,
        &field_lna,
        &field_vga,
        &field_rf_amp,
        &field_volume,
        &field_bw,
        &field_squelch,
        &field_browse_wait,
        &field_lock_wait,
        &button_load,
        &button_clear,
        &rssi,
        &field_current_index,
        &text_max_index,
        &text_current_desc,
        &big_display,
        &button_manual_start,
        &button_manual_end,
        &field_mode,
        &field_step,
        &button_manual_search,
        &button_pause,
        &button_dir,
        &button_audio_app,
        &button_mic_app,
        &button_add,
        &button_remove,
    });

    radio::set_fast_retune(true);  // restart_channel_stats() drops what is received while it settles

    // Populate option text for these fields
    freqman_set_modulation_option(field_mode);
    freqman_set_step_option(field_step);

    // Default starting modulation (from saved App Settings if enabled, and may be overridden in SCANNER.TXT)
    field_mode.set_by_value((OptionsField::value_t)receiver_model.modulation());  // Reflect the mode into the manual selector
    field_step.set_by_value(receiver_model.frequency_step());                     // Default step interval (Hz)
    change_mode((freqman_index_t)field_mode.selected_index_value());

    button_manual_start.set_text(to_string_short_freq(frequency_range.min));
    button_manual_end.set_text(to_string_short_freq(frequency_range.max));

    // Button to load a Freqman file.
    button_load.on_select = [this, &nav](Button&) {
        auto open_view = nav.push<FileLoadView>(".TXT");
        open_view->push_dir(freqman_dir);
        open_view->on_changed = [this, &nav](std::filesystem::path new_file_path) {
            if (new_file_path.native().find((u"/" / freqman_dir).native()) == 0) {
                scan_pause();
                frequency_file_load(new_file_path);
            } else {
                nav.display_modal("LOAD ERROR", "A valid file from\nFREQMAN directory is\nrequired.");
            }
        };
    };

    // Button to clear in-memory frequency list.
    button_clear.on_select = [this, &nav](Button&) {
        if (entries.size()) {
            entries.clear();

            show_max_index();  // UPDATE new list size on screen
            field_current_index.set_text("");
            if (!manual_search) {
                text_current_desc.set(loaded_filename());
                if (!userpause)
                    scan_resume();  // Nothing left to listen to
            }

            // FUTURE: Consider switching to manual search mode automatically after clear (but would need to validate freq range)
        }
    };

    // Button to configure starting frequency for a manual range search.
    button_manual_start.on_select = [this, &nav](Button& button) {
        auto new_view = nav_.push<FrequencyKeypadView>(frequency_range.min);
        new_view->on_changed = [this, &button](rf::Frequency f) {
            frequency_range.min = f;
            button_manual_start.set_text(to_string_short_freq(f));
        };
    };

    // Button to configure ending frequency for a manual range search.
    button_manual_end.on_select = [this, &nav](Button& button) {
        auto new_view = nav.push<FrequencyKeypadView>(frequency_range.max);
        new_view->on_changed = [this, &button](rf::Frequency f) {
            frequency_range.max = f;
            button_manual_end.set_text(to_string_short_freq(f));
        };
    };

    // Button to pause/resume scan (note that some other buttons will trigger resume also).
    button_pause.on_select = [this](ButtonWithEncoder&) {
        if (userpause)
            user_resume();
        else {
            scan_pause();
            button_pause.set_text("<RESUME>");  // PAUSED, show resume
            userpause = true;
        }
    };

    // Encoder dial causes frequency change when focus is on pause button or current index.
    button_pause.on_change = [this]() {
        handle_encoder(button_pause.get_encoder_delta());
        button_pause.set_encoder_delta(0);
    };
    field_current_index.on_encoder_change = [this](TextField&, EncoderEvent delta) {
        handle_encoder(delta);
    };

    // Button to switch to Audio app
    button_audio_app.on_select = [this](Button&) {
        auto settings = receiver_model.settings();
        settings.frequency_step = field_step.selected_index_value();
        nav_.replace<AnalogAudioView>(settings);
    };

    // Button to switch to Mic app
    button_mic_app.on_select = [this](Button&) {
        // MicTX wants Frequency, Modulation and Bandwidth overrides, but that's only stored on the RX model.
        nav_.replace<MicTXView>(receiver_model.settings());
    };

    // Button to delete current frequency from scan Freq List
    button_remove.on_select = [this](Button&) {
        if (!manual_search && current_index >= 0 && current_index < (int64_t)entries.size()) {
            // Remove frequency from the Freq List in memory (it is not removed from the file).
            entries.erase(entries.begin() + current_index);

            show_max_index();           // UPDATE new list size on screen
            text_current_desc.set("");  // Clean up description (cosmetic detail)

            // Go on with the next frequency, it took the index of the removed one.
            if (fwd)
                current_index--;
            if (userpause)
                step_frequency(fwd ? 1 : -1);
            else
                scan_resume();
        }
    };

    // Button to toggle between Manual Search and Freq List Scan modes
    button_manual_search.on_select = [this](Button&) {
        if (!manual_search) {
            if (!frequency_range.min || !frequency_range.max) {
                nav_.display_modal("Error", "Both START and END freqs\nneed a value");
            } else if (frequency_range.min > frequency_range.max) {
                nav_.display_modal("Error", "END freq\nis lower than START");
            } else {
                manual_search = true;  // Switch to Manual Search mode
            }
        } else {
            manual_search = false;  // Switch to List Scan mode
        }

        restart_scan();
    };

    // Mode field was changed (AM/NFM/WFM)
    field_mode.on_change = [this](size_t, OptionsField::value_t v) {
        // initialize to a value under SPEC
        static freqman_index_t last_mode = WFM_MODULATION;
        // unsupported SPEC mode fix
        if (v >= SPEC_MODULATION) {
            if (last_mode == WFM_MODULATION)
                v = AM_MODULATION;
            else
                v = WFM_MODULATION;
            field_mode.set_selected_index(v);
            return;  // Important ! Guru will occur if you don't return when modifying field from within on_change !
        }
        last_mode = v;
        receiver_model.disable();
        baseband::shutdown();
        change_mode((freqman_index_t)v);
        if (!scanning)               // for some motive, audio output gets stopped.
            audio::output::start();  // So if scan was stopped we resume audio
        receiver_model.enable();
    };

    // Step field was changed (Hz) -- only affects manual Search mode
    field_step.on_change = [this](size_t, OptionsField::value_t v) {
        receiver_model.set_frequency_step(v);

        if (manual_search)
            restart_scan();
    };

    // Button to toggle Forward/Reverse
    button_dir.on_select = [this](Button&) {
        fwd = !fwd;
        if (userpause)  // If user-paused, resume
            user_resume();
        button_dir.set_text(fwd ? "REVERSE" : "FORWARD");
        bigdisplay_update(BDC_GREY);  // Back to grey color
    };

    // Button to add current frequency (found during Search) to the Scan Frequency List
    button_add.on_select = [this](Button&) {
        FreqmanDB db;
        if (db.open(get_freqman_path(freqman_file), /*create*/ true)) {
            freqman_entry entry{
                .frequency_a = current_frequency,
                .type = freqman_type::Single,
            };

            // Look for existing entry with same frequency.
            auto it = db.find_entry([&entry](const auto& e) {
                return e.frequency_a == entry.frequency_a;
            });
            auto found = (it != db.end());

            if (found) {
                nav_.display_modal("Error", "Frequency already exists");
                bigdisplay_update(-1);  // Need to poke this control after displaying modal?
            } else {
                db.append_entry(entry);
                // Add to frequency_list in memory too, since we can now switch back from manual mode
                // Note that we are allowing freqs to be added to file (code above) that exceed the
                // max count we can load into memory.
                if (entries.size() < FREQMAN_MAX_PER_FILE) {
                    entries.push_back({current_frequency, ""});
                    show_max_index();  // Display updated frequency list size
                }
            }
        } else {
            nav_.display_modal("Error", "Cannot open " + freqman_file + ".TXT\nfor appending freq.");
            bigdisplay_update(-1);  // Need to poke this control after displaying modal?
        }
    };

    // PRE-CONFIGURATION:
    field_browse_wait.on_change = [this](int32_t v) { browse_wait = v; };
    field_browse_wait.set_value(browse_wait);

    field_lock_wait.on_change = [this](int32_t v) { lock_wait = v; };
    field_lock_wait.set_value(lock_wait);

    field_squelch.on_change = [this](int32_t v) { squelch = v; };
    field_squelch.set_value(squelch);

    // Disable squelch on the model because RSSI handler is where the
    // actual squelching is applied for this app.
    receiver_model.set_squelch_level(0);

    // LOAD FREQUENCIES
    frequency_file_load(get_freqman_path(freqman_file));
}

void ScannerView::frequency_file_load(const fs::path& path) {
    freqman_index_t def_mod_index{freqman_invalid_index};
    freqman_index_t def_bw_index{freqman_invalid_index};
    freqman_index_t def_step_index{freqman_invalid_index};

    FreqmanDB db;
    if (!db.open(path)) {
        text_current_desc.set("NO " + path.filename().string());
        return;
    }

    entries.clear();
    freqman_file = path.stem().string();
    Optional<scanner_range_t> range;

    for (auto entry : db) {
        if (is_invalid(def_mod_index))
            def_mod_index = entry.modulation;

        if (is_invalid(def_bw_index))
            def_bw_index = entry.bandwidth;

        if (is_invalid(def_step_index))
            def_step_index = entry.step;

        switch (entry.type) {
            case freqman_type::Repeater:
            case freqman_type::Single:
                entries.push_back({entry.frequency_a, entry.description});
                break;
            case freqman_type::HamRadio:
                entries.push_back({entry.frequency_a, "R: " + entry.description});
                entries.push_back({entry.frequency_b, "T: " + entry.description});
                break;
            case freqman_type::Range:
                // NB: Only the first range will be loaded.
                if (!range)
                    range = {entry.frequency_a, entry.frequency_b};
                break;
            default:
                break;
        }

        if (entries.size() >= FREQMAN_MAX_PER_FILE)
            break;
    }

    if (is_valid(def_mod_index) && def_mod_index != (freqman_index_t)field_mode.selected_index_value())
        field_mode.set_by_value(def_mod_index);

    if (is_valid(def_bw_index))
        field_bw.set_selected_index(def_bw_index);

    if (is_valid(def_step_index))
        field_step.set_selected_index(def_step_index);

    // Found range, set it and update UI.
    if (range) {
        frequency_range = *range;
        button_manual_start.set_text(to_string_short_freq(frequency_range.min));
        button_manual_end.set_text(to_string_short_freq(frequency_range.max));
    }

    // Scan entries if any, otherwise do manual range search.
    manual_search = entries.empty();
    restart_scan();
}

void ScannerView::update_squelch_while_paused(int32_t max_db) {
    // Update audio & color based on signal level even if paused
    if (++color_timer > 2) {  // Counter to reduce color toggling when weak signal
        if (max_db > squelch) {
            audio::output::start();                                                  // Re-enable audio when signal goes above squelch
            receiver_model.set_headphone_volume(receiver_model.headphone_volume());  // quick fix to make sure WM8731S chips don't stay silent after pause
            bigdisplay_update(BDC_GREEN);
        } else {
            audio::output::stop();        // Silence audio when signal drops below squelch
            bigdisplay_update(BDC_GREY);  // Back to grey color
        }

        color_timer = 0;
    }
}

void ScannerView::on_statistics_update(const ChannelStatistics& statistics) {
    if (!baseband::is_current(statistics))  // the level of the previous frequency
        return;

    const bool signal = statistics.max_db > squelch;

    if (userpause) {
        update_squelch_while_paused(statistics.max_db);
    } else if (!manual_search && entries.empty()) {
        return;  // Nothing to scan
    } else if (scanning) {
        if (!signal) {
            step_frequency(fwd ? 1 : -1);
        } else if (++freq_lock < MAX_FREQ_LOCK) {
            bigdisplay_update(BDC_YELLOW);  // Still checking the signal
        } else {
            scan_pause();
            bigdisplay_update(BDC_GREEN);
        }
    } else {  // Paused on a signal
        browse_timer++;
        lock_timer = signal ? 0 : lock_timer + 1;

        const bool browsed = browse_wait != 0 && browse_timer >= browse_wait * STATISTICS_UPDATES_PER_SEC;
        const bool lost = !signal && lock_timer >= lock_wait * STATISTICS_UPDATES_PER_SEC;
        if (browsed || lost)
            scan_resume();
        else
            update_squelch_while_paused(statistics.max_db);
    }
}

void ScannerView::scan_pause() {
    scanning = false;
    freq_lock = 0;
    browse_timer = 0;
    lock_timer = 0;
    color_timer = 0;
    baseband::set_channel_stats_interval(baseband::default_channel_stats_interval);
    audio::output::start();
    receiver_model.set_headphone_volume(receiver_model.headphone_volume());  // quick fix to make sure WM8731S chips don't stay silent after pause
}

void ScannerView::scan_resume() {
    audio::output::stop();
    bigdisplay_update(BDC_GREY);  // Back to grey color

    scanning = true;
    baseband::set_channel_stats_interval(persistent_memory::scan_level_time());
    step_frequency(fwd ? 1 : -1);
}

void ScannerView::user_resume() {
    button_pause.set_text("<PAUSE>");  // Show button for pause, arrows indicate rotary encoder enabled for freq change
    userpause = false;
    scan_resume();
}

void ScannerView::change_mode(freqman_index_t new_mod) {
    using option_t = std::pair<std::string, int32_t>;
    using options_t = std::vector<option_t>;
    options_t bw;
    field_bw.on_change = [this](size_t n, OptionsField::value_t) {
        (void)n;  // avoid unused warning
    };

    switch (new_mod) {
        case AM_MODULATION:
            freqman_set_bandwidth_option(new_mod, field_bw);
            baseband::run_image(portapack::spi_flash::image_tag_am_audio);
            receiver_model.set_modulation(ReceiverModel::Mode::AMAudio);
            field_bw.set_by_value(receiver_model.am_configuration());
            field_bw.on_change = [this](size_t, OptionsField::value_t n) { receiver_model.set_am_configuration(n); };
            break;
        case NFM_MODULATION:
            freqman_set_bandwidth_option(new_mod, field_bw);
            baseband::run_image(portapack::spi_flash::image_tag_nfm_audio);
            receiver_model.set_modulation(ReceiverModel::Mode::NarrowbandFMAudio);
            field_bw.set_by_value(receiver_model.nbfm_configuration());
            field_bw.on_change = [this](size_t, OptionsField::value_t n) { receiver_model.set_nbfm_configuration(n); };
            break;
        case WFM_MODULATION:
            freqman_set_bandwidth_option(new_mod, field_bw);
            baseband::run_image(portapack::spi_flash::image_tag_wfm_audio);
            receiver_model.set_modulation(ReceiverModel::Mode::WidebandFMAudio);
            field_bw.set_by_value(receiver_model.wfm_configuration());
            field_bw.on_change = [this](size_t, OptionsField::value_t n) { receiver_model.set_wfm_configuration(n); };
            break;
        default:
            break;
    }
}

void ScannerView::restart_scan() {
    userpause = false;
    button_pause.set_text("<PAUSE>");

    receiver_model.enable();
    show_max_index();

    if (manual_search) {
        button_manual_search.set_text("SCAN");  // Update meaning of Manual Scan button
        text_current_desc.set("SEARCHING...");
    } else {
        button_manual_search.set_text("SRCH");  // Update meaning of Manual Scan button
        text_current_desc.set(loaded_filename());
    }

    current_index = fwd ? -1 : 0;  // Start with the first frequency, or the last one
    scan_resume();
}
}  // namespace ui::external_app::scanner

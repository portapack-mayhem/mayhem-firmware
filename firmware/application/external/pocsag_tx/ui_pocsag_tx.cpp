/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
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

#include "ui_pocsag_tx.hpp"

#include "baseband_api.hpp"
#include "convert.hpp"
#include "file_reader.hpp"
#include "ui_fileman.hpp"
#include "string_format.hpp"
#include "ui_textentry.hpp"

#include "portapack_persistent_memory.hpp"

using namespace portapack;
using namespace pocsag;
namespace fs = std::filesystem;

namespace ui::external_app::pocsag_tx {

#define MAX_POCSAG_LENGTH 80

void POCSAGTXView::focus() {
    field_address.focus();
}

POCSAGTXView::~POCSAGTXView() {
    transmitter_model.disable();
    baseband::shutdown();

    store_fields();  // Saved by settings_, which is destroyed after this.
}

void POCSAGTXView::store_fields() {
    address_ = field_address.to_integer();
    bitrate_ = options_bitrate.selected_index();
    type_ = options_type.selected_index();
    function_ = options_function.selected_index();
    polarity_ = options_polarity.selected_index();
    persistent_memory::set_pocsag_last_address(address_);
}

// Not only on exit: the device may be switched off or reset with the app still open.
void POCSAGTXView::save_settings() {
    store_fields();
    settings_.save();
}

void POCSAGTXView::on_remete(const PocsagTosendMessage data) {
    // check if still sending or not
    size_t tmp = 0;
    if (data.baud == 1200) tmp = 1;
    if (data.baud == 2400) tmp = 2;
    options_bitrate.set_selected_index(tmp);
    tmp = 0;
    options_type.set_selected_index(data.type);
    if (data.function == 'B') tmp = 1;
    if (data.function == 'C') tmp = 2;
    if (data.function == 'D') tmp = 3;
    options_function.set_selected_index(tmp);
    /* 'S' = Standard (CCIR Rec. 584 polarity), 'I' = Inverted */
    options_polarity.set_selected_index(data.polarity == 'S' ? 0 : 1);
    field_address.set_value(data.addr);
    message = (char*)data.msg;
    buffer = message;
    text_message.set(message);
    options_bitrate.dirty();
    options_type.dirty();
    options_function.dirty();
    options_polarity.dirty();
    field_address.dirty();
    text_message.dirty();
    tx_view.focus();
    start_tx();
}

void POCSAGTXView::on_tx_progress(const uint32_t progress, const bool done) {
    if (done) {
        transmitter_model.disable();
        progressbar.set_value(0);
        tx_view.set_transmitting(false);
    } else
        progressbar.set_value(progress);
}

bool POCSAGTXView::start_tx() {
    uint32_t total_frames, i, codeword, bi, address;
    pocsag::BitRate bitrate;
    std::vector<uint32_t> codewords;

    address = field_address.to_integer();
    if (address > 0x1FFFFFU) {
        nav_.display_modal("Bad address", "Address must be less\nthan 2097152.");
        return false;
    }

    MessageType type = (MessageType)options_type.selected_index_value();

    if (type == MessageType::NUMERIC_ONLY) {
        // Check for invalid characters
        const char* p = message.c_str();
        bool is_valid = true;
        while (*p != '\0') {
            const char c = *p;
            // Check if char is NOT in the allowed set
            if (!((c >= '0' && c <= '9') || c == 'S' || c == 'U' ||
                  c == ' ' || c == '-' || c == '[' || c == ']')) {
                is_valid = false;
                break;
            }
            p++;
        }
        if (!is_valid) {
            nav_.display_modal("Bad message", "A numeric only message must\nonly contain:\n0123456789SU][- or space.");
            return false;
        }
    }
    /*
     * TX polarity inversion (CCIR Rec. 584):
     *
     * The FSK modulator (proc_fsk.cpp) maps bit 1 to positive deviation.
     * Standard POCSAG requires bit 1 to negative deviation.
     *
     * "Standard" (value 0): invert codewords so that original bit 1 becomes
     *   bit 0 in the modulator, producing negative deviation. This is the standard.
     * "Inverted" (value 1): send codewords as-is. Bit 1 produces positive deviation.
     */
    bool invert_polarity = (options_polarity.selected_index_value() == 0);

    pocsag_encode(type, BCH_code, options_function.selected_index_value(), message, address, codewords);

    total_frames = codewords.size() / 2;

    progressbar.set_max(total_frames);

    // transmitter_model.set_rf_amp(true);
    // transmitter_model.set_tx_gain(40);
    //  We left exactly same TX LPF settings as previous fw 1.7.4,  TX LPF= 1M75 (min). It is fine even in max FM dev. 150khz and 2400 bauds.
    transmitter_model.set_baseband_bandwidth(1'750'000);  // Min TX LPF . Pocsag is NBFM , using BW channel 25khz or 12khz
    transmitter_model.enable();

    uint8_t* data_ptr = shared_memory.bb_data.data;

    bi = 0;
    for (i = 0; i < codewords.size(); i++) {
        codeword = invert_polarity ? ~(codewords[i]) : codewords[i];

        data_ptr[bi++] = (codeword >> 24) & 0xFF;
        data_ptr[bi++] = (codeword >> 16) & 0xFF;
        data_ptr[bi++] = (codeword >> 8) & 0xFF;
        data_ptr[bi++] = codeword & 0xFF;
    }

    bitrate = pocsag_bitrates[options_bitrate.selected_index()];

    baseband::set_fsk_data(
        codewords.size() * 32,
        2280000 / bitrate,
        4500,
        64);

    return true;
}

void POCSAGTXView::paint(Painter&) {
    message = buffer;
    text_message.set(message);  // the whole message, but it may not fit.
    if (message.length() > 30 && message.length() <= 60) {
        text_message_l2.set(message.substr(29));  // remaining to 2nd line
    } else if (message.length() > 60) {
        text_message_l2.set(message.substr(29, 27) + "...");
    } else {
        text_message_l2.set("");
    }
}

/* Presets are text files with one "name=value" per line, easy to write on a PC:
 *   address=1234567
 *   bitrate=1200 bps
 *   type=Alphanumeric
 *   function=A
 *   polarity=Standard
 *   message=PORTAPACK
 * The values are those on the screen, or the first part of them ("bitrate=1200").
 * Only the address is required, a line that is left out does not change its field. */

static fs::path preset_dir() {
    return u"POCSAG";
}

// Index of the first option that starts with the text (in upper or lower case), or -1.
static int32_t find_option(const OptionsField& field, std::string_view text) {
    const auto& options = field.options();
    for (size_t i = 0; i < options.size() && !text.empty(); i++) {
        const auto& name = options[i].first;
        size_t n = 0;
        while (n < text.length() && n < name.length() && ((text[n] ^ name[n]) & ~0x20) == 0) n++;
        if (n == text.length()) return i;
    }
    return -1;
}

void POCSAGTXView::load_preset(const fs::path& path) {
    File file;
    if (file.open(path)) {
        nav_.display_modal("Error", "Can't open the preset.");
        return;
    }

    const std::pair<std::string_view, OptionsField*> fields[] = {
        {"bitrate"sv, &options_bitrate},
        {"type"sv, &options_type},
        {"function"sv, &options_function},
        {"polarity"sv, &options_polarity}};
    int32_t indexes[] = {-1, -1, -1, -1};
    uint32_t address = 0;
    bool has_address = false;
    std::string new_message = buffer;

    // Change nothing on the screen until the whole file turns out to be good.
    auto reader = FileLineReader(file);
    for (const auto& line : reader) {
        const auto split = line.find('=');
        if (split == line.npos) continue;

        const auto name = trim(std::string_view{line}.substr(0, split));
        const auto value = trim(std::string_view{line}.substr(split + 1));
        bool valid = true;

        if (name == "address") {
            has_address = valid = !value.empty() &&
                                  value.find_first_not_of("0123456789") == value.npos &&
                                  parse_int(value, address) && address <= 0x1FFFFFU;
        } else if (name == "message") {
            new_message = truncate(value, MAX_POCSAG_LENGTH);
        } else {
            for (size_t i = 0; i < 4; i++) {
                if (name == fields[i].first) {
                    indexes[i] = find_option(*fields[i].second, value);
                    valid = indexes[i] >= 0;
                }
            }
        }

        if (!valid) {
            nav_.display_modal("Bad preset", "Wrong value:\n" + truncate(name + "=" + value, 28));
            return;
        }
    }

    if (!has_address) {
        nav_.display_modal("Bad preset", "There is no address in\nthis file.");
        return;
    }

    field_address.set_value(address);
    field_address.set_dirty();
    for (size_t i = 0; i < 4; i++) {
        // Without on_change: a new type would also change the function.
        if (indexes[i] >= 0) fields[i].second->set_selected_index(indexes[i], false);
    }
    buffer = new_message;
    preset_name = path.stem().string();
    text_preset.set("Loaded: " + preset_name);
    set_dirty();  // paint() shows the message
}

void POCSAGTXView::save_preset(const fs::path& path) {
    ensure_directory(preset_dir());

    File file;
    auto error = file.create(path);
    if (!error) error = file.write_line("address=" + field_address.to_string());
    if (!error) error = file.write_line("bitrate=" + trim(options_bitrate.selected_index_name()));
    if (!error) error = file.write_line("type=" + options_type.selected_index_name());
    if (!error) error = file.write_line("function=" + options_function.selected_index_name());
    if (!error) error = file.write_line("polarity=" + options_polarity.selected_index_name());
    if (!error) error = file.write_line("message=" + buffer);
    if (error) {
        nav_.display_modal("Error", "Can't save the preset:\n" + error->what());
        return;
    }

    text_preset.set("Saved: " + preset_name);
}

void POCSAGTXView::on_load_preset() {
    ensure_directory(preset_dir());
    auto open_view = nav_.push<FileLoadView>(".TXT");
    open_view->push_dir(preset_dir());
    open_view->on_changed = [this](fs::path path) {
        // The file view is still open here, wait until it is gone.
        nav_.set_on_pop([this, path]() {
            load_preset(path);
            save_settings();
        });
    };
}

void POCSAGTXView::on_save_preset() {
    text_prompt(nav_, preset_name, 20, ENTER_KEYBOARD_MODE_ALPHA, [this](std::string&) {
        // The keyboard is still open here, wait until it is gone.
        nav_.set_on_pop([this]() {
            preset_name = trim(preset_name);
            if (preset_name.empty()) return;

            const auto path = preset_dir() / (preset_name + ".TXT");
            if (!fs::file_exists(path)) {
                save_preset(path);
                save_settings();
                return;
            }

            nav_.display_modal("Save", preset_name + "\nalready exists. Overwrite?", YESNO, [this, path](bool yes) {
                if (!yes) return;
                nav_.set_on_pop([this, path]() {
                    save_preset(path);
                    save_settings();
                });
            });
        });
    });
}

void POCSAGTXView::on_set_text(NavigationView& nav) {
    text_prompt(nav, buffer, MAX_POCSAG_LENGTH, ENTER_KEYBOARD_MODE_ALPHA);
}

POCSAGTXView::POCSAGTXView(
    NavigationView& nav)
    : nav_(nav) {
    baseband::run_image(portapack::spi_flash::image_tag_fsktx);

    add_children({&labels,
                  &options_bitrate,
                  &field_address,
                  &options_type,
                  &options_function,
                  &options_polarity,
                  &text_message,
                  &text_message_l2,
                  &button_message,
                  &button_load,
                  &button_save,
                  &text_preset,
                  &progressbar,
                  &tx_view});

    options_bitrate.set_selected_index(bitrate_);
    options_type.set_selected_index(type_);
    options_function.set_selected_index(function_);
    options_polarity.set_selected_index(polarity_);
    buffer = truncate(buffer, MAX_POCSAG_LENGTH);

    // The last address used here or received by POCSAG RX, whichever came later. It is 0
    // when RX got nothing or the memory was cleared, then use the one from the settings.
    const auto last_address = persistent_memory::pocsag_last_address();
    field_address.set_value(last_address ? last_address : address_);

    options_type.on_change = [this](size_t, int32_t i) {
        if (i == 2)
            options_function.set_selected_index(3);
    };

    button_message.on_select = [this, &nav](Button&) {
        this->on_set_text(nav);
    };

    button_load.on_select = [this](Button&) {
        on_load_preset();
    };

    button_save.on_select = [this](Button&) {
        on_save_preset();
    };

    tx_view.on_edit_frequency = [this, &nav]() {
        auto new_view = nav.push<FrequencyKeypadView>(transmitter_model.target_frequency());
        new_view->on_changed = [this](rf::Frequency f) {
            transmitter_model.set_target_frequency(f);
            save_settings();
        };
    };

    tx_view.on_start = [this]() {
        save_settings();
        if (start_tx())
            tx_view.set_transmitting(true);
    };

    tx_view.on_stop = [this]() {
        tx_view.set_transmitting(false);
        transmitter_model.disable();
    };
}

} /* namespace ui::external_app::pocsag_tx */

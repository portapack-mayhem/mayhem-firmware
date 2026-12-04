/*
 * Copyright (C) 2026 Mayhem firmware contributors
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

#include "ui_dab.hpp"
#include "dab/dab_fec.hpp"

#include "audio.hpp"
#include "baseband_api.hpp"
#include "portapack.hpp"
#include "portapack_persistent_memory.hpp"
#include "string_format.hpp"

#include <cstring>

using namespace portapack;

namespace ui::external_app::dab_rx {

namespace {

/* field_block's value for a block name (Band III then L-Band on PRALINE), or -1. */
int32_t block_value(const char* name) {
#ifdef PRALINE
    const auto band_iii = dab::band_iii_blocks();
    for (size_t i = 0; i < band_iii.count; i++)
        if (std::strcmp(band_iii.items[i].name, name) == 0)
            return static_cast<int32_t>(i);
    const auto l_band = dab::l_band_blocks();
    for (size_t i = 0; i < l_band.count; i++)
        if (std::strcmp(l_band.items[i].name, name) == 0)
            return static_cast<int32_t>(band_iii.count + i);
#else
    char blk[4];
    for (size_t i = 0; i < dab::kBandIiiCount; i++) {
        dab::band_iii_block(i, blk);
        if (std::strcmp(blk, name) == 0)
            return static_cast<int32_t>(i);
    }
#endif
    return -1;
}

#ifndef PRALINE
/* Tiny stack-buffer formatters: avoids std::string +/-/resize and linker stubs. */
char* put_str(char* p, const char* s) {
    while (*s)
        *p++ = *s++;
    return p;
}

char* put_uint(char* p, uint32_t v, size_t width = 0) {
    char tmp[10];
    size_t n = 0;
    do {
        tmp[n++] = static_cast<char>('0' + (v % 10));
        v /= 10;
    } while (v != 0);
    while (n < width)
        *p++ = ' ', --width;
    while (n > 0)
        *p++ = tmp[--n];
    return p;
}

__attribute__((noinline)) void set_text(Text& t, const char* s) {
    t.set(s);
}
#endif

}  // namespace

DabView::DabView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_dab);

    /* Unset, the codec keeps the previous app's rate. 48 kHz is the 24 kHz
     * AAC core doubled by dab::AudioRing. Set before start(), which unmutes. */
    audio::set_rate(audio::Rate::Hz_48000);

    audio::output::start();

    add_children({&labels,
                  &field_frequency,
                  &field_rf_amp,
                  &field_lna,
                  &field_vga,
#ifdef PRALINE
                  &rssi,
#endif
                  &field_volume,
                  &field_block,
                  &field_service,
                  &text_dls,
                  &text_quality});

    for (size_t row = 0; row < kServiceRows; row++) {
        service_rows_[row].set_parent_rect({UI_POS_X(0), UI_POS_Y(5 + static_cast<int>(row)), UI_POS_WIDTH_REMAINING(0), 16});
        add_child(&service_rows_[row]);
    }

#ifdef PRALINE
    add_children({&check_list, &slide_view_});
    slide_view_.hidden(true);
    check_list.on_select = [this](Checkbox&, bool shown) {
        this->show_list(shown);
    };
    check_list.set_value(list_shown_);
#endif

    /* A value indexes Band III then L-Band end to end, as tune_block() decodes it.
     * Whole option_t values: emplace_back(const char*, int) would instantiate a
     * template the firmware lacks, and the linker places it there, not in the app. */
    OptionsField::options_t options;
#ifdef PRALINE
    const auto band_iii = dab::band_iii_blocks();
    for (size_t i = 0; i < band_iii.count; i++)
        options.emplace_back(OptionsField::option_t{band_iii.items[i].name, static_cast<int32_t>(i)});

    const auto l_band = dab::l_band_blocks();
    for (size_t i = 0; i < l_band.count; i++)
        options.emplace_back(OptionsField::option_t{l_band.items[i].name, static_cast<int32_t>(band_iii.count + i)});
#else
    char blk[4];
    for (size_t i = 0; i < dab::kBandIiiCount; i++) {
        dab::band_iii_block(i, blk);
        options.emplace_back(OptionsField::option_t{blk, static_cast<int32_t>(i)});
    }
#endif

    field_block.set_options(std::move(options));

    field_block.on_change = [this](size_t, OptionsField::value_t v) {
        this->tune_block(static_cast<size_t>(v));
    };

    field_service.on_change = [this](size_t, OptionsField::value_t v) {
        if (!rebuilding_services_)
            this->select_service(static_cast<size_t>(v));
    };

    /* Tuned by hand: another multiplex, or none, so the list is not this one's. */
    field_frequency.updated = [this](rf::Frequency) {
        if (tuning_block_)
            return;
        database_.clear();
        parser_.reset_counters();
        search_frames_ = 0;
        stop_audio();
        pending_sid_ = 0;
        refresh();
    };

    /* DAB mode I's native rate. The passband sits a quarter rate off centre;
     * open the analogue filter to fit it. */
#ifdef PRALINE
    receiver_model.set_wide_lpf_enabled(true);
#else
    receiver_model.set_baseband_bandwidth(3500000);
#endif
    receiver_model.set_sampling_rate(2048000);
    /* Again after settings_ loaded rx_dab.ini, which can hold the mode of the
     * app before: an audio mode would set the codec to 24 or 12 kHz and send
     * the baseband its configuration, SpectrumAnalysis would tune to the
     * block's centre. */
    receiver_model.set_modulation(ReceiverModel::Mode::Capture);
    receiver_model.enable();

    int32_t start = block_value(block_name_.c_str());
#ifdef PRALINE
    if (start < 0)
        start = block_value("11C");
    /* Always tune, also when the block is the first option (5A), which
     * set_by_value() would leave without calling on_change. Values are indices. */
    if (start >= 0)
        field_block.set_selected_index(static_cast<size_t>(start), true);
#else
    if (start < 0)
        start = 28;  /* 11C */
    field_block.set_selected_index(static_cast<size_t>(start), true);
#endif

    refresh();
}

DabView::~DabView() {
    audio::output::stop();
    receiver_model.disable();
#ifdef PRALINE
    receiver_model.set_wide_lpf_enabled(false);
#endif
    baseband::shutdown();
}

void DabView::focus() {
    field_block.focus();
}

void DabView::tune_block(size_t table_index) {
#ifdef PRALINE
    const auto band_iii = dab::band_iii_blocks();
    const auto l_band = dab::l_band_blocks();

    const dab::Block* block = nullptr;
    if (table_index < band_iii.count)
        block = &band_iii.items[table_index];
    else if (table_index - band_iii.count < l_band.count)
        block = &l_band.items[table_index - band_iii.count];

    if (block == nullptr)
        return;
    const char* name = block->name;
    const uint32_t freq_hz = block->frequency_hz;
#else
    if (table_index >= dab::kBandIiiCount)
        return;
    char blk[4];
    const uint32_t freq_hz = dab::band_iii_block(table_index, blk);
    const char* name = blk;
#endif
    block_name_ = name;

    /* A new block is a new multiplex: the old list is wrong, not stale. */
    database_.clear();
    parser_.reset_counters();
    fib_error_rate_ = dab::kFibsPerFrame;
    search_frames_ = 0;
    stop_audio();
    pending_sid_ = station_sid_;

    receiver_model.set_target_frequency(freq_hz);
    tuning_block_ = true;
    field_frequency.set_value(freq_hz);
    tuning_block_ = false;

    refresh();
}

void DabView::on_fib(const uint8_t* fib) {
    parser_.parse_fib(fib, database_);

    /* After a reconfiguration the old layout decodes to noise rather than an
     * error, so audio stops and the list is rebuilt. */
    if (database_.reconfiguration_pending()) {
        database_.acknowledge_reconfiguration();

        stop_audio();
        database_.clear();
        search_frames_ = 0;
        /* Play the same station again once the new layout is in. */
        pending_sid_ = station_sid_;
    }
}

/* Data services (EPG, slideshow carousels) have 32-bit service IDs; audio
 * services have 16-bit ones (EN 300 401 6.3.1). */
bool DabView::is_data_service(const dab::DabService& service) {
    return service.sid > 0xFFFF;
}

/* Mirrors the checks in the baseband's on_message(): a subchannel it refuses
 * leaves the FIC locked and the engagement never releases. */
bool DabView::fits_image(const dab::DabService& service) {
    constexpr uint16_t kMaxSubchannelCu = dab::kMaxCodedBitsPerCif / dab::kBitsPerCu;
    if (service.size_cu > kMaxSubchannelCu)
        return false;
    if (!dab::subchannel_placement_ok(service.start_cu, service.size_cu))
        return false;
    dab::ProtectionProfile profile{};
    profile.kind = dab::ProtectionKind::Eep;
    profile.level = service.protection.level;
    profile.option_b = service.protection.option_b;
    const uint32_t bits = dab::eep_subchannel_bits(service.size_cu, profile);
    return bits != 0 && bits <= dab::kMaxPayloadBitsPerCif;
}

/* A row that cannot play. The station already picked stays picked: every
 * release makes the baseband re-acquire (DAB_REACQ bit 2), so scrolling past
 * a "-" row would throw a working lock away. */
void DabView::refuse(const char* why) {
    if (!engage_.wanted())
        stop_audio();
    set_message(why);
}

void DabView::stop_audio() {
    /* Back to FIC only. The baseband restarts acquisition, so half-assembled
     * PAD is meaningless. */
    audio_selected_ = false;
    engage_.drop();
    selected_sid_ = 0;
#ifdef PRALINE
    xpad_.reset();
    dls_.reset();
    follow_slides(0);
#endif
    set_message("");
    baseband::set_dab_subchannel(0, 0, 0, false, false);
}

void DabView::select_service(size_t index) {
    if (index >= database_.service_count())
        return;

    const auto& service = database_.services()[index];
    pending_sid_ = 0;
    if (!service.is_playable()) {
        if (!service.has_audio_component) {
#ifdef PRALINE
            refuse("data service, no audio");
#else
            refuse("data only");
#endif
            return;
        }
#ifdef PRALINE
        refuse(service.has_label() ? "waiting for subchannel" : "waiting for label");
#else
        refuse("waiting...");
#endif
        pending_sid_ = service.sid;
        return;
    }

    /* The baseband would refuse it silently, which looks like a dead receiver. */
    if (!fits_image(service)) {
#ifdef PRALINE
        refuse(dab::subchannel_placement_ok(service.start_cu, service.size_cu) ? "too wide for this image"
                                                                               : "subchannel placement unsupported");
#else
        refuse("unsupported");
#endif
        return;
    }

    /* Until ASCTy arrives is_dab_plus reads false, and a DAB+ subchannel
     * engaged as classic DAB is decoded at full cost and discarded. */
    if (service.ascty == dab::kAsctyUnknown) {
#ifdef PRALINE
        refuse("waiting for component type");
#else
        refuse("waiting...");
#endif
        pending_sid_ = service.sid;
        return;
    }

    if (!service.is_dab_plus) {
#ifdef PRALINE
        refuse("DAB (MP2) not supported");
#else
        refuse("MP2 unsupported");
#endif
        return;
    }

    const Target target{service.start_cu, service.size_cu, service.protection.level,
                        service.protection.option_b, service.is_dab_plus};
    /* Back onto the playing station: re-sending would flush the deinterleaver,
     * superframe and decoder (half a second of silence) and lose the DLS text. */
    if (engage_.engaged() && service.sid == selected_sid_ && target == target_) {
#ifdef PRALINE
        set_message(dls_.text());
#else
        set_message("");
#endif
        return;
    }

    selected_sid_ = service.sid;
    station_sid_ = service.sid;
    audio_selected_ = true;

#ifdef PRALINE
    xpad_.reset();
    dls_.reset();
    follow_slides(service.sid);
#endif
    set_message("");

    target_ = target;
    /* On a working lock the baseband swaps the subchannel without
     * re-acquiring; otherwise manage_engagement() waits for the lock. */
    if (engage_.want() == dab::Engagement::Action::Engage)
        engage_target();
    else
        set_message("tuning...");
}

void DabView::engage_target() {
#ifdef PRALINE
    if (message_ == "tuning..." || message_ == "signal lost, retrying")
        set_message("");
#else
    set_message("");
#endif
    silent_frames_ = 0;
    baseband::set_dab_subchannel(target_.start_cu, target_.size_cu, target_.level,
                                 target_.option_b, target_.dab_plus,
                                 static_cast<uint32_t>(receiver_model.target_frequency()));
}

void DabView::release_target() {
    /* A dead constellation does not recover by itself. Releasing restarts
     * acquisition (DAB_REACQ bit 2); the pick is engaged again on lock. */
#ifdef PRALINE
    xpad_.reset();
    dls_.reset();
    /* The slide on show stays; a half-assembled one is dropped. */
    mot_.reset();
    slide_store_.set_station(selected_sid_);
#endif
    set_message("signal lost, retrying");
    baseband::set_dab_subchannel(0, 0, 0, false, false);
}

void DabView::manage_engagement(bool locked, uint16_t constellation_r4) {
    switch (engage_.on_frame(locked, constellation_r4, false)) {
        case dab::Engagement::Action::Engage:
            engage_target();
            break;
        case dab::Engagement::Action::Release:
            release_target();
            break;
        default:
            break;
    }
}

void DabView::retry_if_silent(uint16_t msc_state, uint8_t units_decoded) {
    if (!(msc_state & 1) || !engage_.engaged() || units_decoded != 0) {
        silent_frames_ = 0;
        return;
    }
    if (++silent_frames_ < kSilentRetryFrames)
        return;

    engage_target();
    /* Restart the warm-up and the loss window with it. */
    lost_state_ = 0;
    set_message("no audio, retrying");
}

#ifdef PRALINE
void DabView::on_pad(const uint8_t* data, size_t length) {
    xpad_.push_pad(data, length, *this);
}

void DabView::on_dls_group(const uint8_t* data, size_t length) {
    if (dls_.push_segment(data, length) && dls_.take_new_text()) {
        set_message(dls_.text());
    }
}

void DabView::on_mot_group(const uint8_t* data, size_t length) {
    slide_view_.on_slide(mot_.push_group(data, length, slide_store_));
}

/* A new station's slides: its saved one at once, the rest as they arrive. */
void DabView::follow_slides(uint32_t sid) {
    mot_.reset();
    slide_store_.set_station(sid);
    slide_view_.set_station(sid);
}

void DabView::show_list(bool shown) {
    list_shown_ = shown;
    slide_view_.hidden(shown);
    for (auto& row : service_rows_)
        row.hidden(!shown);
}
#endif

void DabView::refresh_service_options() {
    const size_t count = database_.service_count();

    /* Labels (FIG 1/1) arrive after the services (FIG 0/2), so the count
     * alone would freeze the dropdown on "(no label)". */
    uint32_t signature = static_cast<uint32_t>(count);
#ifdef PRALINE
    for (size_t i = 0; i < count; i++) {
        const char* label = database_.services()[i].label;
        for (const char* c = label; *c != '\0'; ++c)
            signature = signature * 31u + static_cast<uint8_t>(*c);

        /* Placement, ASCTy and protection arrive later still and change the mark. */
        signature = signature * 31u + database_.services()[i].size_cu;
        signature = signature * 31u + database_.services()[i].start_cu;
        signature = signature * 31u + database_.services()[i].ascty;
        signature = signature * 31u + database_.services()[i].protection.level;
        signature = signature * 31u + (database_.services()[i].protection.option_b ? 1u : 0u);
        signature = signature * 31u + (database_.services()[i].is_playable() ? 1u : 0u);
    }
#else
    const auto* raw = reinterpret_cast<const uint8_t*>(database_.services());
    for (size_t i = 0; i < count * sizeof(dab::DabService); ++i)
        signature = signature * 31u + raw[i];
#endif

    if (count == service_options_count_ && signature == service_label_signature_)
        return;

    service_label_signature_ = signature;

    OptionsField::options_t options;
    for (size_t i = 0; i < count; i++) {
        const auto& service = database_.services()[i];
        /* Skip data services and what this image can never play (the rows
         * still show those); what is not playable yet stays, marked "-". */
        if (is_data_service(service) || (service.is_playable() && !fits_image(service)))
            continue;
#ifdef PRALINE
        std::string name = service.has_label() ? std::string(service.label) : std::string("(no label)");
        if (!service.is_playable())
            name += " -";
        else if (service.ascty != dab::kAsctyUnknown && !service.is_dab_plus)
            name += " (mp2)";
        options.emplace_back(std::move(name), static_cast<int32_t>(i));
#else
        char buf[28];
        char* p = put_str(buf, service.has_label() ? service.label : "(no label)");
        if (!service.is_playable())
            p = put_str(p, " -");
        else if (service.ascty != dab::kAsctyUnknown && !service.is_dab_plus)
            p = put_str(p, " (mp2)");
        *p = '\0';
        options.emplace_back(OptionsField::option_t{buf, static_cast<int32_t>(i)});
#endif
    }

    service_options_count_ = count;
    picker_count_ = options.size();

    rebuilding_services_ = true;
    field_service.set_options(std::move(options));

    /* The pick's index may have moved as the list filled in. */
    const uint32_t shown_sid = pending_sid_ ? pending_sid_ : audio_selected_ ? selected_sid_
                                                                             : 0;
    size_t pending_index = SIZE_MAX;
    for (size_t i = 0; shown_sid != 0 && i < count; i++) {
        if (database_.services()[i].sid == shown_sid) {
            field_service.set_by_value(static_cast<int32_t>(i));
            if (pending_sid_)
                pending_index = i;
            break;
        }
    }
    rebuilding_services_ = false;

    /* The list changed, so the waiting pick may be complete now. */
    if (pending_index != SIZE_MAX) {
        const auto& service = database_.services()[pending_index];
        if (service.is_playable() && service.ascty != dab::kAsctyUnknown)
            select_service(pending_index);
    }
}

#ifdef PRALINE
namespace {
/* round(10^(k/10)) for k = 1..48: a power ratio's dB by counting. */
constexpr uint16_t kDbSteps[] = {1, 2, 2, 3, 3, 4, 5, 6, 8, 10, 13, 16, 20, 25, 32, 40,
                                 50, 63, 79, 100, 126, 158, 200, 251, 316, 398, 501, 631, 794, 1000, 1259, 1585,
                                 1995, 2512, 3162, 3981, 5012, 6310, 7943, 10000, 12589, 15849, 19953, 25119, 31623, 39811, 50119, 63096};

uint8_t power_db(uint32_t ratio) {
    uint8_t db = 0;
    while (db < sizeof(kDbSteps) / sizeof(kDbSteps[0]) && ratio >= kDbSteps[db])
        ++db;
    return db;
}
}  // namespace

void DabView::note_stereo(uint32_t sid) {
    if (sid == 0 || is_stereo(sid))
        return;
    stereo_sids_[stereo_count_ % kStereoMemory] = static_cast<uint16_t>(sid);
    if (stereo_count_ < 0xFF)
        ++stereo_count_;
}

bool DabView::is_stereo(uint32_t sid) const {
    const size_t n = stereo_count_ < kStereoMemory ? stereo_count_ : kStereoMemory;
    for (size_t i = 0; i < n; i++) {
        if (stereo_sids_[i] == static_cast<uint16_t>(sid))
            return true;
    }
    return false;
}

void DabView::account_quality(bool locked, uint16_t null_dip_ratio, uint16_t msc_state, uint8_t dry) {
    /* Stereo is not a new station: the loss window must not restart. */
    msc_state &= static_cast<uint16_t>(~kMscStereo);
    locked_ = locked;
    /* The null carries no signal, so reference over null power is (S+N)/N.
     * Smoothed over ~16 frames: a frame whose null was missed reads ~7. */
    if (locked && null_dip_ratio) {
        const int32_t db16 = power_db(null_dip_ratio) * 16;
        snr16_ = snr16_ ? static_cast<uint16_t>(snr16_ + (db16 - snr16_) / 16) : static_cast<uint16_t>(db16);
    }
    if (!(msc_state & 1)) {
        if (warm_ && (message_ == "warming up..." || message_ == "no audio, retrying"))
            set_message("");
        lost_state_ = 0;
        warm_ = false;
        return;
    }
    if (msc_state != lost_state_) {
        lost_state_ = msc_state;
        for (auto& d : lost_dry_)
            d = 0;
        lost_bucket_ = 0;
        lost_full_ = 0;
        lost_frames_ = 0;
        warm_ = true;
        warm_frames_ = 0;
        warm_flow_ = 0;
        if (message_.empty())
            set_message("warming up...");
        return;
    }
    if (warm_) {
        warm_flow_ = dry == 0 ? static_cast<uint8_t>(warm_flow_ + 1) : 0;
        if (warm_flow_ >= kWarmFlowFrames || ++warm_frames_ >= kWarmMaxFrames) {
            warm_ = false;
            if (message_ == "warming up..." || (warm_flow_ >= kWarmFlowFrames && message_ == "no audio, retrying"))
                set_message("");
        }
        return;
    }
    lost_dry_[lost_bucket_] = static_cast<uint16_t>(lost_dry_[lost_bucket_] + dry);
    if (++lost_frames_ >= kLostBucketFrames) {
        lost_frames_ = 0;
        lost_bucket_ = static_cast<uint8_t>((lost_bucket_ + 1) % kLostBuckets);
        lost_dry_[lost_bucket_] = 0;
        if (lost_full_ < kLostBuckets - 1)
            ++lost_full_;
    }
}
#endif

void DabView::on_status(const DabStatusMessage& m) {
    const bool locked = m.sync == DabStatusMessage::Sync::Locked;
    fib_error_rate_ = m.fib_errors;

    manage_engagement(locked, m.constellation_r4);
    retry_if_silent(m.msc_state, m.units_decoded);
#ifdef PRALINE
    if ((m.msc_state & kMscStereo) && m.units_decoded)
        note_stereo(selected_sid_);
    account_quality(locked, m.null_dip_ratio, m.msc_state, m.audio_dry);
#else
    locked_ = locked;
    lost_state_ = m.msc_state;
    if (locked && m.null_dip_ratio) {
        const int32_t db16 = (3 * (31 - __builtin_clz(m.null_dip_ratio))) * 16;
        snr16_ = snr16_ ? static_cast<uint16_t>(snr16_ + (db16 - snr16_) / 16) : static_cast<uint16_t>(db16);
    }
#endif
    if (search_frames_ < 0xFFFF)
        ++search_frames_;

    refresh();
}

#ifdef PRALINE
void DabView::set_message(const std::string& text) {
    if (text == message_)
        return;
    message_ = text;
    message_offset_ = 0;
    message_hold_ = kMessageHold;
    render_message();
}

/* One line under the Rx line; text longer than it scrolls, pausing at the
 * start of each pass. Called every status (~10 a second). */
void DabView::render_message() {
    const size_t columns = static_cast<size_t>(text_dls.parent_rect().width()) / 8;
    if (message_.size() <= columns) {
        text_dls.set(message_);
        return;
    }
    const std::string loop = message_ + "   ";
    if (message_hold_ > 0) {
        --message_hold_;
    } else if (++message_tick_ >= kMessageTicksPerChar) {
        message_tick_ = 0;
        message_offset_ = (message_offset_ + 1) % loop.size();
        if (message_offset_ == 0)
            message_hold_ = kMessageHold;
    }
    text_dls.set((loop + loop).substr(message_offset_, columns));
}
#else
void DabView::set_message(const char* text) {
    if (text == message_)
        return;
    message_ = text;
    set_text(text_dls, text);
}
#endif

void DabView::refresh() {
#ifdef PRALINE
    render_message();
#endif
    refresh_service_options();

    /* Fixed width, field by field, so nothing moves as the numbers change:
     *   "28dB Lost:   0.3%"   a station playing
     *   "28dB Lost:   warm"   picked, deinterleaver still filling
     *   "28dB FIB:    9/12"   no station: FIBs failed of 12 */
#ifdef PRALINE
    std::string quality = locked_ ? to_string_dec_uint((snr16_ + 8) / 16, 2) + "dB " : std::string("--dB ");
    if (lost_state_ & 1) {
        if (warm_) {
            quality += "Lost:   warm ";
        } else {
            uint32_t dry = 0;
            for (const auto d : lost_dry_)
                dry += d;
            const uint32_t frames = static_cast<uint32_t>(lost_full_) * kLostBucketFrames + lost_frames_;
            uint32_t permille = frames ? dry * 1000 / (frames * kTransfersPerFrame) : 0;
            if (permille > 1000)
                permille = 1000;
            quality += "Lost: " + to_string_dec_uint(permille / 10, 3) + "." + to_string_dec_uint(permille % 10) + "% ";
        }
    } else {
        quality += "FIB:   " + to_string_dec_uint(fib_error_rate_, 2) + "/12 ";
    }
    text_quality.set(quality);
#else
    char qbuf[36];
    char* qp = locked_ ? put_uint(qbuf, (snr16_ + 8) / 16, 2) : put_str(qbuf, "--");
    qp = put_str(qp, "dB ");
    if (lost_state_ & 1) {
        qp = put_str(qp, "Audio OK  ");
    } else {
        qp = put_str(qp, "FIB:");
        qp = put_uint(qp, fib_error_rate_, 2);
        qp = put_str(qp, "/12 ");
    }
    *qp = '\0';
    set_text(text_quality, qbuf);
#endif

    /* Marker for the picked station, name, then "+" for DAB+ ("S+" once heard
     * in stereo, "X" if this image cannot play it) and the bit rate
     * right-aligned at the edge:
     *   ">Station name           S+  96k" */
    const size_t columns = static_cast<size_t>(service_rows_[0].parent_rect().width()) / 8;
#ifdef PRALINE
    constexpr size_t kTail = 7;
#else
    constexpr size_t kTail = 6;
#endif
    const size_t name_width = columns > kTail ? columns - kTail : 0;
    /* Rows are the audio services only; `focus` is a database index and
     * `focus_row` its position among them. */
    uint16_t shown[dab::kMaxServices];
    size_t count = 0;
    const size_t focus = picker_count_ ? static_cast<size_t>(field_service.selected_index_value()) : SIZE_MAX;
    size_t focus_row = SIZE_MAX;
    for (size_t i = 0; i < database_.service_count() && count < dab::kMaxServices; i++) {
        if (is_data_service(database_.services()[i]))
            continue;
        if (i == focus)
            focus_row = count;
        shown[count++] = static_cast<uint16_t>(i);
    }
    if (focus_row != SIZE_MAX) {
        if (focus_row < list_top_)
            list_top_ = focus_row;
        else if (focus_row >= list_top_ + kServiceRows)
            list_top_ = focus_row - kServiceRows + 1;
    }
    if (list_top_ + kServiceRows > count)
        list_top_ = (count > kServiceRows) ? count - kServiceRows : 0;

    /* An empty list says what it is waiting for; 96 ms a report. */
#ifdef PRALINE
    std::string waiting[2]{};
    if (count == 0) {
        const bool found = database_.has_ensemble_id();
        waiting[0] = std::string(found ? " Reading station list... " : " Searching for signal... ") +
                     to_string_dec_uint(search_frames_ * 96u / 1000u) + "s";
        if (!found && search_frames_ >= kAntennaHintFrames)
            waiting[1] = " Check antenna and block";
    }

    for (size_t row = 0; row < kServiceRows; row++) {
        if (list_top_ + row >= count) {
            service_rows_[row].set(row < 2 ? waiting[row] : std::string());
            continue;
        }

        const size_t index = shown[list_top_ + row];
        const auto& service = database_.services()[index];

        std::string line = (index == focus) ? ">" : " ";
        line += service.has_label() ? std::string(service.label) : std::string("(no label)");
        line.resize(name_width, ' ');

        if (service.has_subchannel()) {
            const bool mp2 = service.ascty != dab::kAsctyUnknown && !service.is_dab_plus;
            line += (!fits_image(service) || mp2) ? " X "
                    : service.is_dab_plus         ? (is_stereo(service.sid) ? "S+ " : " + ")
                                                  : "   ";
            line += to_string_dec_uint(service.bitrate / 1000, 3) + "k";
        } else {
            line += "      -";
        }

        service_rows_[row].set(line);
    }
#else
    char line[64];
    const size_t safe_name_width = (name_width < sizeof(line) - 12) ? name_width : (sizeof(line) - 12);
    for (size_t row = 0; row < kServiceRows; row++) {
        const char* out = "";
        if (list_top_ + row >= count) {
            if (count == 0 && row == 0) {
                char* p = put_str(line, database_.has_ensemble_id() ? " Reading... " : " Searching... ");
                p = put_uint(p, search_frames_ * 96u / 1000u);
                *p++ = 's';
                *p = '\0';
                out = line;
            } else if (count == 0 && row == 1 && !database_.has_ensemble_id() && search_frames_ >= kAntennaHintFrames) {
                out = " Check antenna";
            }
        } else {
            const size_t index = shown[list_top_ + row];
            const auto& service = database_.services()[index];

            line[0] = (index == focus) ? '>' : ' ';
            const char* lbl = service.has_label() ? service.label : "(no label)";
            size_t pos = 1;
            while (pos < safe_name_width && *lbl)
                line[pos++] = *lbl++;
            while (pos < safe_name_width)
                line[pos++] = ' ';
            char* p = line + pos;

            if (service.has_subchannel()) {
                const bool mp2 = service.ascty != dab::kAsctyUnknown && !service.is_dab_plus;
                p = put_str(p, (!fits_image(service) || mp2) ? "X " : service.is_dab_plus ? "+ " : "  ");
                p = put_uint(p, service.bitrate / 1000, 3);
                *p++ = 'k';
            } else {
                p = put_str(p, "     -");
            }
            *p = '\0';
            out = line;
        }
        set_text(service_rows_[row], out);
    }
#endif
}

} /* namespace ui::external_app::dab_rx */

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

/* DAB/DAB+ receiver: tunes a Band III or L-Band block, decodes the FIC, lists
 * the ensemble's services and plays a picked DAB+ service. The M4 does
 * acquisition, FFT, Viterbi, CRC and audio decoding; this view is protocol
 * and presentation. */

#ifndef __UI_DAB_H__
#define __UI_DAB_H__

#include "ui_navigation.hpp"
#include "ui_receiver.hpp"
#include "ui_freq_field.hpp"
#ifdef PRALINE
#include "ui_rssi.hpp"
#endif

#include "app_settings.hpp"
#include "file_path.hpp"
#include "radio_state.hpp"

#include "dab_si.hpp"
#ifdef PRALINE
#include "dab_pad.hpp"
#include "dab_sls.hpp"
#include "ui_dab_slide.hpp"
#endif

#include <cstdint>
#include <string>

namespace ui::external_app::dab_rx {

#ifdef PRALINE
class DabView : public View, private dab::XpadSink {
#else
class DabView : public View {
#endif
   public:
    DabView(NavigationView& nav);
    ~DabView();

    DabView(const DabView& other) = delete;
    DabView& operator=(const DabView& other) = delete;

    void focus() override;

    std::string title() const override { return "DAB+ RX"; }

   private:
    static constexpr size_t kServiceRows = 12;

    void tune_block(size_t table_index);
    void on_fib(const uint8_t* fib);
#ifdef PRALINE
    void on_pad(const uint8_t* data, size_t length);
#endif
    void on_status(const DabStatusMessage& m);
    void refresh();
#ifdef PRALINE
    void set_message(const std::string& text);
    void render_message();
#else
    void set_message(const char* text);
#endif
    void refresh_service_options();
    void select_service(size_t index);
    void stop_audio();
    void refuse(const char* why);
    static bool fits_image(const dab::DabService& service);
    static bool is_data_service(const dab::DabService& service);
    void engage_target();
    void release_target();
    void manage_engagement(bool locked, uint16_t constellation_r4);
    void retry_if_silent(uint16_t msc_state, uint8_t units_decoded);

#ifdef PRALINE
    void on_dls_group(const uint8_t* data, size_t length) override;
    /* Slideshow: assembled on the SD card, no whole slide in RAM. */
    void on_mot_group(const uint8_t* data, size_t length) override;
    void follow_slides(uint32_t sid);
    void show_list(bool shown);
#endif

    NavigationView& nav_;

    /* A placeholder until field_block tunes a block. Capture: tuned a
     * quarter rate off the block like the audio modes, which the baseband
     * expects, but without an audio demodulator touching the codec. */
    RxRadioState radio_state_{
        225648000 /* frequency */,
#ifdef PRALINE
        1750000 /* bandwidth, the MAX2831 floor and above DAB's 1.536 MHz */,
#else
        3500000 /* bandwidth: fits DAB's 1.536 MHz shifted by fs/4 = 512 kHz */,
#endif
        dab::kSampleRate /* 2.048 Msps, DAB mode I native */,
        ReceiverModel::Mode::Capture};

    /* Persisted: declared before settings_, which binds their addresses. */
    /* By name, so a change to the band tables cannot shift it. */
    std::string block_name_{"11C"};
    /* The last station engaged, started again once a tuned block lists it. */
    uint32_t station_sid_{0};
#ifdef PRALINE
    /* The station list, or the station's slide in its place. */
    bool list_shown_{true};
#endif

    app_settings::SettingsManager settings_{
        "rx_dab",
        app_settings::Mode::RX,
        {
            {"block"sv, &block_name_},
            {"station"sv, &station_sid_},
#ifdef PRALINE
            {"list"sv, &list_shown_},
#endif
        }};

    dab::FigParser parser_{};
    dab::EnsembleDatabase database_{};
#ifdef PRALINE
    dab::XpadParser xpad_{};
    dab::DlsAssembler dls_{};
    dab::MotAssembler mot_{};
    SlideFileStore slide_store_{};
#endif

    uint8_t fib_error_rate_{0};

    /* The Rx line: null depth as an SNR and, while a station plays, the share
     * of audio concealed over the last ~10 s (the baseband's dry-transfer
     * count, 144 transfers a frame). Counting starts after 1 s of flowing audio
     * (the deinterleaver fill is not a loss) or after 15 s regardless. */
#ifdef PRALINE
    void account_quality(bool locked, uint16_t null_dip_ratio, uint16_t msc_state, uint8_t dry);
    /* Stations heard decoding in stereo, marked "S+" in the list: a station's
     * channel mode is in its audio superframes, not in the FIC. */
    static constexpr uint16_t kMscStereo = 1u << 2;
    static constexpr size_t kStereoMemory = 32;
    void note_stereo(uint32_t sid);
    bool is_stereo(uint32_t sid) const;
    std::array<uint16_t, kStereoMemory> stereo_sids_{};
    uint8_t stereo_count_{0};
    static constexpr size_t kLostBuckets = 11;
    static constexpr uint16_t kLostBucketFrames = 10;
    static constexpr uint32_t kTransfersPerFrame = 144;
    static constexpr uint8_t kWarmFlowFrames = 10;
    static constexpr uint16_t kWarmMaxFrames = 156;
    uint16_t lost_dry_[kLostBuckets]{};
    uint8_t lost_bucket_{0};
    uint8_t lost_full_{0};
    uint16_t lost_frames_{0};
    uint16_t lost_state_{0};
    uint16_t warm_frames_{0};
    uint8_t warm_flow_{0};
    bool warm_{false};
#else
    uint16_t lost_state_{0};
#endif
    bool locked_{false};
    uint16_t snr16_{0};

    /* A subchannel can come back from a lost lock demodulating noise while the
     * FIC is fine; only a reconfigure clears it. A healthy start decodes its
     * first unit within ~40 reports. */
    static constexpr uint8_t kSilentRetryFrames = 48;
    uint8_t silent_frames_{0};

    /* Reports since the block was tuned, for the empty list's status line. */
    static constexpr uint16_t kAntennaHintFrames = 160;
    uint16_t search_frames_{0};

    size_t service_options_count_{0};
    uint32_t service_label_signature_{0};
    uint32_t selected_sid_{0};
    bool audio_selected_{false};
    /* A pick refused while its service was still arriving; engaged once it can play. */
    uint32_t pending_sid_{0};
    /* tune_block() setting field_frequency, not the user. */
    bool tuning_block_{false};

    /* The pick, held to engage once locked and again after a lost lock.
     * audio_selected_: the user wants it; engage_.engaged(): the baseband is
     * decoding it. */
    struct Target {
        uint16_t start_cu{0};
        uint16_t size_cu{0};
        uint8_t level{0};
        bool option_b{false};
        bool dab_plus{false};

        bool operator==(const Target& o) const {
            return start_cu == o.start_cu && size_cu == o.size_cu && level == o.level &&
                   option_b == o.option_b && dab_plus == o.dab_plus;
        }
    };
    Target target_{};
    dab::Engagement engage_{dab::kEngageDefaults};

    /* Rebuilding field_service fires on_change; without this guard every new
     * service would reconfigure the baseband and restart the audio. */
    bool rebuilding_services_{false};

    /* First service shown; the list scrolls to keep the picked one in view. */
    size_t list_top_{0};
    /* field_service may be empty, and reading its value then indexes past
     * its options. */
    size_t picker_count_{0};

#ifdef PRALINE
    std::string message_{};
    size_t message_offset_{0};
    uint8_t message_tick_{0};
    uint8_t message_hold_{0};
    static constexpr uint8_t kMessageTicksPerChar = 3;
    static constexpr uint8_t kMessageHold = 20;
#else
    const char* message_{""};
#endif

    Labels labels{
        {{UI_POS_X(0), UI_POS_Y(2)}, "BLK:", Theme::getInstance()->fg_light->foreground},
        {{UI_POS_X(0), UI_POS_Y(3)}, "Rx:", Theme::getInstance()->fg_light->foreground},
    };

    RxFrequencyField field_frequency{
        {UI_POS_X(0), UI_POS_Y(0)},
        nav_};

    RFAmpField field_rf_amp{
        {UI_POS_X(13), UI_POS_Y(0)}};
    LNAGainField field_lna{
        {UI_POS_X(15), UI_POS_Y(0)}};
    VGAGainField field_vga{
        {UI_POS_X(18), UI_POS_Y(0)}};

#ifdef PRALINE
    RSSI rssi{
        {UI_POS_X(21), UI_POS_Y(0), UI_POS_WIDTH_REMAINING(24), 4}};
#endif

    /* In the two columns the RSSI meter leaves free, as in other receivers:
     * this view starts the audio output, so it needs the control too. */
    AudioVolumeField field_volume{
        {screen_width - 2 * 8, UI_POS_Y(0)}};

    OptionsField field_block{
        {UI_POS_X(5), UI_POS_Y(2)},
        4,
        {}};

    OptionsField field_service{
        {UI_POS_X(11), UI_POS_Y(2)},
        19,
        {}};

#ifdef PRALINE
    /* 19 columns: the longest line is 18. A small checkbox draws its label
     * 2 px past the width it claims, so List sits a column in from the edge. */
    Text text_quality{
        {UI_POS_X(4), UI_POS_Y(3), UI_POS_WIDTH_REMAINING(11), 16},
        "-"};

    /* Unticked, the station's slide replaces the list. */
    Checkbox check_list{
        {UI_POS_X_RIGHT(7), UI_POS_Y(3)},
        4,
        "List",
        true};
#else
    Text text_quality{
        {UI_POS_X(4), UI_POS_Y(3), UI_POS_WIDTH_REMAINING(4), 16},
        "-"};
#endif

    /* Station text (DLS) and status messages; see render_message(). */
    Text text_dls{
        {UI_POS_X(0), UI_POS_Y(4), UI_POS_WIDTH_REMAINING(0), 16},
        ""};

    /* Default-constructed, placed by the constructor: rows 5 to 16. */
    std::array<Text, kServiceRows> service_rows_{};

#ifdef PRALINE
    /* Over the station rows when List is unticked. */
    SlideView slide_view_{{UI_POS_X(0), UI_POS_Y(5), UI_POS_WIDTH_REMAINING(0), static_cast<int>(kServiceRows) * 16}};
#endif

    MessageHandlerRegistration message_handler_fib{
        Message::ID::DabFib,
        [this](Message* const p) {
            const auto message = static_cast<const DabFibMessage*>(p);
            this->on_fib(message->payload.data());
        }};

#ifdef PRALINE
    MessageHandlerRegistration message_handler_pad{
        Message::ID::DabPad,
        [this](Message* const p) {
            const auto message = static_cast<const DabPadMessage*>(p);
            this->on_pad(message->payload.data(), message->length);
        }};
#endif

    MessageHandlerRegistration message_handler_status{
        Message::ID::DabStatus,
        [this](Message* const p) {
            this->on_status(*static_cast<const DabStatusMessage*>(p));
        }};
};

} /* namespace ui::external_app::dab_rx */

#endif /*__UI_DAB_H__*/

/*
 * Copyright (C) 2016 Jared Boone, ShareBrained Technology, Inc.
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

#include "baseband_api.hpp"
#include <cstring>

#include "audio.hpp"
#include "tonesets.hpp"
#include "dsp_iir_config.hpp"

#include "portapack_shared_memory.hpp"
#include "portapack_persistent_memory.hpp"

#include "core_control.hpp"
#ifdef PRALINE
#include "debug.hpp"
#endif

/* Set true to enable check for baseband messages getting stuck.
 * This implies the baseband thread is not dequeuing and has probably stalled.
 * NB: This check adds a small amout of overhead to the message sending code
 * and may impact application perf if it is sending a lot of messages. */
static constexpr bool check_for_message_hang = true;

using namespace portapack;

namespace baseband {

void run_prepared_image(const uint32_t m4_code, bool enforce_core_sync = true, const portapack::spi_flash::image_tag_t prepared_image_tag = portapack::spi_flash::image_tag_none);

static void send_message(const Message* const message) {
    // If message is only sent by this function via one thread, no need to check if
    // another message is present before setting new message.
    shared_memory.baseband_message = message;
    creg::m0apptxevent::assert_event();

    if constexpr (check_for_message_hang) {
#ifdef PRALINE
        /* Timeout: ~3 seconds at typical clock speeds */
        auto count = 200'000'000u;
#else
        auto count = UINT32_MAX;
#endif
        while (shared_memory.baseband_message && --count)
            /* spin */;

        if (count == 0)
#ifdef PRALINE
            chDbgPanic("BB Msg Timeout");
#else
            chDbgPanic("Baseband Send Fail");
#endif
    } else {
        while (shared_memory.baseband_message)
            /* spin */;
    }
}

void AMConfig::apply(const uint8_t squelch_level) const {
    apply((AMConfigureMessage::Zoom_waterfall)spectrum_decimation_factor, squelch_level);
}

void AMConfig::apply(const AMConfigureMessage::Zoom_waterfall spectrum_zoom, const uint8_t squelch_level) const {
    const AMConfigureMessage message{
        taps_6k0_decim_0,             // common FIR filter taps pre-decim_0 to all 6 x AM mod types.(AM-9K, AM-6K, USB, LSB, CW, AMFM-WFAX)
        decim_1,                      // var decim_1 FIR taps filter , variable values , to handle two spectrum decim factor 1 and 2 (zoom) and more APT LPF filtered .
        decim_2,                      // var decim_2 FIR taps filter , variable values, depending selected  AM mod(AM  9k / 6k and all rest AM modes)
        channel,                      // var channel FIR taps filter , variable values, depending selected  AM mode, each one different  (DSB-9K, DSB-6K, USB-3K, LSB-3K,CW,AMFM-WFAX)
        modulation,                   // var parameter . enum class Modulation : int32_t {DSB = 0, SSB = 1, SSB_FM = 2}
        audio_12k_iir_filter_config,  // var parameter , 300 Hz hpf all except Wefax (1.500Hz lpf)
        (size_t)spectrum_zoom,
        squelch_level};
    send_message(&message);
    audio::set_rate(audio::Rate::Hz_12000);
}

void NBFMConfig::apply(const uint8_t squelch_level) const {
    const NBFMConfigureMessage message{
        decim_0,
        decim_1,
        channel,
        2,
        deviation,
        audio_24k_hpf_300hz_config,
        audio_24k_deemph_300_6_config,
        squelch_level};
    send_message(&message);
    audio::set_rate(audio::Rate::Hz_24000);
}

void WFMConfig::apply(bool stereo) const {
    const WFMConfigureMessage message{
        decim_0,             // 	Dynamic array 24 taps : taps_200k_decim_0 , 	taps_180k_wfm_decim_0, taps_80k_wfm_decim_0
        decim_1,             // 	Dynamic array 16 taps : taps_200k_decim_1 or 	taps_180k_wfm_decim_1, taps_80k_wfm_decim_1
        taps_64_lp_156_198,  // Fixed channel audio filter 15khz
        75000,
        audio_48k_hpf_30hz_config,
        audio_48k_deemph_2122_6_config,
        stereo};
    send_message(&message);
    audio::set_rate(audio::Rate::Hz_48000);
}

void WFMAMConfig::apply() const {
    const WFMAMConfigureMessage message{
        decim_0,         // 	Fixed 24 taps array : taps_16k0_decim_0
        decim_1,         // Dynamic  32 taps array : taps_80k_wfmam_decim_1, 38k_wfmam
        taps_64_lp_bpf,  // Dynamic 64 taps array , to filter modulated DSB AM 2k4 carrier before demod. AM .(LPF / BPF)
        17000,           // NOAA satellite tx , FM deviation = +-17Khz.
        apt_audio_12k_notch_2k4_config,
        apt_audio_12k_lpf_2000hz_config};
    send_message(&message);
    audio::set_rate(audio::Rate::Hz_12000);
}

void set_tone(const uint32_t index, const uint32_t delta, const uint32_t duration) {
    shared_memory.bb_data.tones_data.tone_defs[index].delta = delta;
    shared_memory.bb_data.tones_data.tone_defs[index].duration = duration;
}

void set_tones_config(const uint32_t bw, const uint32_t pre_silence, const uint16_t tone_count, const bool dual_tone, const bool audio_out) {
    const TonesConfigureMessage message{
        bw,
        pre_silence,
        tone_count,
        dual_tone,
        audio_out};
    send_message(&message);
}

void kill_tone() {
    const TonesConfigureMessage message{
        0,
        0,
        0,
        false,
        false};
    send_message(&message);
}

void set_sstv_data(const uint8_t vis_code, const uint32_t pixel_duration, const uint8_t modulation) {
    const SSTVConfigureMessage message{
        vis_code,
        pixel_duration,
        modulation};
    send_message(&message);
}

void set_sstvrx_data(const uint8_t code, const uint8_t modulation) {
    const SSTVRXConfigureMessage message{
        code,
        modulation};
    send_message(&message);
}

#ifdef PRALINE
void set_dab_subchannel(const uint16_t start_cu, const uint16_t size_cu, const uint8_t protection_level, const bool protection_option_b, const bool is_dab_plus, const uint32_t carrier_hz) {
    const DabConfigureMessage message{
        start_cu,
        size_cu,
        protection_level,
        protection_option_b,
        is_dab_plus,
        carrier_hz};
    send_message(&message);

    /* Classic DAB carries MPEG Layer II at 48 kHz, which is what the decoder
     * produces; the codec has to be told before any audio arrives. */
    audio::set_rate(audio::Rate::Hz_48000);
}
#endif

void set_sstvrx_phase_slant(const int16_t phase, const int16_t slant) {
    const SSTVRXPhaseSlantMessage message{
        phase,
        slant};
    send_message(&message);
}

void set_afsk(const uint32_t baudrate, const uint32_t word_length, const uint32_t trigger_value, const bool trigger_word) {
    const AFSKRxConfigureMessage message{
        baudrate,
        word_length,
        trigger_value,
        trigger_word};
    send_message(&message);
}

void set_aprs(const uint32_t baudrate) {
    const APRSRxConfigureMessage message{
        baudrate};
    send_message(&message);
}

void set_btlerx(uint8_t channel_number) {
    const BTLERxConfigureMessage message{
        channel_number};
    send_message(&message);
}

void set_btletx(uint8_t channel_number, char* macAddress, char* advertisementData, uint8_t pduType) {
    const BTLETxConfigureMessage message{
        channel_number,
        macAddress,
        advertisementData,
        pduType};
    send_message(&message);
}

void set_nrf(const uint32_t baudrate, const uint32_t word_length, const uint32_t trigger_value, const bool trigger_word) {
    const NRFRxConfigureMessage message{
        baudrate,
        word_length,
        trigger_value,
        trigger_word};
    send_message(&message);
}

void set_fsk(const uint8_t samplesPerSymbol, const uint32_t syncWord, const uint8_t syncWordLength, const uint32_t preamble, const uint8_t preambleLength, uint16_t numDataBytes) {
    const FSKRxConfigureMessage message{
        samplesPerSymbol,
        syncWord,
        syncWordLength,
        preamble,
        preambleLength,
        numDataBytes};

    send_message(&message);
}

void set_afsk_data(const uint32_t afsk_samples_per_bit, const uint32_t afsk_phase_inc_mark, const uint32_t afsk_phase_inc_space, const uint8_t afsk_repeat, const uint32_t afsk_bw, const uint8_t symbol_count) {
    const AFSKTxConfigureMessage message{
        afsk_samples_per_bit,
        afsk_phase_inc_mark,
        afsk_phase_inc_space,
        afsk_repeat,
        afsk_bw,
        symbol_count};
    send_message(&message);
}

void kill_afsk() {
    const AFSKTxConfigureMessage message{
        0,
        0,
        0,
        0,
        0,
        false};
    send_message(&message);
}

void set_audiotx_config(
    const uint32_t divider,
    const float deviation_hz,
    const float audio_gain,
    uint8_t audio_shift_bits_s16,
    uint8_t bits_per_sample,
    const uint32_t tone_key_delta,
    const bool am_enabled,
    const bool dsb_enabled,
    const bool usb_enabled,
    const bool lsb_enabled) {
    const AudioTXConfigMessage message{
        divider,
        deviation_hz,
        audio_gain,
        audio_shift_bits_s16,
        bits_per_sample,
        tone_key_delta,
        (float)persistent_memory::tone_mix() / 100.0f,
        am_enabled,
        dsb_enabled,
        usb_enabled,
        lsb_enabled};
    send_message(&message);
}

void set_fifo_data(const int8_t* data) {
    const FIFODataMessage message{
        data};
    send_message(&message);
}

void set_pitch_rssi(int32_t avg, bool enabled) {
    const PitchRSSIConfigureMessage message{
        enabled,
        avg};
    send_message(&message);
}

void set_ook_data(const uint32_t stream_length, const uint32_t samples_per_bit, const uint8_t repeat, const uint32_t pause_symbols, const uint8_t de_bruijn_length) {
    const OOKConfigureMessage message{
        stream_length,
        samples_per_bit,
        repeat,
        pause_symbols,
        de_bruijn_length};
    send_message(&message);
}

void kill_ook() {
    const OOKConfigureMessage message{
        0,
        0,
        0,
        0,
        0};
    send_message(&message);
}

void set_fsk_data(const uint32_t stream_length, const uint32_t samples_per_bit, const uint32_t shift, const uint32_t progress_notice) {
    const FSKConfigureMessage message{
        stream_length,
        samples_per_bit,
        shift,
        progress_notice};
    send_message(&message);
}

void set_pocsag(int8_t baud_config) {
    const POCSAGConfigureMessage message{baud_config};
    send_message(&message);
}

void set_adsb() {
    const ADSBConfigureMessage message{};
    send_message(&message);
}

void set_jammer(const bool run, const jammer::JammerType type, const uint32_t speed) {
    const JammerConfigureMessage message{
        run,
        type,
        speed};
    send_message(&message);
}

void set_rds_data(const uint16_t message_length) {
    const RDSConfigureMessage message{
        message_length};
    send_message(&message);
}

void set_spectrum(
    const size_t sampling_rate,
    const size_t trigger) {
    const WidebandSpectrumConfigMessage message{
        sampling_rate, trigger};
    send_message(&message);
}

void set_audio_ddc_frequency(int32_t frequency) {
    const AudioDDCConfigMessage message{frequency};
    send_message(&message);
}

void reset_wfm_rds(uint32_t generation) {
    const WFMRdsResetMessage message{generation};
    send_message(&message);
}

void set_time_sink(
    const size_t sampling_rate,
    const size_t trigger) {
    const TimeSinkConfigMessage message{
        sampling_rate, trigger};
    send_message(&message);
}

void set_wefax_config(uint8_t lpm = 120, uint8_t ioc = 0) {
    const WeFaxRxConfigureMessage message{lpm, ioc};
    send_message(&message);
}

void set_noaaapt_config() {
    const NoaaAptRxConfigureMessage message{};
    send_message(&message);
}

void set_vor_config(bool enabled) {
    const VorRxConfigureMessage message{enabled};
    send_message(&message);
}

void set_vor_tx_config(uint16_t radial_deg, bool ident_enabled, const std::string& ident, bool enabled) {
    const VorTxConfigureMessage message{radial_deg, ident_enabled, ident.c_str(), enabled};
    send_message(&message);
}

void set_flex_config() {
    const FlexConfigureMessage message{};
    send_message(&message);
}

void set_siggen_tone(const uint32_t tone) {
    const SigGenToneMessage message{
        TONES_F2D(tone, TONES_SAMPLERATE)};
    send_message(&message);
}

void set_siggen_config(const uint32_t bw, const uint32_t shape, const uint32_t duration) {
    const SigGenConfigMessage message{
        bw, shape, duration * TONES_SAMPLERATE};
    send_message(&message);
}

void set_spectrum_painter_config(const uint16_t width, const uint16_t height, bool update, int32_t bw) {
    SpectrumPainterBufferConfigureRequestMessage message{width, height, update, bw};
    send_message(&message);
}

void set_subghzd_config(uint8_t modulation = 0, uint32_t sampling_rate = 0) {
    const SubGhzFPRxConfigureMessage message{modulation, sampling_rate};
    send_message(&message);
}

void set_moreserx_config(uint8_t mode) {
    const MorseRXConfigureMessage message{mode};
    send_message(&message);
}

void set_tonedetect_config(uint8_t squelch, uint32_t ctcss_freq_x10) {
    const ToneDetectConfigureMessage message{squelch, ctcss_freq_x10};
    send_message(&message);
}

void set_morsetx_config(uint8_t mode, uint32_t tone, float fm_delta) {
    const MorseTXConfigureMessage message{mode, tone, fm_delta};
    send_message(&message);
}

void set_morsetx_key(bool key_down) {
    const MorseTXkeyMessage message{key_down};
    send_message(&message);
}

void set_bitstream_config(uint32_t deviation, uint8_t mode) {
    const StreamTXConfigurationMessage message{deviation, mode};
    send_message(&message);
}

void set_rtty_config(uint16_t baud, uint16_t shift, uint8_t* payload, uint16_t payload_length) {
    RTTYDataMessage message{baud, shift};
    if (payload && payload_length > 0) {
        message.data_len = payload_length > message.max_len ? message.max_len : payload_length;
        for (size_t i = 0; i < message.data_len; ++i) {
            message.data[i] = payload[i];
        }
    }
    send_message(&message);
}

void set_rtty_config(RTTYDataMessage& message) {
    send_message(&message);
}

void set_epirb_tx_config(EPIRBTXDataMessage& message) {
    send_message(&message);
}

void set_epirb_rx_config(EPIRBRXConfig& message) {
    send_message(&message);
}

void set_p25tx_data(const uint8_t* dibits, uint16_t frame_length) {
    const size_t max_len = sizeof(shared_memory.bb_data.data);
    if (frame_length > max_len) frame_length = max_len;
    memcpy(shared_memory.bb_data.data, dibits, frame_length);
    P25TxConfigureMessage msg{};
    msg.frame_length = frame_length;
    send_message(&msg);
}

void set_hunter_config(uint32_t threshold, uint32_t hangtime_ms, bool start) {
    HunterConfigMessage message{};
    message.energy_threshold = threshold;
    message.hangtime_ms = hangtime_ms;
    message.start = start;
    send_message(&message);
}

void set_wmbus_config(uint8_t mode) {
    WMBusPacketMessage message;
    message.length = mode;  // hacky? yes. ugly? yes. practical? YES (don't waste another message type on it..)
    send_message(&message);
}

static bool baseband_image_running = false;
static bool rx_fs4_supported = false;

bool supports_rx_fs4() {
    return baseband_image_running && rx_fs4_supported;
}

void set_rx_fs4_direction(RxFs4Direction direction) {
    if (supports_rx_fs4()) {
        const RxFs4ConfigMessage message{direction};
        send_message(&message);
    }
}

bool is_image_running() {
    return baseband_image_running;
}

#ifdef PRALINE
/* Wait for the M4 to reach its event loop.
 *
 * The M0 blocks here rather than dispatching, so EventDispatcher::dispatch(),
 * which is what normally notices shared_memory.m4_panic_msg and draws an M4
 * guru, never runs during this window. Check for the M4's message here so a
 * startup fault is reported as what went wrong, not as a sync timeout. */
static ImageLoadStatus image_load_status = ImageLoadStatus::ok;
static uint32_t image_ready_ms = 0;
static uint32_t image_boot_stage = 0;
static char image_panic[sizeof(shared_memory.m4_panic_msg)] = {0};

uint32_t last_image_boot_stage() {
    return image_boot_stage;
}

ImageLoadStatus last_image_load_status() {
    return image_load_status;
}

uint32_t last_image_ready_ms() {
    return image_ready_ms;
}

const char* last_image_panic() {
    return image_panic;
}

/* @param report_on_screen draw the M4's guru for a failure rather than only
 *        recording it. False for a load the caller can recover from: the M0
 *        has to stay alive to run the fallback and write the reason down.
 */
static bool wait_for_baseband_ready(bool report_on_screen = true) {
    constexpr uint32_t timeout_ms = 10'000;

    image_panic[0] = 0;
    image_ready_ms = 0;

    while (image_ready_ms < timeout_ms) {
        if (shared_memory.baseband_ready) {
            image_load_status = ImageLoadStatus::ok;
            image_boot_stage = shared_memory.m4_boot_stage;
            return true;
        }
        if (shared_memory.m4_panic_msg[0] != 0)
            break;
        chThdSleepMilliseconds(1);
        image_ready_ms++;
    }

    image_boot_stage = shared_memory.m4_boot_stage;

    if (shared_memory.m4_panic_msg[0] != 0) {
        image_load_status = ImageLoadStatus::m4_panic;
        memcpy(image_panic, shared_memory.m4_panic_msg, sizeof(image_panic) - 1);
        image_panic[sizeof(image_panic) - 1] = 0;

        if (report_on_screen) {
            if (shared_memory.bb_data.data[0] == 0)
                draw_guru_meditation(CORTEX_M4, shared_memory.m4_panic_msg);
            else
                draw_guru_meditation(
                    CORTEX_M4,
                    shared_memory.m4_panic_msg,
                    (struct extctx*)&shared_memory.bb_data.data[8],
                    *(uint32_t*)&shared_memory.bb_data.data[4]);
        }

        /* Consume it. Nothing else ever clears this, and the M0's event loop
         * gurus on any non-empty message it finds -- so a panic left in place
         * would kill the fallback a few milliseconds after it started. */
        shared_memory.m4_panic_msg[0] = 0;
    } else {
        image_load_status = ImageLoadStatus::ready_timeout;
    }

    /* A timeout is not fatal.
     *
     * Panicking here halts the M0 on a guru screen, and if the app reloads
     * the same image at startup that becomes a boot loop with no way in --
     * which is exactly how the DAB+ image bricked the unit. The caller is
     * told instead, and can fall back to an image that works. */
    return false;
}
#endif

void run_image(const spi_flash::image_tag_t image_tag, bool enforce_core_sync) {
    if (baseband_image_running) {
        chDbgPanic("BBRunning");
    }

    creg::m4txevent::clear();
    shared_memory.clear_baseband_ready();

    rx_fs4_supported = image_tag == spi_flash::image_tag_am_audio ||
                       image_tag == spi_flash::image_tag_nfm_audio ||
                       image_tag == spi_flash::image_tag_wfm_audio ||
                       image_tag == spi_flash::image_tag_capture;
    if (!m4_init(image_tag, memory::map::m4_code, false)) {
        m4_restore_bundled();
        m4_init_prepared(portapack::memory::map::m4_code.base(), false);
    }
    baseband_image_running = true;

    creg::m4txevent::enable();

#ifdef PRALINE
    if (enforce_core_sync)
        wait_for_baseband_ready();
#else
    if (enforce_core_sync) {
        // Wait up to 3 seconds for baseband to start handling events.
        auto count = 3'000u;
        while (!shared_memory.baseband_ready && --count)
            chThdSleepMilliseconds(1);

        if (count == 0)
            chDbgPanic("Baseband Sync Fail");
    }
#endif
}

void run_prepared_image(const uint32_t m4_code, bool enforce_core_sync, const spi_flash::image_tag_t prepared_image_tag) {
    rx_fs4_supported = false;
    if (baseband_image_running) {
        chDbgPanic("BBRunning");
    }

    creg::m4txevent::clear();
    shared_memory.clear_baseband_ready();

    m4_init_prepared(m4_code, false);
    // Only explicitly identified Capture images support application FS4 control.
    rx_fs4_supported = prepared_image_tag == spi_flash::image_tag_capture;
    baseband_image_running = true;

    creg::m4txevent::enable();

#ifdef PRALINE
    if (enforce_core_sync)
        wait_for_baseband_ready();
#else
    if (enforce_core_sync) {
        // Wait up to 3 seconds for baseband to start handling events.
        auto count = 3'000u;
        while (!shared_memory.baseband_ready && --count)
            chThdSleepMilliseconds(1);

        if (count == 0)
            chDbgPanic("Baseband Sync Fail");
    }
#endif
}

#ifdef PRALINE
void abandon_image() {
    rx_fs4_supported = false;
    creg::m4txevent::disable();
    shared_memory.application_queue.reset();
    baseband_image_running = false;
}
#endif

void shutdown() {
    rx_fs4_supported = false;
    if (!baseband_image_running) {
        return;
    }

    creg::m4txevent::disable();

    ShutdownMessage message;
    send_message(&message);

    shared_memory.application_queue.reset();
    // Allow time for the shutdown message to be processed and for the baseband
    // core to stop before starting another image. Otherwise, the M4 may still be
    // running and cause a crash when the next image is started. A processor whose
    // destructor joins a worker thread holds the M4 for as long as that thread's
    // current pass takes, so the wait applies to every target, not only Praline.
    chThdSleepMilliseconds(20);
    baseband_image_running = false;
}

void set_spec_an_config(const SpecAnConfigMessage& message) {
    send_message(&message);
}

void spectrum_streaming_start() {
    SpectrumStreamingConfigMessage message{
        SpectrumStreamingConfigMessage::Mode::Running};
    send_message(&message);
}

void spectrum_streaming_stop() {
    SpectrumStreamingConfigMessage message{
        SpectrumStreamingConfigMessage::Mode::Stopped};
    send_message(&message);
}

void set_sample_rate(uint32_t sample_rate, OversampleRate oversample_rate) {
    SampleRateConfigMessage message{sample_rate, oversample_rate};
    send_message(&message);
}

void capture_start(CaptureConfig* const config) {
    CaptureConfigMessage message{config};
    send_message(&message);
}

void capture_stop() {
    CaptureConfigMessage message{nullptr};
    send_message(&message);
}

void replay_start(ReplayConfig* const config) {
    ReplayConfigMessage message{config};
    send_message(&message);
}

void replay_stop() {
    ReplayConfigMessage message{nullptr};
    send_message(&message);
}

void request_beep(RequestSignalMessage::Signal beep_type) {
    RequestSignalMessage message{beep_type};
    send_message(&message);
}

void request_wspr_restart(uint16_t request_id) {
    static WSPRRestartMessage message;
    message.request_id = request_id;
    send_message(&message);
}

void request_roger_beep() {
    request_beep(RequestSignalMessage::Signal::RogerBeepRequest);
}

void request_rssi_beep() {
    request_beep(RequestSignalMessage::Signal::RSSIBeepRequest);
}

void request_beep_stop() {
    request_beep(RequestSignalMessage::Signal::BeepStopRequest);
}

void request_audio_beep(uint32_t freq, uint32_t sample_rate, uint32_t duration_ms) {
    AudioBeepMessage message{freq, sample_rate, duration_ms};
    send_message(&message);
}

} /* namespace baseband */

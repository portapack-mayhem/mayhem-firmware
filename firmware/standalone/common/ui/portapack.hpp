// SPDX-License-Identifier: GPL-2.0-or-later
// Drop-in Mayhem-compatible wrappers for standalone apps (API v5+).
// Mirrors firmware/application/{portapack,radio,audio,baseband_api,receiver_model,transmitter_model}.hpp
// so regular external app code can be ported to standalone (.ppmp + .ppbb) with minimal changes.

#ifndef __STANDALONE_PORTAPACK_H__
#define __STANDALONE_PORTAPACK_H__

#include "standalone_app.hpp"
#include "ui/ui_widget.hpp"
#include "ui/utility.hpp"

#include <cstddef>
#include <cstdint>

extern const standalone_application_api_t* _api;

namespace rf {

enum class Direction : uint8_t {
    Receive = STANDALONE_RADIO_RX,
    Transmit = STANDALONE_RADIO_TX,
};

struct FrequencyRange {
    Frequency min;
    Frequency max;

    constexpr Frequency clip(const Frequency value) const {
        return (value < min) ? min : ((value > max) ? max : value);
    }

    constexpr bool contains_inc(const Frequency value) const {
        return (value >= min) && (value <= max);
    }
};

constexpr FrequencyRange tuning_range{1'000'000LL, 6'000'000'000LL};

}  // namespace rf

namespace radio {

inline bool enable(const standalone_radio_config_t& config) {
    return (_api && _api->radio_enable) ? _api->radio_enable(&config) : false;
}

inline void disable() {
    if (_api && _api->radio_disable) {
        _api->radio_disable();
    }
}

inline bool set_tuning_frequency(const rf::Frequency frequency) {
    if (_api && _api->radio_set_frequency && frequency > 0) {
        return _api->radio_set_frequency(static_cast<uint64_t>(frequency));
    }
    return false;
}

inline void set_baseband_rate(const uint32_t rate) {
    if (_api && _api->radio_set_sample_rate) {
        _api->radio_set_sample_rate(rate);
    }
}

inline void set_baseband_filter_bandwidth_rx(const uint32_t bandwidth_minimum) {
    if (_api && _api->radio_set_baseband_bandwidth) {
        _api->radio_set_baseband_bandwidth(bandwidth_minimum, false);
    }
}

inline void set_baseband_filter_bandwidth_tx(const uint32_t bandwidth_minimum) {
    if (_api && _api->radio_set_baseband_bandwidth) {
        _api->radio_set_baseband_bandwidth(bandwidth_minimum, true);
    }
}

inline void set_rx_gains(const bool rf_amp, const int8_t lna_db, const int8_t vga_db) {
    if (_api && _api->radio_set_rx_gains) {
        _api->radio_set_rx_gains(rf_amp, lna_db, vga_db);
    }
}

inline void set_tx_gain(const bool rf_amp, const int8_t tx_gain_db) {
    if (_api && _api->radio_set_tx_gain) {
        _api->radio_set_tx_gain(rf_amp, tx_gain_db);
    }
}

inline void set_antenna_bias(const bool on) {
    if (_api && _api->radio_set_antenna_bias) {
        _api->radio_set_antenna_bias(on);
    }
}

}  // namespace radio

namespace audio {

enum class Rate : uint32_t {
    Hz_12000 = 12000U,
    Hz_24000 = 24000U,
    Hz_48000 = 48000U,
};

inline Rate current_rate = Rate::Hz_48000;

inline void set_rate(const Rate rate) {
    current_rate = rate;
}

namespace output {

inline void start() {
    if (_api && _api->audio_output_start) {
        _api->audio_output_start(static_cast<uint32_t>(current_rate));
    }
}

inline void stop() {
    if (_api && _api->audio_output_stop) {
        _api->audio_output_stop();
    }
}

}  // namespace output

namespace headphone {

inline void set_volume(const uint8_t normalized_0_99) {
    if (_api && _api->audio_set_volume) {
        _api->audio_set_volume(normalized_0_99);
    }
}

inline uint8_t get_volume() {
    if (_api && _api->audio_get_volume) {
        return _api->audio_get_volume();
    }
    return 50U;
}

}  // namespace headphone

}  // namespace audio

namespace baseband {

inline bool run_image(const char* ppbb_path, void* user_ipc = nullptr, size_t user_ipc_size = 0) {
    if (_api && _api->baseband_start_file) {
        return _api->baseband_start_file(ppbb_path, user_ipc, user_ipc_size);
    }
    return false;
}

template <typename IPC>
inline bool run_image(const char* ppbb_path, IPC& ipc) {
    return run_image(ppbb_path, &ipc, sizeof(IPC));
}

// Launch the .ppbb embedded inside this single-file bundled .ppmp (works from SD and I2C).
template <typename IPC>
inline bool run_image(IPC& ipc) {
    return run_image(nullptr, &ipc, sizeof(IPC));
}

inline void shutdown() {
    if (_api && _api->baseband_stop) {
        _api->baseband_stop();
    }
}

inline void signal() {
    if (_api && _api->baseband_signal) {
        _api->baseband_signal();
    }
}

inline bool is_image_running() {
    return (_api && _api->baseband_is_running) ? _api->baseband_is_running() : false;
}

}  // namespace baseband

class ReceiverModel {
   public:
    constexpr ReceiverModel() = default;

    rf::Frequency target_frequency() const { return target_frequency_; }

    void set_target_frequency(rf::Frequency f) {
        target_frequency_ = rf::tuning_range.clip(f);
        update_tuning_frequency();
    }

    void set_target_frequency_with_hidden_offset(rf::Frequency f, rf::Frequency offset) {
        target_frequency_ = rf::tuning_range.clip(f);
        hidden_offset_ = offset;
        update_tuning_frequency();
    }

    uint32_t sampling_rate() const { return sampling_rate_; }

    void set_sampling_rate(uint32_t v) {
        sampling_rate_ = v;
        if (enabled_) {
            radio::set_baseband_rate(sampling_rate_);
            update_tuning_frequency();
        }
    }

    uint32_t baseband_bandwidth() const { return baseband_bandwidth_; }

    void set_baseband_bandwidth(uint32_t v) {
        baseband_bandwidth_ = v;
        if (enabled_) {
            radio::set_baseband_filter_bandwidth_rx(baseband_bandwidth_);
        }
    }

    rf::Frequency frequency_step() const { return frequency_step_; }

    void set_frequency_step(rf::Frequency f) { frequency_step_ = f; }

    bool rf_amp() const { return rf_amp_; }

    void set_rf_amp(bool enabled) {
        rf_amp_ = enabled;
        update_gains();
    }

    uint8_t lna() const { return lna_gain_db_; }

    void set_lna(uint8_t v_db) {
        lna_gain_db_ = v_db;
        update_gains();
    }

    uint8_t vga() const { return vga_gain_db_; }

    void set_vga(uint8_t v_db) {
        vga_gain_db_ = v_db;
        update_gains();
    }

    bool antenna_bias() const { return antenna_bias_; }

    void set_antenna_bias(bool on) {
        antenna_bias_ = on;
        if (enabled_) {
            radio::set_antenna_bias(antenna_bias_);
        }
    }

    // By default uses Mayhem's -fs/4 quarter-rate LO offset (for FS4 decimators).
    // Call set_use_quarter_rate_offset(false) for zero-IF / DC-centered basebands.
    void set_use_quarter_rate_offset(bool use_fs4) {
        use_fs4_offset_ = use_fs4;
        update_tuning_frequency();
    }

    int32_t tuning_offset() const {
        return use_fs4_offset_ ? -static_cast<int32_t>(sampling_rate_ / 4U) : 0;
    }

    uint8_t normalized_headphone_volume() const {
        return audio::headphone::get_volume();
    }

    void set_normalized_headphone_volume(uint8_t v) {
        audio::headphone::set_volume(v);
    }

    bool enable() {
        standalone_radio_config_t cfg{};
        cfg.frequency_hz = static_cast<uint64_t>(effective_frequency());
        cfg.sample_rate_hz = sampling_rate_;
        cfg.baseband_bandwidth_hz = baseband_bandwidth_;
        cfg.direction = STANDALONE_RADIO_RX;
        cfg.rf_amp = rf_amp_ ? 1U : 0U;
        cfg.lna_gain_db = static_cast<int8_t>(lna_gain_db_);
        cfg.vga_gain_db = static_cast<int8_t>(vga_gain_db_);
        cfg.tx_gain_db = 0;
        cfg.antenna_bias = antenna_bias_ ? 1U : 0U;
        enabled_ = radio::enable(cfg);
        return enabled_;
    }

    void disable() {
        enabled_ = false;
        radio::disable();
    }

    bool enabled() const { return enabled_; }

   private:
    rf::Frequency effective_frequency() const {
        const rf::Frequency tuned = target_frequency_ + hidden_offset_ + tuning_offset();
        return (tuned > 0) ? tuned : target_frequency_;
    }

    void update_tuning_frequency() {
        if (enabled_) {
            radio::set_tuning_frequency(effective_frequency());
        }
    }

    void update_gains() {
        if (enabled_) {
            radio::set_rx_gains(rf_amp_, static_cast<int8_t>(lna_gain_db_), static_cast<int8_t>(vga_gain_db_));
        }
    }

    rf::Frequency target_frequency_{100'000'000LL};
    rf::Frequency hidden_offset_{0};
    rf::Frequency frequency_step_{25'000LL};
    uint32_t sampling_rate_{3'072'000U};
    uint32_t baseband_bandwidth_{1'750'000U};
    uint8_t lna_gain_db_{32};
    uint8_t vga_gain_db_{32};
    bool rf_amp_{false};
    bool antenna_bias_{false};
    bool use_fs4_offset_{true};
    bool enabled_{false};
};

class TransmitterModel {
   public:
    constexpr TransmitterModel() = default;

    rf::Frequency target_frequency() const { return target_frequency_; }

    void set_target_frequency(rf::Frequency f) {
        target_frequency_ = rf::tuning_range.clip(f);
        if (enabled_) {
            radio::set_tuning_frequency(target_frequency_);
        }
    }

    uint32_t sampling_rate() const { return sampling_rate_; }

    void set_sampling_rate(uint32_t v) {
        sampling_rate_ = v;
        if (enabled_) {
            radio::set_baseband_rate(sampling_rate_);
        }
    }

    uint32_t baseband_bandwidth() const { return baseband_bandwidth_; }

    void set_baseband_bandwidth(uint32_t v) {
        baseband_bandwidth_ = v;
        if (enabled_) {
            radio::set_baseband_filter_bandwidth_tx(baseband_bandwidth_);
        }
    }

    uint8_t tx_gain() const { return tx_gain_db_; }

    void set_tx_gain(uint8_t v_db) {
        tx_gain_db_ = v_db;
        if (enabled_) {
            radio::set_tx_gain(rf_amp_, static_cast<int8_t>(tx_gain_db_));
        }
    }

    bool rf_amp() const { return rf_amp_; }

    void set_rf_amp(bool enabled) {
        rf_amp_ = enabled;
        if (enabled_) {
            radio::set_tx_gain(rf_amp_, static_cast<int8_t>(tx_gain_db_));
        }
    }

    bool antenna_bias() const { return antenna_bias_; }

    void set_antenna_bias(bool on) {
        antenna_bias_ = on;
        if (enabled_) {
            radio::set_antenna_bias(antenna_bias_);
        }
    }

    bool enable() {
        standalone_radio_config_t cfg{};
        cfg.frequency_hz = static_cast<uint64_t>(target_frequency_);
        cfg.sample_rate_hz = sampling_rate_;
        cfg.baseband_bandwidth_hz = baseband_bandwidth_;
        cfg.direction = STANDALONE_RADIO_TX;
        cfg.rf_amp = rf_amp_ ? 1U : 0U;
        cfg.lna_gain_db = 0;
        cfg.vga_gain_db = 0;
        cfg.tx_gain_db = static_cast<int8_t>(tx_gain_db_);
        cfg.antenna_bias = antenna_bias_ ? 1U : 0U;
        enabled_ = radio::enable(cfg);
        return enabled_;
    }

    void disable() {
        enabled_ = false;
        radio::disable();
    }

    bool enabled() const { return enabled_; }

   private:
    rf::Frequency target_frequency_{433'920'000LL};
    uint32_t sampling_rate_{3'072'000U};
    uint32_t baseband_bandwidth_{1'750'000U};
    uint8_t tx_gain_db_{20};
    bool rf_amp_{false};
    bool antenna_bias_{false};
    bool enabled_{false};
};

namespace portapack {

inline ReceiverModel receiver_model{};
inline TransmitterModel transmitter_model{};

}  // namespace portapack

#endif /* __STANDALONE_PORTAPACK_H__ */

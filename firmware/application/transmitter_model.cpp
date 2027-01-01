/*
 * Copyright (C) 2014 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
 * Copyright (C) 2023 Kyle Reed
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

#include "transmitter_model.hpp"

#include "audio.hpp"
#include "baseband_api.hpp"
#include "event_m0.hpp"
#include "gpio.hpp"
#include "operacake_manager.hpp"
using namespace gpio_control;

#include "portapack.hpp"
#include "portapack_persistent_memory.hpp"
#include "radio.hpp"

#include <algorithm>

using namespace hackrf::one;
using namespace portapack;

rf::Frequency TransmitterModel::target_frequency() const {
    return persistent_memory::target_frequency();
}

void TransmitterModel::set_target_frequency(rf::Frequency f) {
    persistent_memory::set_target_frequency(f);
    update_tuning_frequency();
}

uint32_t TransmitterModel::baseband_bandwidth() const {
    return settings_.baseband_bandwidth;
}

void TransmitterModel::set_baseband_bandwidth(uint32_t v) {
    settings_.baseband_bandwidth = v;
    update_baseband_bandwidth();
}

uint32_t TransmitterModel::sampling_rate() const {
    return settings_.sampling_rate;
}

void TransmitterModel::set_sampling_rate(uint32_t v) {
    settings_.sampling_rate = v;
    update_sampling_rate();
}

uint32_t TransmitterModel::channel_bandwidth() const {
    return settings_.channel_bandwidth;
}

void TransmitterModel::set_channel_bandwidth(uint32_t v) {
    settings_.channel_bandwidth = v;
}

uint8_t TransmitterModel::tx_gain() const {
    if (persistent_memory::config_tx_disabled()) {
        return 0;
    }
    return std::min(settings_.tx_gain_db, portapack::persistent_memory::config_tx_gain_max_db());
}

void TransmitterModel::set_tx_gain(uint8_t v_db) {
    uint8_t newgain = v_db;
    if (persistent_memory::config_tx_disabled()) {
        newgain = 0;
    } else if (v_db > portapack::persistent_memory::config_tx_gain_max_db()) {
        newgain = portapack::persistent_memory::config_tx_gain_max_db();
    }
    settings_.tx_gain_db = newgain;
    update_tx_gain();
}

bool TransmitterModel::rf_amp() const {
    return settings_.rf_amp && !portapack::persistent_memory::config_tx_amp_disabled() && !portapack::persistent_memory::config_tx_disabled();
}

void TransmitterModel::set_rf_amp(bool enabled) {
    if (enabled && (portapack::persistent_memory::config_tx_amp_disabled() || portapack::persistent_memory::config_tx_disabled())) {
        return;
    }
    settings_.rf_amp = enabled;
    update_rf_amp();
}

void TransmitterModel::set_antenna_bias() {
    update_antenna_bias();
}

void TransmitterModel::enable() {
    if (portapack::persistent_memory::config_tx_disabled()) {
        radio::disable();

        TXDisabledMessage message;
        EventDispatcher::send_message(message);

        return;
    }

    if (antenna_fault_)
        return;

    const radio::Lock lock;  // no retune of another thread in between

    // Antenna first: nothing may go out on the one used to receive.
    radio::pause_tx();  // the app may be sending already
    if (!operacake::OperaCakeManager::instance().confirm_transmit(target_frequency())) {
        antenna_failed();
        return;
    }

    enabled_ = true;
    radio::set_direction(rf::Direction::Transmit);
    update_tuning_frequency();
    update_antenna_bias();
    update_rf_amp();
    update_baseband_bandwidth();
    update_sampling_rate();
    update_tx_gain();

    sleep_wanted_ = portapack::persistent_memory::stealth_mode();
    if (antenna_fault_)  // it failed in the meantime, maybe before the radio was turned on
        disable();
    sleep_when_sending();
}

/* When nothing is sent the screen stays on, for the error box. */
void TransmitterModel::sleep_when_sending() {
    if (!sleep_wanted_ || !radio::is_sending())
        return;

    sleep_wanted_ = false;  // once, or each retune would turn off a screen that the user has turned on
    DisplaySleepMessage message;
    EventDispatcher::send_message(message);
}

void TransmitterModel::disable() {
    enabled_ = false;
    sleep_wanted_ = false;

    radio::disable(!antenna_fault_);  // on a wrong antenna the rest is not sent
    operacake::OperaCakeManager::instance().transmission_ended();
}

void TransmitterModel::antenna_failed() {
    antenna_fault_ = true;  // first: no other thread can turn the radio on from here on
    disable();
    report_antenna_fault();
}

void TransmitterModel::report_antenna_fault() {
    if (!antenna_fault_)
        return;

    TXDisabledMessage message{true};
    EventDispatcher::send_message(message);
}

void TransmitterModel::initialize() {
    settings_ = settings_t{};
}

void TransmitterModel::configure_from_app_settings(
    const app_settings::AppSettings& settings) {
    settings_.baseband_bandwidth = settings.baseband_bandwidth;
    settings_.sampling_rate = settings.sampling_rate;
    settings_.channel_bandwidth = settings.channel_bandwidth;
    settings_.tx_gain_db = settings.tx_gain;
    settings_.rf_amp = settings.tx_amp;
}

void TransmitterModel::update_tuning_frequency() {
    if (!enabled_)
        return;

    retune(target_frequency());
}

bool TransmitterModel::retune(rf::Frequency f) {
    const radio::Lock lock;  // the antenna and the frequency belong together
    auto& manager = operacake::OperaCakeManager::instance();
    const bool moves = manager.moves_antenna(f);
    if (moves)
        radio::pause_tx();  // the old frequency must not go out on the new antenna

    if (!manager.on_frequency_changed(f, rf::Direction::Transmit)) {
        antenna_failed();
        return false;
    }

    // Without a valid frequency nothing is sent, until the next one that can be tuned.
    const bool ok = radio::set_tuning_frequency(f);
    if (ok)
        radio::resume_tx();
    else
        radio::pause_tx();

    if (antenna_fault_) {  // it failed in the meantime, maybe before the radio was turned on
        disable();
        return false;
    }

    sleep_when_sending();
    return ok;
}

void TransmitterModel::update_baseband_bandwidth() {
    if (enabled_)
        radio::set_baseband_filter_bandwidth_tx(baseband_bandwidth());
}

void TransmitterModel::update_sampling_rate() {
    // TODO: Move more low-level radio control stuff to M4. It'll enable tighter
    // synchronization for things like wideband (sweeping) spectrum analysis, and
    // protocols that need quick RX/TX turn-around.

    // Disabling baseband while changing sampling rates seems like a good idea...
    if (enabled_)
        radio::set_baseband_rate(sampling_rate());

    update_tuning_frequency();
}

void TransmitterModel::update_tx_gain() {
    if (enabled_)
        radio::set_tx_gain(tx_gain());
}

void TransmitterModel::update_rf_amp() {
    if (enabled_)
        radio::set_rf_amp(rf_amp());
}

void TransmitterModel::update_antenna_bias() {
    if (enabled_)
        radio::set_antenna_bias(portapack::get_antenna_bias());
}

void TransmitterModel::on_tick_second() {
    if (!portapack::persistent_memory::stealth_mode())
        return;

    if (radio::is_sending())
        led_tx.toggle();
    else
        led_tx.setInactive();
}

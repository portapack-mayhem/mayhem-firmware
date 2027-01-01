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

#include "operacake_manager.hpp"

#include "app_settings.hpp"
#include "convert.hpp"      // parse_int
#include "file_reader.hpp"  // split_string
#include "i2cdev_operacake.hpp"
#include "portapack.hpp"
#include "string_format.hpp"

#include <string>

using namespace i2cdev;

namespace operacake {

/* ---- OUTPUT-register bit layout ----------------------------------------- */
/* bit7 OE: 1 = GPIO disabled => use register/I2C control (a.k.a GPIO_DISABLE) */
static constexpr uint8_t OE_REGISTER_CONTROL = 1 << 7;  // 0x80
static constexpr uint8_t SAMESIDE = 1 << 2;             // 0x04
static constexpr uint8_t CROSSOVER = 0;                 // 0x00
/* Replicates HackRF's EN_LEDS = (LEDEN2(1) | LEDEN2(0)) == 0x02 verbatim. */
static constexpr uint8_t EN_LEDS = 1 << 1;  // 0x02

static constexpr uint8_t PORT_A1 = 0;                    // 0x00
static constexpr uint8_t PORT_A2 = 1 << 5;               // 0x20
static constexpr uint8_t PORT_A3 = 1 << 6;               // 0x40
static constexpr uint8_t PORT_A4 = (1 << 5) | (1 << 6);  // 0x60
static constexpr uint8_t PORT_B1 = 0;                    // 0x00
static constexpr uint8_t PORT_B2 = 1 << 3;               // 0x08
static constexpr uint8_t PORT_B3 = 1 << 4;               // 0x10
static constexpr uint8_t PORT_B4 = (1 << 3) | (1 << 4);  // 0x18

/* OE and the five switch lines, without the two LED bits. */
static constexpr uint8_t SWITCH_LINES = 0xFC;

static_assert(I2cDev_OperaCake::default_output ==
                  (OE_REGISTER_CONTROL | SAMESIDE | PORT_A1 | PORT_B1 | EN_LEDS),
              "a board starts on PA1 and PB1");

static constexpr uint8_t INVALID_RANGE = 0xFF;

/* Time between two searches for a missing board. The menu searches by itself,
 * this is for the apps. */
static constexpr systime_t SEARCH_INTERVAL = S2ST(5);

static constexpr char SETTINGS_STORE[] = "operacake";

namespace {

class Lock {
   public:
    explicit Lock(Mutex& mutex) { chMtxLock(&mutex); }
    ~Lock() { chMtxUnlock(); }

    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};

}  // namespace

/* Translate a port index (PA1..PB4) to its OUTPUT-register select bits. */
static uint8_t port_to_pins(uint8_t port) {
    switch (port) {
        case PA1:
            return PORT_A1;
        case PA2:
            return PORT_A2;
        case PA3:
            return PORT_A3;
        case PA4:
            return PORT_A4;
        case PB1:
            return PORT_B1;
        case PB2:
            return PORT_B2;
        case PB3:
            return PORT_B3;
        case PB4:
            return PORT_B4;
        default:
            return 0xFF;
    }
}

/* The OUTPUT register for two ports, or 0 if they can't be used together. Same
 * range check and opposite-side rule as in operacake.c. */
static uint8_t output_for(uint8_t PA, uint8_t PB) {
    if ((PA > PB4) || (PB > PB4))
        return 0;
    if (((PA <= PA4) && (PB <= PA4)) || ((PA > PA4) && (PB > PA4)))
        return 0;

    const uint8_t side = (PA > PA4) ? CROSSOVER : SAMESIDE;
    return OE_REGISTER_CONTROL | side | port_to_pins(PA) | port_to_pins(PB) | EN_LEDS;
}

OperaCakeManager& OperaCakeManager::instance() {
    static OperaCakeManager manager;
    return manager;
}

/* Calls use(device) unless the board is missing, or failed too often. */
template <typename Use>
static bool with_board(uint8_t board, Use use) {
    return board < max_boards &&
           I2CDevManager::with_device<I2cDev_OperaCake>(
               I2CDEV_OPERACAKE_ADDR_FIRST + board, I2CDEVMDL_OPERACAKE, use);
}

static bool read_board(uint8_t board, uint8_t& out, uint8_t& in) {
    return with_board(board, [&out, &in](I2cDev_OperaCake& device) {
        return device.read_pins(out, in);
    });
}

void OperaCakeManager::sync() {
    const Lock lock{mutex_};
    uint8_t found = 0;
    present_boards_.clear();

    for (uint8_t board = 0; board < max_boards; board++) {
        uint32_t serial = 0;
        with_board(board, [&serial](I2cDev_OperaCake& device) {
            serial = device.serial();
            return true;
        });

        if (serial != 0)
            present_boards_.push_back(board);

        if (serial == state_[board].serial)
            continue;

        state_[board].serial = serial;
        state_[board].routed = no_port;
        if (serial != 0) {
            found |= 1 << board;
            lost_boards_ &= ~(1 << board);
        } else {
            lost_boards_ |= 1 << board;
        }
    }

    recompute_frequency_flag();

    for (uint8_t board = 0; board < max_boards; board++) {
        if (found & (1 << board))
            apply_routing(board);
    }
}

void OperaCakeManager::search_lost_boards() {
    const Lock lock{mutex_};
    if (lost_boards_ != 0 && last_direction_ == rf::Direction::Receive)
        look_for_boards();
}

void OperaCakeManager::look_for_boards() {
    const systime_t now = chTimeNow();
    if (now - looked_at_ < SEARCH_INTERVAL)
        return;

    looked_at_ = now;
    I2CDevManager::manual_scan();
}

/* Puts a board where its mode, or the app it is lent to, wants it. */
void OperaCakeManager::apply_routing(uint8_t board) {
    if (board == taken_board_)
        select(last_direction_);
    else if (state_[board].mode == Mode::Frequency && !ranges_.empty())
        route_frequency(last_freq_hz_ != 0 ? last_freq_hz_ : portapack::receiver_model.target_frequency(), last_direction_);
    else
        apply_ports(board);
}

/* The ports chosen for the manual mode. */
void OperaCakeManager::apply_ports(uint8_t board) {
    activate_ports(board, state_[board].PA, state_[board].PB);
}

bool OperaCakeManager::board_present(uint8_t board) const {
    return board < max_boards && state_[board].serial != 0;
}

/* The only switching primitive: a single I2C write to the OUTPUT register. False
 * on a bad combination or an I2C failure. */
bool OperaCakeManager::activate_ports(uint8_t board, uint8_t PA, uint8_t PB) {
    const uint8_t reg = output_for(PA, PB);
    if (board >= max_boards || reg == 0)
        return false;

    const bool ok = with_board(board, [reg](I2cDev_OperaCake& device) {
        return device.write_output(reg);
    });
    /* The manual mode can put B0 anywhere, route() must not take that for its own. */
    state_[board].routed = (ok && PB == mirror_port(PA)) ? PA : no_port;
    return ok;
}

/* Puts A0 on a port and B0 on its mirror, without I2C traffic when they are there
 * already. A failed write is tried again at once: on a fixed frequency no other
 * call may come. */
bool OperaCakeManager::route(uint8_t board, uint8_t port) {
    return board_present(board) &&
           (state_[board].routed == port ||
            activate_ports(board, port, mirror_port(port)) ||
            activate_ports(board, port, mirror_port(port)));
}

bool OperaCakeManager::pins_ok(uint8_t board) {
    uint8_t out = 0;
    uint8_t in = 0;
    return read_board(board, out, in) &&
           (out & OE_REGISTER_CONTROL) && ((out ^ in) & SWITCH_LINES) == 0;
}

Mode OperaCakeManager::mode(uint8_t board) const {
    if (board >= max_boards)
        return Mode::Manual;
    return state_[board].mode;
}

void OperaCakeManager::set_mode(uint8_t board, Mode mode) {
    if (board >= max_boards)
        return;

    const Lock lock{mutex_};
    state_[board].mode = mode;
    current_range_ = INVALID_RANGE;
    recompute_frequency_flag();

    if (mode == Mode::Frequency)
        apply_target_frequency();
    else
        apply_ports(board);
}

void OperaCakeManager::set_manual_ports(uint8_t board, uint8_t PA, uint8_t PB) {
    if (board >= max_boards)
        return;

    const Lock lock{mutex_};
    state_[board].PA = PA;
    state_[board].PB = PB;

    if (state_[board].mode == Mode::Manual)
        apply_ports(board);
}

uint8_t OperaCakeManager::manual_PA(uint8_t board) const {
    return board < max_boards ? state_[board].PA : static_cast<uint8_t>(PA1);
}

uint8_t OperaCakeManager::manual_PB(uint8_t board) const {
    return board < max_boards ? state_[board].PB : static_cast<uint8_t>(PB1);
}

void OperaCakeManager::clear_ranges() {
    const Lock lock{mutex_};
    ranges_.clear();
    current_range_ = INVALID_RANGE;
}

void OperaCakeManager::set_ranges(const std::vector<FreqRange>& ranges) {
    const Lock lock{mutex_};
    ranges_.clear();
    for (const auto& r : ranges) {
        if (ranges_.size() >= max_ranges)
            break;
        ranges_.push_back(r);
    }
    current_range_ = INVALID_RANGE;
    apply_target_frequency();
}

void OperaCakeManager::recompute_frequency_flag() {
    any_frequency_mode_ = false;
    for (uint8_t addr : present_boards_) {
        if (state_[addr].mode == Mode::Frequency) {
            any_frequency_mode_ = true;
            return;
        }
    }
}

/* Switches for the last tuned frequency, without waiting for a retune. */
void OperaCakeManager::apply_target_frequency() {
    route_frequency(portapack::receiver_model.target_frequency(), rf::Direction::Receive);
}

bool OperaCakeManager::take_over(uint8_t board, uint8_t rx_port, uint8_t tx_port) {
    const Lock lock{mutex_};

    /* The values may come from a settings file. */
    if (board >= max_boards || rx_port >= port_count || tx_port >= port_count) {
        give_back();
        return false;
    }

    taken_board_ = board;
    taken_rx_ = rx_port;
    taken_tx_ = tx_port;

    if (!board_present(board))
        look_for_boards();
    return select(rf::Direction::Receive);
}

bool OperaCakeManager::select(rf::Direction direction) {
    return route(taken_board_, direction == rf::Direction::Transmit ? taken_tx_ : taken_rx_);
}

bool OperaCakeManager::confirm_transmit() {
    const Lock lock{mutex_};
    const uint8_t wanted = output_for(taken_tx_, mirror_port(taken_tx_));
    const auto switched = [this, wanted] {
        uint8_t out = 0;
        uint8_t in = 0;
        return board_present(taken_board_) &&
               activate_ports(taken_board_, taken_tx_, mirror_port(taken_tx_)) &&
               read_board(taken_board_, out, in) &&
               out == wanted && ((in ^ wanted) & SWITCH_LINES) == 0;
    };
    return switched() || switched();  // a single failed transfer is tried again
}

void OperaCakeManager::release() {
    const Lock lock{mutex_};
    give_back();
}

void OperaCakeManager::give_back() {
    const uint8_t board = taken_board_;
    if (board == no_port)
        return;

    taken_board_ = no_port;
    if (state_[board].mode == Mode::Frequency && !ranges_.empty())
        apply_target_frequency();
    else
        apply_ports(board);
}

int16_t OperaCakeManager::bearing(uint8_t port) const {
    return port < port_count ? bearings_[port] : no_antenna;
}

void OperaCakeManager::set_bearing(uint8_t port, int16_t degrees) {
    if (port < port_count)
        bearings_[port] = (degrees >= 0 && degrees < 360) ? degrees : no_antenna;
}

void OperaCakeManager::on_frequency_changed(uint64_t freq_hz, rf::Direction direction) {
    const Lock lock{mutex_};
    route_frequency(freq_hz, direction);
}

void OperaCakeManager::transmission_ended() {
    const Lock lock{mutex_};
    set_direction(rf::Direction::Receive);
}

void OperaCakeManager::set_direction(rf::Direction direction) {
    last_direction_ = direction;
    I2cDev_OperaCake::transmitting = direction == rf::Direction::Transmit;
}

void OperaCakeManager::route_frequency(uint64_t freq_hz, rf::Direction direction) {
    last_freq_hz_ = freq_hz;
    set_direction(direction);

    if (taken_board_ != no_port)
        select(direction);

    /* Cheap early-out: this runs on every retune, including fast sweeps. */
    if (!any_frequency_mode_ || ranges_.empty())
        return;

    const uint32_t freq_mhz = static_cast<uint32_t>(freq_hz / 1000000u);

    /* Ranges are in priority order; the last range is the catch-all default. */
    size_t range = 0;
    for (; range < ranges_.size(); range++) {
        if (freq_mhz >= ranges_[range].min_mhz && freq_mhz <= ranges_[range].max_mhz)
            break;
    }
    if (range == ranges_.size())
        range = ranges_.size() - 1;

    current_range_ = static_cast<uint8_t>(range);
    const uint8_t port = direction == rf::Direction::Transmit ? ranges_[range].tx_port : ranges_[range].rx_port;

    for (uint8_t addr : present_boards_) {
        if (state_[addr].mode == Mode::Frequency && addr != taken_board_)
            route(addr, port);
    }
}

/* ---- Persistence -------------------------------------------------------- */

/* The whole config is packed into one comma-separated "cfg" value, which keeps
 * the code (and flash footprint) far smaller than binding ~50 named scalars.
 * Field order: for each of 8 boards mode,PA,PB; then the range count; then
 * min,max,rx_port for each of the 8 range slots; then tx_port + 1 for each
 * slot; then bearing + 2 for each port. The two offsets make 0 mean "missing",
 * which is how fields an older file lacks are read. */

void OperaCakeManager::save() {
    std::string s;
    for (size_t i = 0; i < max_boards; i++) {
        s += to_string_dec_uint(static_cast<uint8_t>(state_[i].mode)) + ',';
        s += to_string_dec_uint(state_[i].PA) + ',';
        s += to_string_dec_uint(state_[i].PB) + ',';
    }
    s += to_string_dec_uint(ranges_.size()) + ',';
    for (size_t i = 0; i < max_ranges; i++) {
        const FreqRange r = (i < ranges_.size()) ? ranges_[i] : FreqRange{0, 0, 0, 0};
        s += to_string_dec_uint(r.min_mhz) + ',';
        s += to_string_dec_uint(r.max_mhz) + ',';
        s += to_string_dec_uint(r.rx_port) + ',';
    }
    for (size_t i = 0; i < max_ranges; i++)
        s += to_string_dec_uint(i < ranges_.size() ? ranges_[i].tx_port + 1 : 0) + ',';
    for (const auto degrees : bearings_)
        s += to_string_dec_uint(degrees + 2) + ',';

    SettingBindings bindings;
    bindings.emplace_back(std::string_view{"cfg"}, &s);
    save_settings(SETTINGS_STORE, bindings);
    has_settings_ = true;  // without a card too: they are in use
}

void OperaCakeManager::load() {
    std::string s;
    SettingBindings bindings;
    bindings.emplace_back(std::string_view{"cfg"}, &s);
    if (!load_settings(SETTINGS_STORE, bindings) || s.empty())
        return;

    const auto fields = split_string(s, ',');
    size_t fi = 0;
    auto next = [&]() -> uint32_t {
        uint32_t v = 0;
        if (fi < fields.size())
            parse_int(fields[fi], v);
        fi++;
        return v;
    };

    const Lock lock{mutex_};
    has_settings_ = true;

    /* Restore per-board mode + manual ports. */
    for (uint8_t i = 0; i < max_boards; i++) {
        const uint32_t m = next();
        const uint32_t pa = next();
        const uint32_t pb = next();
        state_[i].mode = (m == static_cast<uint8_t>(Mode::Frequency)) ? Mode::Frequency : Mode::Manual;
        state_[i].PA = pa <= PB4 ? static_cast<uint8_t>(pa) : static_cast<uint8_t>(PA1);
        state_[i].PB = pb <= PB4 ? static_cast<uint8_t>(pb) : static_cast<uint8_t>(PB1);
    }

    /* Restore the range table (read all 8 slots so the cursor stays aligned). */
    ranges_.clear();
    uint32_t count = next();
    if (count > max_ranges)
        count = max_ranges;
    for (uint32_t i = 0; i < max_ranges; i++) {
        const uint32_t mn = next();
        const uint32_t mx = next();
        const uint8_t port = next() & 0x07;
        if (i < count)
            ranges_.push_back({static_cast<uint16_t>(mn),
                               static_cast<uint16_t>(mx),
                               port,
                               port});
    }
    for (uint32_t i = 0; i < max_ranges; i++) {
        const uint32_t port = next();
        if (i < count && port > 0)
            ranges_[i].tx_port = (port - 1) & 0x07;
    }

    for (uint8_t i = 0; i < port_count; i++) {
        const uint32_t degrees = next();
        if (degrees > 0)
            set_bearing(i, static_cast<int16_t>(degrees) - 2);
    }

    current_range_ = INVALID_RANGE;
    recompute_frequency_flag();
    for (uint8_t board : present_boards_)
        apply_routing(board);
}

}  // namespace operacake

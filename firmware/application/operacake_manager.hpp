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

/*
 * Opera Cake antenna switch controller (I2C / register control only).
 *
 * The board's five switch lines are LCD data bits D0 and D4 to D7 of the
 * PortaPack. A bus switch on the Opera Cake joins the two while the expander's
 * OE bit is low, so OE must stay high whenever a PortaPack is fitted.
 *
 * SAFETY: This driver talks to the on-board PCA9557 I2C GPIO expander ONLY.
 * It NEVER touches the LPC43xx GPIO pins shared with the PortaPack, so it is
 * safe to use with a PortaPack mounted on top of the HackRF + Opera Cake stack.
 * "Time mode" / pseudo-doppler (which drive the board over those shared GPIO
 * lines) are intentionally NOT implemented here and must never be added.
 *
 * Register bit math ported from greatscottgadgets/hackrf
 * firmware/common/operacake.c.
 */

#ifndef __OPERACAKE_MANAGER_HPP__
#define __OPERACAKE_MANAGER_HPP__

#include "ch.h"
#include "rf_path.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace operacake {

/* Secondary-port enum values. These MUST match HackRF's
 * enum operacake_ports (host/libhackrf/src/hackrf.h) exactly. */
enum Port : uint8_t {
    PA1 = 0,
    PA2 = 1,
    PA3 = 2,
    PA4 = 3,
    PB1 = 4,
    PB2 = 5,
    PB3 = 6,
    PB4 = 7,
};

constexpr uint8_t port_count = 8;
constexpr uint8_t no_port = 0xFF;
constexpr int16_t no_antenna = -1;  // bearing of a port without an antenna

/* A0 and B0 always sit on opposite sides, B0 mirrors A0. */
constexpr uint8_t mirror_port(uint8_t port) {
    return (port + 4) % port_count;
}

/* NB: NO Time mode. The GPIO/pin-control path required for time mode conflicts
 * with the PortaPack and is deliberately unreachable from this firmware. */
enum class Mode : uint8_t {
    Manual = 0,
    Frequency = 1,
};

constexpr size_t max_boards = 8;  // I2C addresses 0x18..0x1F, without the codec's
constexpr size_t max_ranges = 8;  // matches HackRF MAX_OPERACAKE_RANGES

/* The ports A0 (the HackRF side) uses in a frequency band, one to receive and
 * one to transmit. A repeater can so use two antennas within one band. */
struct FreqRange {
    uint16_t min_mhz;
    uint16_t max_mhz;
    uint8_t rx_port;
    uint8_t tx_port;
};

class OperaCakeManager {
   public:
    static OperaCakeManager& instance();

    /* The I2C device manager finds the boards, and drops those that stopped
     * answering. This takes its list over and gives each new board its routing.
     * Called from the event loop whenever the list has changed. */
    void sync();

    const std::vector<uint8_t>& boards() const { return present_boards_; }
    bool board_present(uint8_t board) const;
    bool any_board_present() const { return !present_boards_.empty(); }

    /* The only switching primitive. Validates PA/PB and issues a single I2C
     * write to the OUTPUT register. Returns 0 on success, non-zero on a bad
     * combination or I2C failure. */
    uint8_t activate_ports(uint8_t board, uint8_t PA, uint8_t PB);

    /* Reads the switch lines back. False if the board does not answer, if OE
     * is not high, or if a line does not follow the expander's output. */
    bool pins_ok(uint8_t board);

    Mode mode(uint8_t board) const;
    void set_mode(uint8_t board, Mode mode);

    void set_manual_ports(uint8_t board, uint8_t PA, uint8_t PB);
    uint8_t manual_PA(uint8_t board) const;
    uint8_t manual_PB(uint8_t board) const;

    /* Frequency-mode range table (shared by all frequency-mode boards). */
    void clear_ranges();
    const std::vector<FreqRange>& ranges() const { return ranges_; }
    void set_ranges(const std::vector<FreqRange>& ranges);

    /* Called before each retune (thread context only) with the frequency wanted
     * at the antenna, not the LO: receivers tune a quarter of the sample rate
     * away from it, enough to pick the wrong range near an edge. Finds the
     * matching range (last range = catch-all) and switches the frequency-mode
     * boards to its RX or TX port, but only when the port actually changes.
     * Cheap no-op when no board is in Frequency mode or taken over. */
    void on_frequency_changed(uint64_t freq_hz, rf::Direction direction);
    uint8_t current_range() const { return current_range_; }

    /* Lends a board to an app: whatever the board's mode, the hook above then
     * puts A0 on rx_port to receive and on tx_port to transmit. Selects rx_port
     * at once. False if the board did not switch. A missing board is looked for,
     * and switched as soon as it is found. */
    bool take_over(uint8_t board, uint8_t rx_port, uint8_t tx_port);

    /* Switches the lent board ahead of the radio. False if it did not switch,
     * or if no board is lent. */
    bool select(rf::Direction direction);

    /* Ends take_over() and puts the board's own routing back. */
    void release();

    /* Where the antenna on a port points, in degrees, or no_antenna. */
    int16_t bearing(uint8_t port) const;
    void set_bearing(uint8_t port, int16_t degrees);

    /* Cheap early-out flag for the tune hook. */
    bool any_frequency_mode() const { return any_frequency_mode_; }

    /* Persistence (SD card .ini via app_settings). */
    void save() const;
    void load();  // sync() applies it to the boards found later

   private:
    OperaCakeManager() = default;

    void look_for_boards();
    void apply_routing(uint8_t board);
    bool route(uint8_t board, uint8_t port);
    void recompute_frequency_flag();
    void apply_target_frequency();

    struct BoardState {
        uint32_t serial = 0;  // of the device found, 0 if there is none
        Mode mode = Mode::Manual;
        uint8_t PA = PA1;
        uint8_t PB = PB1;
        uint8_t routed = no_port;  // port A0 is on, no_port if not known
    };

    BoardState state_[max_boards]{};
    std::vector<uint8_t> present_boards_{};
    std::vector<FreqRange> ranges_{};
    uint8_t current_range_ = 0xFF;  // INVALID_RANGE
    uint8_t lost_boards_ = 0;       // one bit for each board that stopped answering
    systime_t looked_at_ = 0;

    uint64_t last_freq_hz_ = 0;  // of the last retune
    rf::Direction last_direction_ = rf::Direction::Receive;
    bool any_frequency_mode_ = false;

    uint8_t taken_board_ = no_port;  // lent by take_over()
    uint8_t taken_rx_ = PA1;
    uint8_t taken_tx_ = PA1;

    int16_t bearings_[port_count]{0, 90, 180, 270, no_antenna, no_antenna, no_antenna, no_antenna};
};

}  // namespace operacake

#endif /*__OPERACAKE_MANAGER_HPP__*/

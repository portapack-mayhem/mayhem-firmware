/*
 * Doppler over a LEO pass: u / sqrt(u^2 + tau^2) for u = 0..1 in 32 steps,
 * 1.0 = 32767, 95 % at the end.
 * GPL-3.0-or-later.
 */

#ifndef SATELLITE_TX_PASS_HPP
#define SATELLITE_TX_PASS_HPP

#include <cstdint>

namespace satellite_tx {

constexpr uint32_t pass_segments = 32;
constexpr int16_t pass_curve[33] = {
    0, 3101, 6121, 8988, 11648, 14068, 16236, 18154, 19837, 21304, 22578,
    23683, 24641, 25474, 26198, 26829, 27381, 27865, 28291, 28668, 29001, 29298,
    29562, 29799, 30012, 30203, 30376, 30532, 30674, 30804, 30922, 31030, 31129};

}  // namespace satellite_tx

#endif  // SATELLITE_TX_PASS_HPP

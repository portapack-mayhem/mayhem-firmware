/*
 * Constellation points {I, Q}, outer ring 120.
 * The symbol bits form the index, first bit = MSB.
 * GPL-3.0-or-later.
 */

#ifndef SATELLITE_TX_POINTS_HPP
#define SATELLITE_TX_POINTS_HPP

#include <cstdint>

namespace satellite_tx {

// 8 points at k x 45 degrees, for DQPSK
constexpr int8_t ang8[8][2] = {
    {120, 0},
    {85, 85},
    {0, 120},
    {-85, 85},
    {-120, 0},
    {-85, -85},
    {0, -120},
    {85, -85}};

// 8PSK, DVB-S2
constexpr int8_t psk8[8][2] = {
    {85, 85},
    {120, 0},
    {-120, 0},
    {-85, -85},
    {0, 120},
    {85, -85},
    {-85, 85},
    {0, -120}};

// 16APSK, DVB-S2, gamma = 2.57
constexpr int8_t apsk16[16][2] = {
    {85, 85},
    {85, -85},
    {-85, 85},
    {-85, -85},
    {116, 31},
    {116, -31},
    {-116, 31},
    {-116, -31},
    {31, 116},
    {31, -116},
    {-31, 116},
    {-31, -116},
    {33, 33},
    {33, -33},
    {-33, 33},
    {-33, -33}};

// 16QAM, bits 0-1 on I, bits 2-3 on Q
constexpr int8_t qam16[16][2] = {
    {-120, -120},
    {-120, -40},
    {-120, 120},
    {-120, 40},
    {-40, -120},
    {-40, -40},
    {-40, 120},
    {-40, 40},
    {120, -120},
    {120, -40},
    {120, 120},
    {120, 40},
    {40, -120},
    {40, -40},
    {40, 120},
    {40, 40}};

}  // namespace satellite_tx

#endif  // SATELLITE_TX_POINTS_HPP

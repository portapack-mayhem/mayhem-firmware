/*
 * Copyright (C) 2026 radon
 *
 * This file is part of PortaPack.
 * GPL-3.0-or-later
 */

#include "proc_satellite_tx.hpp"

#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"
#include "satellite_tx_gauss.hpp"
#include "sine_table_int8.hpp"

#include <cstdint>

using Mod = SatelliteTxConfigureMessage::Mod;

namespace {

// Glide from level p to level c along half a cosine; pos runs 0..127 over
// the first half of the symbol. Works for +1/-1 and for the 1/0 keying of CW.
inline int32_t blend(int32_t p, int32_t c, uint32_t pos, int32_t a) {
    const int32_t cosine = sine_table_i8[(pos + 64) & 0xFF];  // 127 .. -127
    return (a * ((p + c) * 128 + (p - c) * cosine)) >> 8;
}

inline int8_t sine(uint32_t phase) {
    return sine_table_i8[phase >> 24];
}

inline int8_t cosine(uint32_t phase) {
    return sine_table_i8[(phase + 0x40000000u) >> 24];
}

}  // namespace

int8_t SatelliteTxProcessor::read_bit(uint32_t index) const {
    if (index >= stream_length_bits) return 0;
    const bool one = (shared_memory.bb_data.data[index >> 3] << (index & 7)) & 0x80;
    if (mod == Mod::CW) return one ? 1 : 0;
    return one ? 1 : -1;
}

// false once the buffer is used up
bool SatelliteTxProcessor::next_symbol() {
    if (bit_index >= stream_length_bits) {
        if (repeats_left == 0) return false;
        // Next pass. NRZ-I and G3RUH state jump here, but that lands in the
        // flags at the start of the frame, and a receiver copes with that.
        repeats_left--;
        bit_index = 0;
    }

    prev_level = level;
    level = read_bit(bit_index++);
    if (bits_per_symbol == 2) {
        q_next = bit_index < stream_length_bits ? read_bit(bit_index) : -1;  // pad an odd stream with 0
        bit_index++;
        if (mod == Mod::QPSK) {
            q_prev = q_level;
            q_level = q_next;
        } else {
            q_switched = false;  // OQPSK: Q changes at the middle of the symbol
        }
    }
    // Gaussian look-ahead; past the end it is the first bit of the next pass
    next_level = read_bit(bit_index < stream_length_bits || repeats_left == 0 ? bit_index : 0);

    if (progress_notice != 0) {
        progress_count += bits_per_symbol;
        if (progress_count >= progress_notice) {
            progress_count -= progress_notice;
            txprogress_message.progress++;
            txprogress_message.done = false;
            shared_memory.application_queue.push(txprogress_message);
        }
    }
    return true;
}

void SatelliteTxProcessor::finish() {
    active = false;
    txprogress_message.done = true;
    shared_memory.application_queue.push(txprogress_message);
}

void SatelliteTxProcessor::execute(const buffer_c8_t& buffer) {
    for (size_t i = 0; i < buffer.count; i++) {
        if (!active) {
            buffer.p[i] = {0, 0};
            continue;
        }

        const uint32_t position = symbol_clock >> 24;  // 0..255 in the symbol
        int32_t re = 0, im = 0;

        switch (mod) {
            case Mod::BPSK:
            case Mod::CW:
                re = (position < 128) ? blend(prev_level, level, position, amplitude) : level * amplitude;
                break;

            case Mod::QPSK:
            case Mod::OQPSK: {
                re = (position < 128) ? blend(prev_level, level, position, amplitude_iq) : level * amplitude_iq;
                if (mod == Mod::QPSK) {
                    im = (position < 128) ? blend(q_prev, q_level, position, amplitude_iq) : q_level * amplitude_iq;
                } else {
                    if (position >= 128 && !q_switched) {
                        q_prev = q_level;
                        q_level = q_next;
                        q_switched = true;
                    }
                    im = (position >= 128) ? blend(q_prev, q_level, position - 128, amplitude_iq) : q_level * amplitude_iq;
                }
                break;
            }

            case Mod::AFSK: {
                audio_phase += (level > 0) ? mark_step : space_step;
                phase += (uint32_t)(int32_t)(((int64_t)deviation_step * sine(audio_phase)) >> 7);
                re = cosine(phase);
                im = sine(phase);
                break;
            }

            case Mod::GFSK_BT05:
            case Mod::GFSK_BT03: {
                const uint32_t j = position >> 2;  // 0..63
                const int32_t f = next_level * gauss[j] + level * gauss[j + 64] + prev_level * gauss[j + 128];
                phase += (uint32_t)(int32_t)(((int64_t)deviation_step * f) >> 14);
                re = cosine(phase);
                im = sine(phase);
                break;
            }

            case Mod::FSK:
            default:
                phase += (uint32_t)(level * deviation_step);
                re = cosine(phase);
                im = sine(phase);
                break;
        }

        buffer.p[i] = {(int8_t)re, (int8_t)im};

        const uint32_t before = symbol_clock;
        symbol_clock += symbol_step;
        if (symbol_clock < before && !next_symbol()) finish();
    }
}

void SatelliteTxProcessor::configure(const SatelliteTxConfigureMessage& message) {
    active = false;

    // Zero length means stop.
    if (message.stream_length_bits == 0 || message.baud == 0 || message.baud > SATELLITE_TX_SAMPLERATE / 4 ||
        message.mod >= (uint8_t)Mod::COUNT)
        return;

    mod = static_cast<Mod>(message.mod);
    bits_per_symbol = (mod == Mod::QPSK || mod == Mod::OQPSK) ? 2 : 1;
    gauss = (mod == Mod::GFSK_BT03) ? satellite_tx::gauss_bt03 : satellite_tx::gauss_bt05;

    stream_length_bits = message.stream_length_bits > max_bits ? max_bits : message.stream_length_bits;
    progress_notice = message.progress_notice;
    progress_count = 0;
    bit_index = 0;
    repeats_left = message.repeat > 1 ? message.repeat - 1 : 0;

    // baud is the bit rate, so QPSK runs at half of it
    const uint32_t symbol_rate = message.baud / bits_per_symbol;
    if (symbol_rate == 0) return;
    symbol_step = (uint32_t)(((uint64_t)symbol_rate << 32) / SATELLITE_TX_SAMPLERATE);
    symbol_clock = 0;

    const uint32_t deviation_hz = message.deviation_hz > SATELLITE_TX_SAMPLERATE / 4 ? SATELLITE_TX_SAMPLERATE / 4 : message.deviation_hz;
    deviation_step = (int32_t)(((uint64_t)deviation_hz << 32) / SATELLITE_TX_SAMPLERATE);
    phase = 0;

    audio_phase = 0;
    mark_step = (uint32_t)((1200ULL << 32) / SATELLITE_TX_SAMPLERATE);
    space_step = (uint32_t)((2200ULL << 32) / SATELLITE_TX_SAMPLERATE);

    txprogress_message.progress = 0;
    txprogress_message.done = false;

    // First symbol starts at full level, there is nothing to glide from.
    const int8_t idle = (mod == Mod::CW) ? 0 : 1;
    level = idle;
    q_level = 1;
    next_symbol();
    prev_level = (mod == Mod::CW) ? 0 : level;
    q_prev = q_level = q_next;
    q_switched = true;

    active = true;
}

void SatelliteTxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::SatelliteTxConfigure)
        configure(*reinterpret_cast<const SatelliteTxConfigureMessage*>(message));
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<SatelliteTxProcessor>()};
    event_dispatcher.run();
    return 0;
}

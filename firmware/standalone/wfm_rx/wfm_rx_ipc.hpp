// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef __WFM_RX_IPC_H__
#define __WFM_RX_IPC_H__

#include <cstdint>

// Private IPC struct shared ONLY between wfm_rx.ppmp (M0) and wfm_rx.ppbb (M4).
// Zero dependency on main firmware message.hpp or portapack_shared_memory.hpp.
struct WfmRxIPC {
    static constexpr uint32_t kBasebandSampleRate = 3'072'000U;
    static constexpr uint32_t kAudioSampleRate = 48'000U;
    static constexpr int32_t kTuningOffsetHz = -static_cast<int32_t>(kBasebandSampleRate / 4U);  // -768 kHz

    // M0 -> M4 configuration
    volatile uint32_t config_seq;
    volatile uint8_t bw_index;   // 0 = 200k, 1 = 180k, 2 = 80k
    volatile uint8_t stereo_en;  // 0 = Mono, 1 = Stereo
    volatile uint8_t reserved[2];

    // M4 -> M0 live telemetry
    volatile uint32_t audio_blocks;
    volatile uint32_t missed_buffers;
    volatile uint16_t rf_level;      // 0..100 normalized channel signal bar
    volatile uint16_t audio_level;   // 0..100 normalized audio bar
    volatile uint8_t stereo_locked;  // 0 = Mono, 1 = 19 kHz pilot locked
    volatile uint8_t stereo_blend;   // 0..100 %
    volatile uint8_t pad[2];
};

#endif /* __WFM_RX_IPC_H__ */

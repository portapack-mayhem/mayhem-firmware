/* Opt-in PCM ReplayConfig extension. Existing messages and legacy users retain
 * their layout and behavior; only PAPL casts ReplayConfig to this type. */
#ifndef AUDIO_PLAYBACK_CONFIG_HPP
#define AUDIO_PLAYBACK_CONFIG_HPP
#include "message.hpp"
namespace audio::playback {
struct PcmReplayConfig : ReplayConfig {
    PcmReplayConfig()
        : ReplayConfig{2048, 3} {}
    uint32_t sample_rate{}, bits_per_sample{}, source_samples{};
    // M0 writes producer_eof, M4 writes started/done/consumed. All shared
    // mutable fields are aligned 32-bit words. Payload FIFOs provide barriers.
    volatile uint32_t producer_eof{}, started{}, playback_done{}, consumed_samples{}, fault{};
};
}  // namespace audio::playback
#endif

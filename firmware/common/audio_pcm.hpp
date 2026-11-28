/* RF-independent PCM helpers. No RTOS, allocation or hardware dependencies. */
#ifndef AUDIO_PCM_HPP
#define AUDIO_PCM_HPP
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace audio::pcm {
// Initial DSP deliberately uses sample selection/ZOH only. Upsampling produces
// spectral images; downsampling folds content above 24 kHz without an anti-alias
// filter. Synchronization removes delivery artifacts, not these DSP limitations.
// Bound steady-state source advance to two samples/frame (plus one final
// skipped sample at EOF) and SD throughput to 192 kB/s for mono PCM16.
// A 32-frame fill reads at most 65 source samples. Minimum voice rate: 8 kHz.
constexpr uint32_t min_rate = 8000, max_rate = 96000, output_rate = 48000;
inline bool valid_format(uint32_t rate, uint32_t bits) {
    return rate >= min_rate && rate <= max_rate && (bits == 8 || bits == 16);
}
inline int16_t decode(const uint8_t* p, uint32_t bits) {
    return bits == 8 ? (int32_t(p[0]) - 128) * 256 : int16_t(uint16_t(p[0]) | (uint16_t(p[1]) << 8));
}
enum class Result { Sample,
                    End,
                    Starved };
class Zoh {
   public:
    bool reset(uint32_t rate, uint32_t samples) {
        *this = {};
        if (rate < min_rate || rate > max_rate) return false;
        rate_ = rate;
        total_ = samples;
        remaining_ = (uint64_t(samples) * output_rate + rate - 1) / rate;
        advance_ = 1;
        return true;
    }
    // next_sample is nonblocking; false means starvation, never EOF. The known
    // data-chunk length determines EOF. Preserve state across every block.
    template <class Next>
    Result next(int16_t& output, Next&& next_sample) {
        if (!remaining_) return Result::End;
        while (advance_) {
            if (consumed_ >= total_ || !next_sample(sample_)) return Result::Starved;
            ++consumed_;
            --advance_;
        }
        output = sample_;
        if (rate_ == output_rate) {
            advance_ = 1;  // Direct PCM identity, no phase/SRC work at 48 kHz.
        } else {
            phase_ += rate_;
            advance_ = phase_ / output_rate;
            phase_ %= output_rate;
        }
        --remaining_;
        // Consume a final skipped sample for downsampling, including N=2 at
        // 96 kHz. It is source data, but must not produce an extra output frame.
        if (!remaining_) {
            while (consumed_ < total_) {
                int16_t ignored;
                if (!next_sample(ignored)) return Result::Starved;
                ++consumed_;
            }
        }
        return Result::Sample;
    }
    uint32_t consumed() const { return consumed_; }
    uint64_t remaining() const { return remaining_; }

   private:
    uint64_t remaining_{};
    uint32_t rate_{}, total_{}, consumed_{}, phase_{}, advance_{};
    int16_t sample_{};
};

// PCM-only bounded reader state, shared with host tests. Short reads accumulate
// until a complete, sample-aligned payload is ready; premature zero is an error.
enum class FillResult { Ready,
                        Cancelled,
                        Error };
class Input {
   public:
    bool reset(uint32_t bytes, uint32_t alignment) {
        remaining_ = bytes;
        alignment_ = alignment;
        return (alignment == 1 || alignment == 2) && bytes % alignment == 0;
    }
    uint32_t remaining() const { return remaining_; }
    template <class Read, class Cancel>
    FillResult fill(uint8_t* data, size_t capacity, size_t& used, Read&& read, Cancel&& cancel) {
        used = 0;
        if (!alignment_ || capacity % alignment_) return FillResult::Error;
        const size_t wanted = remaining_ < capacity ? remaining_ : capacity;
        while (used < wanted) {
            if (cancel()) return FillResult::Cancelled;
            const size_t count = wanted - used < 512 ? wanted - used : 512;
            size_t actual = 0;
            if (!read(data + used, count, actual) || !actual || actual > count) return FillResult::Error;
            used += actual;
        }
        if (cancel()) return FillResult::Cancelled;
        remaining_ -= used;
        return FillResult::Ready;
    }

   private:
    uint32_t remaining_{}, alignment_{};
};
// DMA block k finishes at TC k+1. One further 32-frame silence block covers
// the <=16-frame hardware pipeline. Empty input also drains two silent blocks.
class Drain {
   public:
    void queued(bool source_end) {
        if (source_end && !completion_) completion_ = block_ + 2;
        ++block_;
    }
    bool complete(uint32_t completions, bool producer_eof) const {
        return completion_ && producer_eof && completions >= completion_;
    }

   private:
    uint32_t block_{}, completion_{};
};

struct WaveInfo {
    uint32_t rate{}, bits{}, data_offset{}, data_bytes{};
    char title[33]{};
};
inline uint32_t le32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
inline uint16_t le16(const uint8_t* p) {
    return p[0] | (uint16_t(p[1]) << 8);
}
// read_at must return true only for an exact, successful read. Chunk arithmetic
// is 64-bit; no guessed header layout, unbounded tag scan or cached-path reuse.
template <class Read>
bool parse_wave(uint64_t size, Read&& read_at, WaveInfo& info) {
    info = {};
    uint8_t h[40];
    if (size < 12 || !read_at(0, h, 12) || std::memcmp(h, "RIFF", 4) || std::memcmp(h + 8, "WAVE", 4)) return false;
    const uint64_t end = uint64_t(le32(h + 4)) + 8;
    if (end < 12 || end > size || end > 0xffffffffULL) return false;
    bool fmt = false, data = false;
    uint64_t pos = 12;
    unsigned chunks = 0;
    while (pos < end) {
        if (++chunks > 1024 || end - pos < 8 || !read_at(pos, h, 8)) return false;
        const uint32_t length = le32(h + 4);
        const uint64_t payload = pos + 8, next = payload + length + (length & 1);
        if (next > end) return false;
        if (!std::memcmp(h, "fmt ", 4)) {
            if (fmt || length < 16 || !read_at(payload, h, 16)) return false;
            info.rate = le32(h + 4);
            info.bits = le16(h + 14);
            if (le16(h + 2) != 1 || !valid_format(info.rate, info.bits) ||
                le16(h + 12) != info.bits / 8 || le32(h + 8) != info.rate * (info.bits / 8)) return false;
            const uint16_t tag = le16(h);
            if (tag == 0xfffe) {  // WAVE_FORMAT_EXTENSIBLE, integer PCM only.
                if (length < 40 || !read_at(payload + 16, h + 16, 24)) return false;
                const uint16_t cb_size = le16(h + 16);
                if (cb_size < 22 || cb_size > length - 18 || le16(h + 18) != info.bits) return false;
                static constexpr uint8_t pcm_guid[16] = {
                    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
                    0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71};
                if (std::memcmp(h + 24, pcm_guid, sizeof(pcm_guid))) return false;
                const uint32_t mask = le32(h + 20);
                // Mono: unspecified or one defined speaker position.
                if ((mask & ~0x0003ffffU) || (mask && (mask & (mask - 1)))) return false;
            } else if (tag != 1) {
                return false;
            }
            fmt = true;
        } else if (!std::memcmp(h, "data", 4)) {
            if (data) return false;
            info.data_offset = payload;
            info.data_bytes = length;
            data = true;
        } else if (!std::memcmp(h, "LIST", 4) && length >= 4) {
            if (!read_at(payload, h, 4)) return false;
            if (!std::memcmp(h, "INFO", 4)) {
                uint64_t tag = payload + 4;
                unsigned tags = 0;
                while (tag < payload + length) {
                    if (++tags > 1024 || payload + length - tag < 8 || !read_at(tag, h, 8)) return false;
                    const uint32_t n = le32(h + 4);
                    const uint64_t after = tag + 8 + n + (n & 1);
                    if (after > payload + length) return false;
                    if (!std::memcmp(h, "INAM", 4)) {
                        const size_t count = n < 32 ? n : 32;
                        if (count && !read_at(tag + 8, info.title, count)) return false;
                        info.title[count] = 0;
                    }
                    tag = after;
                }
            }
        }
        pos = next;
    }
    return fmt && data && info.data_bytes % (info.bits / 8) == 0;
}
}  // namespace audio::pcm
#endif

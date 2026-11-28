#include "doctest.h"
#include "audio_pcm.hpp"
#include <algorithm>
#include <cstring>
#include <vector>
#include <string>

using namespace audio::pcm;

TEST_CASE("PCM decoding preserves signed PCM16 and unsigned PCM8") {
    const uint8_t zero[]{0, 0}, min[]{0, 128}, max[]{255, 127};
    CHECK(decode(zero, 16) == 0);
    CHECK(decode(min, 16) == -32768);
    CHECK(decode(max, 16) == 32767);
    for (int i = 0; i < 256; ++i) {
        const uint8_t p[]{uint8_t(i)};
        CHECK(decode(p, 8) == (i - 128) * 256);
    }
}

TEST_CASE("ZOH matches rational reference across source and DMA boundaries") {
    for (const uint32_t rate : {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 88200, 96000}) {
        for (uint32_t count : {0, 1, 2, 31, 32, 33, 127, 128, 129, 1023, 1024, 1025, 2049}) {
            Zoh z;
            REQUIRE(z.reset(rate, count));
            uint32_t read = 0;
            uint64_t outputs = 0;
            const uint64_t expected = (uint64_t(count) * 48000 + rate - 1) / rate;
            // The reader presents samples in order, including crossings of a
            // 2048-byte source buffer. DMA block boundaries do not reset z.
            auto next = [&](int16_t& s) {
                if (read == count) return false;
                s = int16_t(read++ % 30000);
                return true;
            };
            while (outputs < expected) {
                for (unsigned frame = 0; frame < 32 && outputs < expected; ++frame) {
                    int16_t sample{};
                    REQUIRE(z.next(sample, next) == Result::Sample);
                    CHECK(sample == int16_t(((outputs * rate) / 48000) % 30000));
                    ++outputs;
                }
            }
            int16_t sample{};
            CHECK(z.next(sample, next) == Result::End);
            CHECK(outputs == expected);
            CHECK(read == count);
            CHECK(z.consumed() == count);
            CHECK(z.remaining() == 0);
        }
    }
}

TEST_CASE("ZOH has exact long fractional duration and repeatable reset") {
    for (uint32_t rate : {12000, 22050, 24000, 32000, 44100, 48000, 96000}) {
        Zoh z;
        for (unsigned run = 0; run < 2; ++run) {
            REQUIRE(z.reset(rate, rate * 20));
            uint32_t read = 0, output = 0;
            int16_t s{};
            auto next = [&](int16_t& value) { value = read++ % 30000; return true; };
            while (z.next(s, next) == Result::Sample) ++output;
            CHECK(output == 960000);
            CHECK(read == rate * 20);
        }
    }
    Zoh z;
    CHECK_FALSE(z.reset(0, 1));
    CHECK_FALSE(z.reset(7999, 1));
    CHECK_FALSE(z.reset(96001, 1));
    REQUIRE(z.reset(48000, 1));
    int16_t s = 123;
    CHECK(z.next(s, [](int16_t&) { return false; }) == Result::Starved);
    CHECK(z.consumed() == 0);
    REQUIRE(z.reset(48000, 1));
    CHECK(z.next(s, [](int16_t& v) { v = -123; return true; }) == Result::Sample);
    CHECK(s == -123);
}

TEST_CASE("Bounded PCM input handles short reads, partial final payload and cancellation") {
    for (uint32_t bytes : {0, 2, 30, 32, 2046, 2048, 2050, 6144, 6146}) {
        Input input;
        REQUIRE(input.reset(bytes, 2));
        std::vector<uint8_t> source(bytes + 100, 0xee);  // trailing metadata
        for (uint32_t i = 0; i < bytes; ++i) source[i] = i % 251;
        std::vector<uint8_t> actual;
        uint32_t cursor = 0;
        do {
            uint8_t buffer[2048]{};
            size_t used = 999;
            auto read = [&](void* p, size_t requested, size_t& result) {
                CHECK(requested <= 512);
                result = std::min<size_t>(7, requested);  // deliberately odd short reads
                CHECK(cursor + result <= bytes);
                std::memcpy(p, source.data() + cursor, result);
                cursor += result;
                return true;
            };
            REQUIRE(input.fill(buffer, sizeof(buffer), used, read, [] { return false; }) == FillResult::Ready);
            CHECK(used % 2 == 0);
            actual.insert(actual.end(), buffer, buffer + used);
        } while (input.remaining());
        CHECK(cursor == bytes);
        CHECK(std::equal(actual.begin(), actual.end(), source.begin()));
    }
    Input input;
    CHECK_FALSE(input.reset(3, 2));
    for (int repeat = 0; repeat < 2; ++repeat) {
        REQUIRE(input.reset(10, 2));
        uint8_t buffer[16]{};
        size_t used;
        int reads = 0;
        auto read = [&](void* p, size_t, size_t& n) { ++reads; n = 2; std::memset(p, 0, 2); return true; };
        CHECK(input.fill(buffer, 16, used, read, [&] { return reads == 2; }) == FillResult::Cancelled);
        CHECK(reads == 2);
        REQUIRE(input.reset(10, 2));
        CHECK(input.fill(buffer, 16, used, [](void*, size_t, size_t& n) { n=0; return true; }, [] { return false; }) == FillResult::Error);
        CHECK(input.fill(buffer, 16, used, [](void*, size_t, size_t&) { return false; }, [] { return false; }) == FillResult::Error);
    }
}

TEST_CASE("Codec drain is distinct from source EOF and handles short prefills") {
    for (uint32_t frames : {0, 1, 31, 32, 33, 64, 127, 128, 129, 960000}) {
        for (unsigned repeat = 0; repeat < 2; ++repeat) {
            Drain drain;
            const uint32_t last_block = frames ? (frames - 1) / 32 : 0;
            for (uint32_t block = 0; block <= last_block; ++block) drain.queued(block == last_block);
            CHECK_FALSE(drain.complete(last_block + 1, true));  // final TC alone is insufficient
            CHECK_FALSE(drain.complete(last_block + 2, false));
            CHECK(drain.complete(last_block + 2, true));
            drain.queued(true);  // silence refills cannot extend the drain target
            CHECK(drain.complete(last_block + 2, true));
        }
    }
}

namespace {
void put16(std::vector<uint8_t>& v, uint16_t n) {
    v.push_back(n);
    v.push_back(n >> 8);
}
void put32(std::vector<uint8_t>& v, uint32_t n) {
    for (int i = 0; i < 4; ++i) v.push_back(n >> (8 * i));
}
void chunk(std::vector<uint8_t>& v, const char* id, const std::vector<uint8_t>& payload) {
    v.insert(v.end(), id, id + 4);
    put32(v, payload.size());
    v.insert(v.end(), payload.begin(), payload.end());
    if (payload.size() & 1) v.push_back(0);
}
std::vector<uint8_t> wave(uint32_t rate, uint16_t bits, unsigned samples) {
    std::vector<uint8_t> v{'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E'}, fmt;
    put16(fmt, 1);
    put16(fmt, 1);
    put32(fmt, rate);
    put32(fmt, rate * (bits / 8));
    put16(fmt, bits / 8);
    put16(fmt, bits);
    chunk(v, "JUNK", {1, 2, 3});  // padded noncanonical header
    chunk(v, "fmt ", fmt);
    chunk(v, "data", std::vector<uint8_t>(samples * (bits / 8), 0));
    std::vector<uint8_t> tags{'I', 'N', 'F', 'O'};
    chunk(tags, "INAM", {'T', 'o', 'n', 'e', 0});
    chunk(v, "LIST", tags);
    const uint32_t length = v.size() - 8;
    for (int i = 0; i < 4; ++i) v[4 + i] = length >> (i * 8);
    return v;
}
bool parse(const std::vector<uint8_t>& v, WaveInfo& info) {
    return parse_wave(v.size(), [&](uint64_t at, void* p, size_t n) {
        if (at > v.size() || n > v.size()-at) return false;
        std::memcpy(p,v.data()+at,n); return true; }, info);
}
}  // namespace
TEST_CASE("RIFF PCM parser validates chunks, alignment, rates and truncated metadata") {
    WaveInfo info;
    for (unsigned bits : {8, 16})
        for (unsigned n : {0, 1, 2, 33, 2049}) {
            auto v = wave(44100, bits, n);
            REQUIRE(parse(v, info));
            CHECK(info.rate == 44100);
            CHECK(info.bits == bits);
            CHECK(info.data_bytes == n * (bits / 8));
            CHECK(std::string(info.title) == "Tone");
            v.pop_back();
            CHECK_FALSE(parse(v, info));
        }
    auto v = wave(0, 16, 32);
    CHECK_FALSE(parse(v, info));
    v = wave(96001, 16, 32);
    CHECK_FALSE(parse(v, info));
    v = wave(48000, 16, 32);
    v[0] = 'X';
    CHECK_FALSE(parse(v, info));
    v = wave(48000, 16, 32);
    v[4] = 255;
    CHECK_FALSE(parse(v, info));
    v = wave(48000, 16, 32);
    v[32] = 3;
    CHECK_FALSE(parse(v, info));  // non-PCM format
    v = wave(48000, 16, 32);
    v[52] = 63;
    CHECK_FALSE(parse(v, info));  // odd PCM16 payload
    v = wave(48000, 16, 32);
    v[16] = 255;
    CHECK_FALSE(parse(v, info));  // overflowing chunk
    // Strict exact-read adapter rejects short reads of otherwise valid headers.
    v = wave(48000, 16, 1);
    CHECK_FALSE(parse_wave(v.size(), [](uint64_t, void*, size_t) { return false; }, info));
}

TEST_CASE("48 kHz PCM16 identity covers every input bit pattern") {
    Zoh z;
    REQUIRE(z.reset(48000, 65536));
    uint32_t index = 0;
    auto next = [&](int16_t& s) {
        const uint8_t bytes[]{uint8_t(index), uint8_t(index >> 8)};
        s = decode(bytes, 16);
        ++index;
        return true;
    };
    for (uint32_t n = 0; n < 65536; ++n) {
        int16_t sample{};
        REQUIRE(z.next(sample, next) == Result::Sample);
        CHECK(sample == int16_t(n));
    }
    CHECK(index == 65536);
}

TEST_CASE("PCM phases survive short file reads, right-aligned source buffers and padded DMA blocks") {
    for (uint32_t rate : {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 88200, 96000, 12345, 19999}) {
        for (uint32_t samples : {1, 17, 1023, 1024, 1025, 3073}) {
            std::vector<uint8_t> file;
            for (uint32_t i = 0; i < samples; ++i) put16(file, uint16_t(int16_t(int32_t(i) - 1500)));
            file.insert(file.end(), 100, 0xee);  // metadata must never reach decoder
            Input input;
            REQUIRE(input.reset(samples * 2, 2));
            uint8_t payload[2048];
            size_t valid = 0, cursor = 0, file_cursor = 0;
            Zoh z;
            REQUIRE(z.reset(rate, samples));
            auto next = [&](int16_t& value) {
                if (cursor == valid) {
                    const auto r = input.fill(payload, sizeof(payload), valid, [&](void* p, size_t n, size_t& actual) {
                            actual = std::min<size_t>(7,n);
                            std::memcpy(p,file.data()+file_cursor,actual);
                            file_cursor += actual;
                            return true; }, [] { return false; });
                    if (r != FillResult::Ready || !valid) return false;
                    std::memmove(payload + sizeof(payload) - valid, payload, valid);
                    cursor = 0;
                }
                value = decode(payload + sizeof(payload) - valid + cursor, 16);
                cursor += 2;
                return true;
            };
            const uint64_t count = (uint64_t(samples) * 48000 + rate - 1) / rate;
            uint64_t produced = 0;
            do {
                for (int i = 0; i < 32; ++i) {
                    int16_t value = 0;
                    const auto result = z.next(value, next);
                    if (produced < count) {
                        REQUIRE(result == Result::Sample);
                        CHECK(value == int16_t(int32_t(produced * rate / 48000) - 1500));
                    } else {
                        CHECK(result == Result::End);
                        CHECK(value == 0);
                    }
                    ++produced;
                }
            } while (z.remaining());
            CHECK(file_cursor == samples * 2);
            CHECK(z.consumed() == samples);
            CHECK(input.remaining() == 0);
        }
    }
}

namespace {
void set16(std::vector<uint8_t>& v, size_t offset, uint16_t value) {
    v[offset] = value;
    v[offset + 1] = value >> 8;
}
void set32(std::vector<uint8_t>& v, size_t offset, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) v[offset + i] = value >> (8 * i);
}
std::vector<uint8_t> wavex(uint32_t rate, uint16_t bits, unsigned samples,
                           bool fact = true, uint32_t mask = 4, unsigned fmt_size = 40) {
    std::vector<uint8_t> v{'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E'}, fmt;
    put16(fmt, 0xfffe);
    put16(fmt, 1);
    put32(fmt, rate);
    put32(fmt, rate * (bits / 8));
    put16(fmt, bits / 8);
    put16(fmt, bits);
    put16(fmt, 22);
    put16(fmt, bits);
    put32(fmt, mask);
    // Construct the PCM GUID by fields, independently of the parser's byte array.
    put32(fmt, 1);
    put16(fmt, 0);
    put16(fmt, 0x0010);
    fmt.insert(fmt.end(), {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71});
    fmt.resize(fmt_size);
    chunk(v, "fmt ", fmt);
    if (fact) {
        std::vector<uint8_t> frames;
        put32(frames, samples);
        chunk(v, "fact", frames);
    }
    chunk(v, "data", std::vector<uint8_t>(samples * (bits / 8), 0x55));
    std::vector<uint8_t> tags{'I', 'N', 'F', 'O'}, title(30, 0);
    std::memcpy(title.data(), "Tone", 4);
    chunk(tags, "INAM", title);  // LIST payload 42 bytes, as in the Audacity reports.
    chunk(v, "LIST", tags);
    set32(v, 4, v.size() - 8);
    return v;
}
}  // namespace

TEST_CASE("WAVEX accepts full-width PCM8/PCM16 mono with or without fact") {
    WaveInfo info;
    for (uint32_t rate : {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 88200, 96000})
        for (uint16_t bits : {8, 16})
            for (unsigned samples : {0, 1, 2, 33})
                for (bool fact : {false, true}) {
                    const auto v = wavex(rate, bits, samples, fact);
                    REQUIRE(parse(v, info));
                    CHECK(info.rate == rate);
                    CHECK(info.bits == bits);
                    CHECK(info.data_offset == (fact ? 80 : 68));
                    CHECK(info.data_bytes == samples * (bits / 8));
                    CHECK(std::string(info.title) == "Tone");
                    const size_t metadata = info.data_offset + info.data_bytes + (info.data_bytes & 1);
                    CHECK(std::memcmp(v.data() + metadata, "LIST", 4) == 0);
                }
}

TEST_CASE("Reported Audacity WAVEX layouts identify only the PCM data payload") {
    WaveInfo info;
    for (uint32_t rate : {12000, 24000}) {
        const uint32_t frames = rate == 12000 ? 273915 : 547829;
        const uint32_t bytes = rate == 12000 ? 547830 : 1095658;
        auto v = wavex(rate, 16, frames);
        REQUIRE(v.size() == (rate == 12000 ? 547960 : 1095788));
        CHECK(le32(v.data() + 16) == 40);
        CHECK(le32(v.data() + 40) == 4);
        CHECK(le32(v.data() + 64) == 4);
        CHECK(le32(v.data() + 68) == frames);
        REQUIRE(parse(v, info));
        CHECK(info.data_offset == 80);
        CHECK(info.data_bytes == bytes);
        CHECK(info.data_bytes / (info.bits / 8) == frames);
        CHECK(le32(v.data() + info.data_offset + bytes + 4) == 42);
        // fact is advisory metadata: a bogus frame count must not extend audio.
        set32(v, 68, 0xffffffffU);
        REQUIRE(parse(v, info));
        CHECK(info.data_bytes == bytes);
        std::vector<uint8_t> junk;
        chunk(junk, "JUNK", {1, 2, 3});
        v.insert(v.begin() + 72, junk.begin(), junk.end());
        set32(v, 4, v.size() - 8);
        REQUIRE(parse(v, info));
        CHECK(info.data_offset == 80 + junk.size());
        CHECK(info.data_bytes == bytes);
    }
}

TEST_CASE("WAVEX validates the complete PCM GUID and mono speaker mask") {
    WaveInfo info;
    for (unsigned byte = 0; byte < 16; ++byte) {
        auto v = wavex(48000, 16, 1);
        v[44 + byte] ^= 0x80;  // Includes every GUID-tail byte, not only Data1.
        CHECK_FALSE(parse(v, info));
    }
    for (uint32_t subformat : {2, 3, 6, 7}) {
        auto v = wavex(48000, 16, 1);
        set32(v, 44, subformat);  // ADPCM, IEEE float, A-law, mu-law.
        CHECK_FALSE(parse(v, info));
    }
    for (uint32_t mask : {0U, 0x1U, 0x2U, 0x4U, 0x20000U})
        CHECK(parse(wavex(48000, 16, 1, true, mask), info));
    for (unsigned bit = 0; bit < 18; ++bit)
        CHECK(parse(wavex(48000, 8, 1, false, 1U << bit), info));
    for (uint32_t mask : {0x3U, 0x5U, 0x6U, 0x3ffffU, 0x40000U, 0x40004U, 0x80000000U, 0xffffffffU})
        CHECK_FALSE(parse(wavex(48000, 16, 1, true, mask), info));
}

TEST_CASE("WAVEX rejects incomplete or inconsistent format extensions") {
    WaveInfo info;
    for (unsigned length : {0, 15, 16, 17, 18, 22, 38, 39})
        CHECK_FALSE(parse(wavex(48000, 16, 1, true, 4, length), info));
    for (uint16_t cb : {0, 1, 20, 21, 23, 24, 65535}) {
        auto v = wavex(48000, 16, 1);
        set16(v, 36, cb);
        CHECK_FALSE(parse(v, info));
    }
    // Declared extra extension bytes may be skipped only within the fmt chunk.
    auto v = wavex(48000, 16, 1, false, 4, 42);
    set16(v, 36, 24);
    CHECK(parse(v, info));
    v = wavex(48000, 16, 1, false, 4, 41);
    set16(v, 36, 23);
    CHECK(parse(v, info));  // Odd fmt length has its required pad byte.
    v.erase(v.begin() + 61);
    set32(v, 4, v.size() - 8);
    CHECK_FALSE(parse(v, info));  // Missing fmt padding.
    v = wavex(48000, 8, 1, false);
    v.erase(v.begin() + 69);
    set32(v, 4, v.size() - 8);
    CHECK_FALSE(parse(v, info));  // Missing odd PCM8 data padding.
    const auto complete = wavex(48000, 16, 1);
    for (size_t end = 36; end < 60; ++end) {
        v.assign(complete.begin(), complete.begin() + end);
        set32(v, 4, v.size() - 8);
        CHECK_FALSE(parse(v, info));
    }
    CHECK_FALSE(parse_wave(complete.size(), [&](uint64_t at, void* p, size_t n) {
        if (at == 36 && n == 24) return false; // exact-read adapter fails extension read
        std::memcpy(p, complete.data() + at, n); return true; }, info));
    v = complete;
    v.pop_back();
    CHECK_FALSE(parse(v, info));  // Truncated LIST payload.
    v = complete;
    set32(v, 64, 0xffffffffU);
    CHECK_FALSE(parse(v, info));  // fact payload exceeds RIFF bounds.
    v = complete;
    set32(v, 76, 1);
    CHECK_FALSE(parse(v, info));  // Incomplete PCM16 sample.
    v = complete;
    v[0] = 'X';
    CHECK_FALSE(parse(v, info));
    v = complete;
    set32(v, 4, 0xffffffffU);
    CHECK_FALSE(parse(v, info));
}

TEST_CASE("WAVEX retains strict channel, width, valid-bit, rate and alignment constraints") {
    WaveInfo info;
    for (uint16_t bits : {8, 16}) {
        const auto good = wavex(48000, bits, 2);
        for (uint16_t valid : {0, 1, 7, 8, 12, 15, 16, 17, 24, 65535}) {
            if (valid == bits) continue;
            auto v = good;
            set16(v, 38, valid);
            CHECK_FALSE(parse(v, info));
        }
        for (uint16_t alignment : {0, 1, 2, 3, 4}) {
            if (alignment == bits / 8) continue;
            auto v = good;
            set16(v, 32, alignment);
            CHECK_FALSE(parse(v, info));
        }
        for (uint32_t byte_rate : {0U, 48000U * (bits / 8) - 1, 48000U * (bits / 8) + 1}) {
            auto v = good;
            set32(v, 28, byte_rate);
            CHECK_FALSE(parse(v, info));
        }
        for (uint32_t mask : {0, 3, 4}) {
            auto v = good;
            set16(v, 22, 2);
            set16(v, 32, 2 * (bits / 8));
            set32(v, 28, 48000 * 2 * (bits / 8));
            set32(v, 40, mask);
            CHECK_FALSE(parse(v, info));
        }
    }
    for (uint16_t width : {0, 7, 24, 32}) {
        auto v = wavex(48000, 16, 1);
        set16(v, 34, width);
        set16(v, 38, width);
        set16(v, 32, width / 8);
        set32(v, 28, 48000 * (width / 8));
        CHECK_FALSE(parse(v, info));
    }
    for (uint32_t rate : {0, 7999, 96001}) {
        auto v = wavex(48000, 16, 1);
        set32(v, 24, rate);
        set32(v, 28, rate * 2);
        CHECK_FALSE(parse(v, info));
    }
    for (uint16_t tag : {0, 3, 6, 7}) {
        auto v = wavex(48000, 16, 1);
        set16(v, 20, tag);
        CHECK_FALSE(parse(v, info));
    }
}

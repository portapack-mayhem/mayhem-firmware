/*
 * Copyright (C) 2016 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
 * Copyright (C) 2024 Mark Thompson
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

#include "io_wave.hpp"
#include "utility.hpp"

#include <algorithm>

namespace {

constexpr uint32_t fourcc(const char (&s)[5]) {
    return uint32_t(uint8_t(s[0])) | (uint32_t(uint8_t(s[1])) << 8) |
           (uint32_t(uint8_t(s[2])) << 16) | (uint32_t(uint8_t(s[3])) << 24);
}

bool read_exact(File& file, void* dst, uint32_t size) {
    const auto result = file.read(dst, size);
    return result.is_ok() && result.value() == size;
}

}  // namespace

bool WAVFileReader::open(const std::filesystem::path& path) {
    // Revalidate even the same path: the file may have changed since it was listed.
    file_.close();
    title_string.clear();
    data_start = 0;
    data_size_ = 0;
    sample_rate_ = 0;
    channels_ = 0;
    bits_per_sample_ = 0;
    bytes_per_frame_ = 0;

    if (file_.open(path).is_valid())
        return false;

    struct {
        uint32_t riff_id;
        uint32_t cksize;
        uint32_t wave_id;
        uint32_t fmt_id;
        uint32_t fmt_cksize;
        uint16_t wFormatTag;
        uint16_t nChannels;
        uint32_t nSamplesPerSec;
        uint32_t nAvgBytesPerSec;
        uint16_t nBlockAlign;
        uint16_t wBitsPerSample;
    } hdr;
    static_assert(sizeof(hdr) == 36);

    if (!read_exact(file_, &hdr, sizeof(hdr)) ||
        hdr.riff_id != fourcc("RIFF") || hdr.wave_id != fourcc("WAVE") ||
        hdr.fmt_id != fourcc("fmt ") || hdr.fmt_cksize < 16 ||
        (hdr.wFormatTag != 1 && hdr.wFormatTag != 0xfffe) ||
        (hdr.nChannels != 1 && hdr.nChannels != 2) ||
        (hdr.wBitsPerSample != 8 && hdr.wBitsPerSample != 16) ||
        hdr.nSamplesPerSec == 0 || hdr.cksize > UINT32_MAX - 8)
        return false;

    const uint8_t frame_size = (hdr.wBitsPerSample / 8) * hdr.nChannels;
    const uint32_t riff_end = hdr.cksize + 8;
    if (hdr.nBlockAlign != frame_size || riff_end < 44 ||
        riff_end > file_.size() || hdr.fmt_cksize > riff_end - 28)
        return false;

    if (hdr.wFormatTag == 0xfffe) {
        static constexpr uint8_t pcm_subformat[16] = {
            0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
            0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71};
        struct {
            uint16_t cb_size;
            uint16_t valid_bits;
            uint32_t channel_mask;
            uint8_t subformat[16];
        } ext;
        static_assert(sizeof(ext) == 24);
        if (hdr.fmt_cksize < 40 || !read_exact(file_, &ext, sizeof(ext)) ||
            ext.cb_size < 22 || ext.cb_size > hdr.fmt_cksize - 18 ||
            ext.valid_bits > hdr.wBitsPerSample ||
            memcmp(ext.subformat, pcm_subformat, sizeof(pcm_subformat)))
            return false;
    }

    // Keep the existing layout support: fmt first, then data or one intervening chunk.
    struct {
        uint32_t id;
        uint32_t size;
    } chunk;
    uint32_t chunk_offset = 20 + hdr.fmt_cksize + (hdr.fmt_cksize & 1);
    uint32_t inam_search_start = riff_end;
    uint32_t data_offset = 0;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (chunk_offset > riff_end - sizeof(chunk) || file_.seek(chunk_offset).is_error() ||
            !read_exact(file_, &chunk, sizeof(chunk)))
            return false;
        const uint32_t payload_offset = chunk_offset + sizeof(chunk);
        const uint32_t remaining = riff_end - payload_offset;
        if (chunk.id == fourcc("data")) {
            if (chunk.size > remaining || (chunk.size & (frame_size - 1)) != 0)
                return false;
            data_offset = payload_offset;
            if (attempt == 0 && chunk.size < remaining) {
                const uint32_t skip = chunk.size + (chunk.size & 1);
                inam_search_start = (skip < remaining) ? (payload_offset + skip) : riff_end;
            }
            break;
        }
        if (attempt == 1 || chunk.size >= remaining)
            return false;
        const uint32_t skip = chunk.size + (chunk.size & 1);
        if (skip > remaining)
            return false;
        inam_search_start = chunk_offset;
        chunk_offset = payload_offset + skip;
    }

    // Look for the existing optional title tag, bounded by RIFF and the search limit.
    if (inam_search_start < riff_end && !file_.seek(inam_search_start).is_error()) {
        static constexpr char tag_INAM[4] = {'I', 'N', 'A', 'M'};
        size_t matched = 0;
        const uint32_t limit = std::min<uint32_t>(256, riff_end - inam_search_start);
        for (uint32_t searched = 0; searched < limit; searched++) {
            char ch;
            if (!read_exact(file_, &ch, 1))
                break;
            if (ch == tag_INAM[matched]) {
                if (++matched == 4) {
                    uint32_t title_size;
                    const uint32_t pos = file_.tell();
                    if (pos <= riff_end - sizeof(title_size) && read_exact(file_, &title_size, sizeof(title_size))) {
                        char title_buffer[33]{};
                        const uint32_t length = std::min<uint32_t>(std::min<uint32_t>(title_size, 32), riff_end - (pos + sizeof(title_size)));
                        if (read_exact(file_, title_buffer, length))
                            title_string = title_buffer;
                    }
                    break;
                }
            } else {
                matched = (ch == 'I') ? 1 : 0;
            }
        }
    }

    if (file_.seek(data_offset).is_error())
        return false;
    data_start = data_offset;
    data_size_ = chunk.size;
    channels_ = hdr.nChannels;
    bits_per_sample_ = hdr.wBitsPerSample;
    bytes_per_frame_ = frame_size;
    sample_rate_ = hdr.nSamplesPerSec;
    return true;
}

File::Result<File::Size> WAVFileReader::read(void* buffer, File::Size bytes) {
    const auto position = file_.tell();
    const uint64_t end = uint64_t(data_start) + data_size_;
    if (position < data_start || position >= end)
        return {File::Size{0}};
    const auto wanted = std::min(bytes, end - position);
    const auto result = FileReader::read(buffer, wanted);
    // A physical short read inside a validated data chunk is truncation, not EOF.
    if (result.is_ok() && result.value() != wanted)
        return File::Error{FR_UNEXPECTED};
    return result;
}

void WAVFileReader::rewind() {
    file_.seek(data_start);
}

std::string WAVFileReader::title() {
    return title_string;
}

uint32_t WAVFileReader::ms_duration() {
    return sample_rate_ ? uint64_t(sample_count()) * 1000 / sample_rate_ : 0;
}

void WAVFileReader::data_seek(const uint64_t Offset) {
    file_.seek(data_start + std::min<uint64_t>(Offset, sample_count()) * bytes_per_frame_);
}

/*int WAVFileReader::seek_mss(const uint16_t minutes, const uint8_t seconds, const uint32_t samples) {
        const auto result = file_.seek(data_start + ((((minutes * 60) + seconds) * sample_rate_) + samples) * bytes_per_sample);

        if (result.is_error())
                return 0;

        return 1;
}*/

uint16_t WAVFileReader::channels() {
    return channels_;
}

uint32_t WAVFileReader::sample_rate() {
    return sample_rate_;
}

uint32_t WAVFileReader::data_size() {
    return data_size_;
}

uint32_t WAVFileReader::sample_count() {
    return bytes_per_frame_ ? data_size_ / bytes_per_frame_ : 0;
}

uint16_t WAVFileReader::bits_per_sample() {
    return bits_per_sample_;
}

Optional<File::Error> WAVFileWriter::create(
    const std::filesystem::path& filename,
    size_t sampling_rate_set,
    const std::string& title_set,
    uint16_t num_channels_set) {
    sampling_rate = sampling_rate_set;
    num_channels = num_channels_set;
    title = title_set;
    const auto create_error = FileWriter::create(filename);
    if (create_error.is_valid()) {
        return create_error;
    } else {
        return update_header();
    }
}

Optional<File::Error> WAVFileWriter::update_header() {
    header_t header{sampling_rate, (uint32_t)bytes_written_ - sizeof(header_t), info_chunk_size, num_channels};

    const auto seek_0_result = file_.seek(0);
    if (seek_0_result.is_error()) {
        return seek_0_result.error();
    }

    const auto old_position = seek_0_result.value();

    const auto write_result = file_.write(&header, sizeof(header));
    if (write_result.is_error()) {
        return write_result.error();
    }

    const auto seek_old_result = file_.seek(old_position);
    if (seek_old_result.is_error()) {
        return seek_old_result.error();
    }

    return {};
}

Optional<File::Error> WAVFileWriter::write_tags() {
    tags_t tags{title};

    const auto write_result = file_.write(&tags, sizeof(tags));
    if (write_result.is_error()) {
        return write_result.error();
    }

    info_chunk_size = sizeof(tags);

    return {};
}

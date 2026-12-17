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

bool WAVFileReader::open(const std::filesystem::path& path) {
    // Revalidate even the same path: the file may have changed since it was listed.
    file_.close();
    header = {};
    title_string.clear();
    sample_rate_ = 0;
    bytes_per_frame = 0;
    data_start = 0;
    data_size_ = 0;

    if (file_.open(path).is_valid())
        return false;

    const auto header_read = file_.read(&header, sizeof(header));
    if (header_read.is_error() || header_read.value() != sizeof(header))
        return false;

    if (memcmp(header.riff_id, "RIFF", 4) || memcmp(header.wave_id, "WAVE", 4) ||
        memcmp(header.fmt.ckID, "fmt ", 4) || header.fmt.cksize < 16 ||
        (header.fmt.wFormatTag != 1 && header.fmt.wFormatTag != 0xfffe) ||
        (header.fmt.nChannels != 1 && header.fmt.nChannels != 2) ||
        (header.fmt.wBitsPerSample != 8 && header.fmt.wBitsPerSample != 16) ||
        header.fmt.nSamplesPerSec == 0)
        return false;

    const uint32_t bytes_per_sample = header.fmt.wBitsPerSample / 8;
    const uint32_t frame_size = bytes_per_sample * header.fmt.nChannels;
    const uint64_t riff_end = uint64_t(header.cksize) + 8;
    if (header.fmt.nBlockAlign != frame_size || riff_end > file_.size())
        return false;

    if (header.fmt.wFormatTag == 0xfffe) {
        if (header.fmt.cksize < 40 ||
            20ULL + header.fmt.cksize > riff_end ||
            file_.seek(36).is_error())
            return false;

        static constexpr uint8_t pcm_subformat[16] = {
            0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
            0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71};
        uint8_t extension[24];
        const auto extension_read = file_.read(extension, sizeof(extension));
        if (extension_read.is_error() || extension_read.value() != sizeof(extension))
            return false;

        const uint16_t cb_size = extension[0] | (extension[1] << 8);
        const uint16_t valid_bits = extension[2] | (extension[3] << 8);
        if (cb_size < 22 || cb_size > header.fmt.cksize - 18 ||
            valid_bits > header.fmt.wBitsPerSample ||
            memcmp(extension + 8, pcm_subformat, sizeof(pcm_subformat)))
            return false;
    }

    // Keep the existing layout support: fmt first, then data or one intervening chunk.
    // Locate the chunk explicitly so a PCM fmt extension is not mistaken for data.
    uint64_t chunk_offset = 20ULL + header.fmt.cksize + (header.fmt.cksize & 1);
    if (chunk_offset + sizeof(data_t) > riff_end || file_.seek(chunk_offset).is_error())
        return false;
    data_t data_header{};
    const auto chunk_read = file_.read(&data_header, sizeof(data_header));
    if (chunk_read.is_error() || chunk_read.value() != sizeof(data_header))
        return false;

    uint64_t inam_search_start;
    if (memcmp(data_header.ckID, "data", 4) != 0) {
        inam_search_start = chunk_offset;
        chunk_offset += sizeof(data_t) + uint64_t(data_header.cksize) + (data_header.cksize & 1);
        if (chunk_offset + sizeof(data_t) > riff_end || file_.seek(chunk_offset).is_error())
            return false;
        const auto data_read = file_.read(&data_header, sizeof(data_header));
        if (data_read.is_error() || data_read.value() != sizeof(data_header) ||
            memcmp(data_header.ckID, "data", 4) != 0)
            return false;
    } else {
        inam_search_start = chunk_offset + sizeof(data_t) + data_header.cksize + (data_header.cksize & 1);
    }

    const uint64_t data_offset = chunk_offset + sizeof(data_t);
    if (data_offset > UINT32_MAX || data_offset + data_header.cksize > riff_end ||
        data_header.cksize % frame_size != 0)
        return false;

    // Look for the existing optional title tag, bounded by RIFF and the search limit.
    if (inam_search_start < riff_end && !file_.seek(inam_search_start).is_error()) {
        const char tag_INAM[] = "INAM";
        size_t matched = 0;
        for (size_t searched = 0; searched < 256 && file_.tell() < riff_end; searched++) {
            char ch;
            const auto result = file_.read(&ch, 1);
            if (result.is_error() || result.value() != 1)
                break;
            if (ch == tag_INAM[matched]) {
                if (++matched == 4) {
                    uint32_t title_size;
                    if (file_.tell() + sizeof(title_size) > riff_end)
                        break;
                    const auto size_read = file_.read(&title_size, sizeof(title_size));
                    if (size_read.is_error() || size_read.value() != sizeof(title_size))
                        break;
                    char title_buffer[33]{};
                    const auto length = std::min<uint64_t>(std::min<uint32_t>(title_size, 32), riff_end - file_.tell());
                    const auto title_read = file_.read(title_buffer, length);
                    if (title_read.is_ok() && title_read.value() == length)
                        title_string = title_buffer;
                    break;
                }
            } else {
                matched = (ch == tag_INAM[0]) ? 1 : 0;
            }
        }
    }

    if (file_.seek(data_offset).is_error())
        return false;
    data_start = data_offset;
    data_size_ = data_header.cksize;
    bytes_per_frame = frame_size;
    sample_rate_ = header.fmt.nSamplesPerSec;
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
    file_.seek(data_start + std::min<uint64_t>(Offset, sample_count()) * bytes_per_frame);
}

/*int WAVFileReader::seek_mss(const uint16_t minutes, const uint8_t seconds, const uint32_t samples) {
        const auto result = file_.seek(data_start + ((((minutes * 60) + seconds) * sample_rate_) + samples) * bytes_per_sample);

        if (result.is_error())
                return 0;

        return 1;
}*/

uint16_t WAVFileReader::channels() {
    return header.fmt.nChannels;
}

uint32_t WAVFileReader::sample_rate() {
    return sample_rate_;
}

uint32_t WAVFileReader::data_size() {
    return data_size_;
}

uint32_t WAVFileReader::sample_count() {
    return bytes_per_frame ? data_size_ / bytes_per_frame : 0;
}

uint16_t WAVFileReader::bits_per_sample() {
    return header.fmt.wBitsPerSample;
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

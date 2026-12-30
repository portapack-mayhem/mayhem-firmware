// SPDX-License-Identifier: GPL-2.0-or-later
#include "wave.hpp"

namespace cw {
namespace {
constexpr int8_t sine[] = {0, 14, 28, 41, 53, 64, 73, 80, 86, 89, 90, 89, 86, 80, 73, 64, 53, 41, 28, 14,
                           0, -14, -28, -41, -53, -64, -73, -80, -86, -89, -90, -89, -86, -80, -73, -64, -53, -41, -28, -14};
void le32(uint8_t* dest, uint32_t n) {
    for (int i = 0; i < 4; ++i) {
        dest[i] = n & 255;
        n >>= 8;
    }
}
}  // namespace

void WaveExport::names() {
    const char* pattern = "/CW00.WAV";
    for (unsigned i = 0; i < 10; ++i) final_name[i] = temporary[i] = display_name[i] = pattern[i];
    final_name[3] = temporary[3] = display_name[3] = '0' + slot / 10;
    final_name[4] = temporary[4] = display_name[4] = '0' + slot % 10;
    temporary[6] = 'T';
    temporary[7] = 'M';
    temporary[8] = 'P';
}
FRESULT WaveExport::discard_open_file() {
    if (!opened) return FR_OK;
    opened = false;
    // FatFs validates the handle against the mounted volume when closing it.
    // After a remount, the same pathname can belong to an unrelated file.
    const auto result = api->f_close(&file);
    return result == FR_OK ? api->f_unlink(temporary) : result;
}
void WaveExport::cancel() {
    if (!active()) return;
    file_error = discard_open_file();
    status = file_error == FR_OK ? ExportStatus::Cancelled : ExportStatus::Failed;
}
void WaveExport::start(const standalone_application_api_t& services, const char* phrase, Timing timing) {
    if (active()) return;
    api = &services;
    message = phrase;
    speed = timing;
    sequence.reset(message);
    uint32_t duration = 0;
    Span span;
    while (sequence.next(speed, span)) duration += span.us;
    total = duration / 125;  // 8 kHz; carry fractional samples across symbol boundaries.
    sequence.reset(message);
    slot = written = carry = remaining = position = phase = 0;
    pending_size = pending_samples = retries = 0;
    file_error = 0;
    status = ExportStatus::FindName;
}
bool WaveExport::retry_handle(FRESULT result) {
    // FatFs on v2.4.0 also reports INVALID_OBJECT while another SD operation
    // has the driver busy. Let the next frame retry the very same open handle.
    constexpr unsigned max_retries = 32;
    if (result != FR_INVALID_OBJECT || retries >= max_retries) return false;
    ++retries;
    return true;
}
bool WaveExport::flush_pending() {
    UINT count = 0;
    const auto r = api->f_write(&file, buffer, pending_size, &count);
    if (r == FR_OK && count == pending_size) {
        written += pending_samples;
        pending_size = pending_samples = retries = 0;
        return true;
    }
    if (count == 0 && retry_handle(r)) return false;
    const auto cleanup = discard_open_file();
    file_error = r != FR_OK ? int(r) : (cleanup != FR_OK ? int(cleanup) : -1);
    status = ExportStatus::Failed;
    return false;
}
bool WaveExport::open_next() {
    if (slot >= 100) {
        status = ExportStatus::Full;
        return false;
    }
    names();
    // f_stat accepts a null FILINFO when only existence is needed.
    auto r = api->f_stat(final_name, nullptr);
    if (r == FR_OK) {
        ++slot;
        return false;
    }
    if (r == FR_NO_FILE) {
        r = api->f_open(&file, temporary, FA_WRITE | FA_CREATE_NEW);
        if (r == FR_EXIST) {
            ++slot;
            return false;
        }
        if (r == FR_OK) {
            opened = true;
            uint8_t header[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E',
                                  'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0, 0x40, 0x1f, 0, 0, 0x40, 0x1f, 0, 0,
                                  1, 0, 8, 0, 'd', 'a', 't', 'a', 0, 0, 0, 0};
            le32(header + 4, 36 + total + (total & 1));
            le32(header + 40, total);
            for (unsigned i = 0; i < sizeof(header); ++i) buffer[i] = header[i];
            pending_size = sizeof(header);
            status = ExportStatus::Writing;
            return true;
        }
    }
    file_error = int(r);
    status = ExportStatus::Failed;
    return false;
}
bool WaveExport::load_span() {
    Span span;
    if (!sequence.next(speed, span)) return false;
    remaining = (span.us + carry) / 125;
    carry = (span.us + carry) % 125;
    position = phase = 0;
    mark = span.mark;
    return true;
}
void WaveExport::tick() {
    if (status == ExportStatus::FindName) {
        open_next();
        return;
    }
    if (status != ExportStatus::Writing) return;
    if (!pending_size && written < total) {
        while (pending_samples < sizeof(buffer) && (remaining || load_span())) {
            int value = 0;
            if (mark) {
                // Four ms edges keep local practice audio free of sharp clicks.
                unsigned ramp = position < remaining - 1 ? position : remaining - 1;
                if (ramp > 32) ramp = 32;
                value = sine[phase] * int(ramp) / 32;
                phase = (phase + 3) % 40;  // 600 Hz at 8000 samples/s.
            }
            buffer[pending_samples++] = uint8_t(128 + value);
            ++position;
            --remaining;
        }
        pending_size = pending_samples;
        // All preceding chunks have even length, so an odd final chunk has room for its pad.
        if (written + pending_samples == total && (total & 1)) buffer[pending_size++] = 0;
    }
    if (pending_size && !flush_pending()) return;
    if (written != total) return;
    // f_close flushes file data and metadata before it invalidates the handle.
    auto r = api->f_close(&file);
    if (retry_handle(r)) return;
    opened = false;
    if (r == FR_OK) r = api->f_rename(temporary, final_name);
    if (r != FR_OK) {
        file_error = int(r);
        // Leave the temporary file for recovery. There is no longer a validated handle.
        status = ExportStatus::Failed;
        return;
    }
    status = ExportStatus::Saved;
}
}  // namespace cw

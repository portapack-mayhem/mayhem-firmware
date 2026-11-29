// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "standalone_app.hpp"
#include "cw.hpp"

namespace cw {

enum class ExportStatus { Idle,
                          FindName,
                          Writing,
                          Saved,
                          Cancelled,
                          Failed,
                          Full };

class WaveExport {
    const standalone_application_api_t* api = nullptr;
    FIL file{};
    Sequence sequence{};
    Timing speed{};
    const char* message = "";
    TCHAR temporary[10]{}, final_name[10]{};
    unsigned slot = 0, remaining = 0, position = 0, carry = 0, phase = 0;
    unsigned pending_size = 0, pending_samples = 0, retries = 0;
    bool mark = false, opened = false;
    uint8_t buffer[512]{};

    void names();
    FRESULT discard_open_file();
    bool retry_handle(FRESULT result);
    bool flush_pending();
    bool open_next();
    bool load_span();

   public:
    ExportStatus status = ExportStatus::Idle;
    unsigned total = 0, written = 0;
    char display_name[10]{};
    int file_error = 0;
    bool active() const { return status == ExportStatus::FindName || status == ExportStatus::Writing; }
    void start(const standalone_application_api_t& services, const char* phrase, Timing timing);
    void tick();
    void cancel();
};
}  // namespace cw

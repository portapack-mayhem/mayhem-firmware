/*
 * Copyright (C) 2024 Bernd Herzog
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

#include "ui_standalone_view.hpp"
#include "irq_controls.hpp"

#include "i2cdevmanager.hpp"
#include "i2cdev_ppmod.hpp"

#include "ui_font_fixed_5x8.hpp"
#include "ui_font_fixed_8x16.hpp"
#include "portapack.hpp"
#include "portapack_persistent_memory.hpp"

#include "audio.hpp"
#include "baseband_api.hpp"
#include "core_control.hpp"
#include "file.hpp"
#include "lpc43xx_cpp.hpp"
#include "memory_map.hpp"
#include "operacake_manager.hpp"
#include "radio.hpp"

#include <algorithm>
#include <cstring>

namespace ui {

void create_thread(int32_t (*fn)(void*), void* arg, size_t stack_size, int priority) {
    // TODO: collect memory on terminate, once this is used. This is a HUGE TODO! need to call chThdWait on all of them!
    chThdCreateFromHeap(NULL, stack_size, priority, fn, arg);
}

void fill_rectangle(int x, int y, int width, int height, uint16_t color) {
    ui::Painter painter;
    painter.fill_rectangle({x, y, width, height}, ui::Color(color));
}

void fill_rectangle_unrolled8(int x, int y, int width, int height, uint16_t color) {
    ui::Painter painter;
    painter.fill_rectangle_unrolled8({x, y, width, height}, ui::Color(color));
}

void draw_bitmap(int x, int y, int width, int height, const uint8_t* pixels, uint16_t foreground, uint16_t background) {
    ui::Painter painter;
    painter.draw_bitmap({x, y}, {{width, height}, pixels}, ui::Color(foreground), ui::Color(background));
}

void* alloc(size_t size) {
    void* p = chHeapAlloc(0x0, size);
    if (p == nullptr)
        chDbgPanic("Out of Memory");
    return p;
}

uint64_t get_switches_state_ulong() {
    return get_switches_state().to_ulong();
}

ui::Coord scroll_area_y(const ui::Coord y) {
    return portapack::display.scroll_area_y(y);
}

void scroll_set_area(const ui::Coord top_y, const ui::Coord bottom_y) {
    portapack::display.scroll_set_area(top_y, bottom_y);
}

void scroll_disable() {
    portapack::display.scroll_disable();
}

ui::Coord scroll_set_position(const ui::Coord position) {
    return portapack::display.scroll_set_position(position);
}

ui::Coord scroll(const int32_t delta) {
    return portapack::display.scroll(delta);
}

bool i2c_read(uint8_t* cmd, size_t cmd_len, uint8_t* data, size_t data_len) {
    auto dev = (i2cdev::I2cDev_PPmod*)i2cdev::I2CDevManager::get_dev_by_model(I2C_DEVMDL::I2CDECMDL_PPMOD);
    if (!dev) {
        return false;
    }

    if (data_len == 0 || data == nullptr)
        return dev->i2c_write(nullptr, 0, cmd, cmd_len);

    return dev->i2c_read(cmd, cmd_len, data, data_len);
}

// v3
//  Version 3
FRESULT ext_f_open(FIL* fp, const TCHAR* path, BYTE mode) {
    return f_open(fp, path, mode);
}
FRESULT ext_f_close(FIL* fp) {
    return f_close(fp);
}
FRESULT ext_f_read(FIL* fp, void* buff, UINT btr, UINT* br) {
    return f_read(fp, buff, btr, br);
}
FRESULT ext_f_write(FIL* fp, const void* buff, UINT btw, UINT* bw) {
    return f_write(fp, buff, btw, bw);
}
FRESULT ext_f_lseek(FIL* fp, FSIZE_t ofs) {
    return f_lseek(fp, ofs);
}
FRESULT ext_f_truncate(FIL* fp) {
    return f_truncate(fp);
}
FRESULT ext_f_sync(FIL* fp) {
    return f_sync(fp);
}
FRESULT ext_f_opendir(DIR* dp, const TCHAR* path) {
    return f_opendir(dp, path);
}
FRESULT ext_f_closedir(DIR* dp) {
    return f_closedir(dp);
}
FRESULT ext_f_readdir(DIR* dp, FILINFO* fno) {
    return f_readdir(dp, fno);
}
FRESULT ext_f_findfirst(DIR* dp, FILINFO* fno, const TCHAR* path, const TCHAR* pattern) {
    return f_findfirst(dp, fno, path, pattern);
}
FRESULT ext_f_findnext(DIR* dp, FILINFO* fno) {
    return f_findnext(dp, fno);
}
FRESULT ext_f_mkdir(const TCHAR* path) {
    return f_mkdir(path);
}
FRESULT ext_f_unlink(const TCHAR* path) {
    return f_unlink(path);
}
FRESULT ext_f_rename(const TCHAR* path_old, const TCHAR* path_new) {
    return f_rename(path_old, path_new);
}
FRESULT ext_f_stat(const TCHAR* path, FILINFO* fno) {
    return f_stat(path, fno);
}
FRESULT ext_f_utime(const TCHAR* path, const FILINFO* fno) {
    return f_utime(path, fno);
}
FRESULT ext_f_getfree(const TCHAR* path, DWORD* nclst, FATFS** fatfs) {
    return f_getfree(path, nclst, fatfs);
}
FRESULT ext_f_mount(FATFS* fs, const TCHAR* path, BYTE opt) {
    return f_mount(fs, path, opt);
}
int ext_f_putc(TCHAR c, FIL* fp) {
    return f_putc(c, fp);
}
int ext_f_puts(const TCHAR* str, FIL* cp) {
    return f_puts(str, cp);
}
int ext_f_printf(FIL* fp, const TCHAR* str, ...) {
    return f_printf(fp, str);
}
TCHAR* ext_f_gets(TCHAR* buff, int len, FIL* fp) {
    return f_gets(buff, len, fp);
}
void ext_draw_pixels(const ui::Rect r, const ui::Color* const colors, const size_t count) {
    portapack::display.draw_pixels(r, colors, count);
}
void ext_draw_pixel(const ui::Point p, const ui::Color color) {
    portapack::display.draw_pixel(p, color);
}

StandaloneView* standaloneView = nullptr;

static standalone_baseband_bridge_t standalone_bridge{};
static bool standalone_bb_running = false;
static bool standalone_radio_active = false;
static bool standalone_radio_tx = false;
static bool standalone_audio_active = false;
static uint32_t standalone_rx_sample_rate = 0;
static uint32_t standalone_rx_bandwidth = 0;
static size_t standalone_bundled_bb_size = 0;
static uint32_t standalone_bundled_bb_hdr[4] = {};

void standalone_set_bundled_baseband(size_t bb_size) {
    standalone_bundled_bb_size = bb_size;
    if (bb_size >= 16U) {
        const auto* m4 = reinterpret_cast<const uint32_t*>(portapack::memory::map::m4_code.base());
        for (size_t i = 0; i < 4U; ++i) {
            standalone_bundled_bb_hdr[i] = m4[i];
        }
    }
}

void standalone_clear_bundled_baseband() {
    standalone_bundled_bb_size = 0;
}

static void on_standalone_baseband_event() {
    if (standaloneView != nullptr) {
        standaloneView->baseband_event();
    }
}

static void halt_m4_with_stub() {
    // Minimal Cortex-M4 vector table + halt loop:
    //   0x00: initial SP (bottom 1 KiB of local_sram_0)
    //   0x04: ResetHandler = 0x00000009 (Thumb)
    //   0x08: cpsid i (0xB672); wfi (0xBF30)
    //   0x0C: b.n .-2 (0xE7FD); nop (0xBF00)
    auto* m4 = reinterpret_cast<volatile uint32_t*>(portapack::memory::map::m4_code.base());
    m4[0] = portapack::memory::map::local_sram_0.base() + 0x400U;
    m4[1] = 0x00000009U;
    m4[2] = 0xBF30B672U;
    m4[3] = 0xBF00E7FDU;
    __DMB();
    m4_init_prepared(portapack::memory::map::m4_code.base(), false);
    chThdSleepMilliseconds(2);
}

static void ext_baseband_stop() {
    lpc43xx::creg::m4txevent::disable();
    EventDispatcher::set_standalone_baseband_callback(nullptr);

    if (!standalone_bb_running) {
        return;
    }

    standalone_bridge.shutdown_requested = 1;
    __DMB();
    lpc43xx::creg::m0apptxevent::assert_event();

    // Wait up to 50 ms for cooperative M4 shutdown (DMA/SGPIO/I2S stop).
    for (uint32_t waited = 0; waited < 50; ++waited) {
        if (standalone_bridge.status == STANDALONE_BB_STOPPED) {
            break;
        }
        chThdSleepMilliseconds(1);
    }

    if (standalone_bridge.status != STANDALONE_BB_STOPPED) {
        halt_m4_with_stub();
        standalone_bridge.status = STANDALONE_BB_STOPPED;
    }

    standalone_bb_running = false;
}

static bool ext_baseband_start_file(const char* path, void* user_ipc, size_t user_ipc_size) {
    if (standaloneView == nullptr) {
        return false;
    }
    if (standalone_bb_running || baseband::is_image_running()) {
        return false;
    }

    bool use_bundled = (path == nullptr || path[0] == '\0');
    if (!use_bundled) {
        // Convert ASCII/UTF-8 path into FatFS TCHAR without heap allocation.
        TCHAR wpath[128];
        size_t path_len = 0;
        while (path[path_len] != '\0' && path_len < (sizeof(wpath) / sizeof(wpath[0]) - 1)) {
            wpath[path_len] = static_cast<TCHAR>(static_cast<unsigned char>(path[path_len]));
            ++path_len;
        }
        if (path[path_len] != '\0') {
            return false;
        }
        wpath[path_len] = 0;

        FIL fp;
        if (f_open(&fp, wpath, FA_READ) != FR_OK) {
            // Fall back to embedded .ppbb when app was loaded as a single-file bundle
            // (from SD card without separate .ppbb, or over I2C with no SD card).
            if (standalone_bundled_bb_size >= 0x40U) {
                use_bundled = true;
            } else {
                return false;
            }
        } else {
            const size_t file_size = static_cast<size_t>(f_size(&fp));
            if (file_size < 0x40U || file_size > portapack::memory::map::m4_code.size()) {
                f_close(&fp);
                return false;
            }

            auto* dst = reinterpret_cast<uint8_t*>(portapack::memory::map::m4_code.base());
            alignas(4) uint8_t sector_buf[std::filesystem::max_file_block_size];
            size_t offset = 0;
            while (offset < file_size) {
                const UINT chunk = static_cast<UINT>(
                    std::min<size_t>(std::filesystem::max_file_block_size, file_size - offset));
                UINT bytes_read = 0;
                if (f_read(&fp, sector_buf, chunk, &bytes_read) != FR_OK || bytes_read != chunk) {
                    f_close(&fp);
                    return false;
                }
                memcpy(dst + offset, sector_buf, bytes_read);
                offset += bytes_read;
            }
            f_close(&fp);
            // SD load replaced m4_code, so invalidate any previously staged bundle.
            standalone_bundled_bb_size = 0;
        }
    }

    if (use_bundled) {
        if (standalone_bundled_bb_size < 0x40U ||
            standalone_bundled_bb_size > portapack::memory::map::m4_code.size()) {
            return false;
        }
        // Restore first 16 bytes in case a previous hard stop installed halt_m4_with_stub().
        auto* m4 = reinterpret_cast<volatile uint32_t*>(portapack::memory::map::m4_code.base());
        for (size_t i = 0; i < 4U; ++i) {
            m4[i] = standalone_bundled_bb_hdr[i];
        }
        __DMB();
    }

    const auto* hdr_words = reinterpret_cast<const uint32_t*>(portapack::memory::map::m4_code.base());
    const uint32_t magic = hdr_words[STANDALONE_BASEBAND_MAGIC_VECTOR_OFFSET / 4U];
    const uint32_t required_ram = hdr_words[STANDALONE_BASEBAND_RAM_SIZE_VECTOR_OFFSET / 4U];
    const uint32_t abi_ver = hdr_words[STANDALONE_BASEBAND_ABI_VECTOR_OFFSET / 4U];

    if (magic != STANDALONE_BASEBAND_MAGIC ||
        abi_ver < 1U || abi_ver > STANDALONE_BASEBAND_ABI_VERSION) {
        return false;
    }

    const uintptr_t sram0_base = portapack::memory::map::local_sram_0.base();
    const uintptr_t app_addr = reinterpret_cast<uintptr_t>(standaloneView->app_image());
    const uint32_t m4_ram_limit = (app_addr > sram0_base)
                                      ? static_cast<uint32_t>(app_addr - sram0_base)
                                      : 0U;

    if (required_ram == 0U || required_ram > m4_ram_limit) {
        return false;
    }

    // Ensure user_ipc does not overlap the M4 RAM window [sram0_base, sram0_base + required_ram).
    if (user_ipc != nullptr && user_ipc_size > 0U) {
        const uintptr_t ipc_start = reinterpret_cast<uintptr_t>(user_ipc);
        const uintptr_t ipc_end = ipc_start + user_ipc_size;
        const uintptr_t m4_ram_end = sram0_base + required_ram;
        if (ipc_end < ipc_start || (ipc_start < m4_ram_end && ipc_end > sram0_base)) {
            return false;
        }
    }

    memset(&standalone_bridge, 0, sizeof(standalone_bridge));
    standalone_bridge.magic = STANDALONE_BASEBAND_MAGIC;
    standalone_bridge.abi_version = STANDALONE_BASEBAND_ABI_VERSION;
    standalone_bridge.status = STANDALONE_BB_BOOTING;
    standalone_bridge.shutdown_requested = 0;
    standalone_bridge.user_ipc = user_ipc;
    standalone_bridge.user_ipc_size = static_cast<uint32_t>(user_ipc_size);
    standalone_bridge.m4_ram_limit = m4_ram_limit;
#ifdef PRALINE
    standalone_bridge.board_flags = STANDALONE_BOARD_FLAG_PRALINE;
#else
    standalone_bridge.board_flags = 0;
#endif

    // Patch bridge pointer into the reserved M4 vector slot before releasing reset.
    *reinterpret_cast<uint32_t*>(portapack::memory::map::m4_code.base() + STANDALONE_BASEBAND_BRIDGE_VECTOR_OFFSET) =
        reinterpret_cast<uint32_t>(&standalone_bridge);
    __DMB();

    lpc43xx::creg::m4txevent::clear();
    EventDispatcher::set_standalone_baseband_callback(&on_standalone_baseband_event);
    lpc43xx::creg::m4txevent::enable();

    standalone_bb_running = true;
    m4_init_prepared(portapack::memory::map::m4_code.base(), false);

    // Wait up to 3 seconds for the standalone baseband to report READY.
    for (uint32_t waited = 0; waited < 3000; ++waited) {
        if (standalone_bridge.status != STANDALONE_BB_BOOTING) {
            break;
        }
        chThdSleepMilliseconds(1);
    }

    if (standalone_bridge.status != STANDALONE_BB_READY) {
        ext_baseband_stop();
        return false;
    }

    return true;
}

static void ext_baseband_signal() {
    if (standalone_bb_running) {
        __DMB();
        lpc43xx::creg::m0apptxevent::assert_event();
    }
}

static bool ext_baseband_is_running() {
    return standalone_bb_running && (standalone_bridge.status == STANDALONE_BB_READY);
}

static void apply_standalone_rx_bandwidth(uint32_t sample_rate_hz, uint32_t requested_bw_hz) {
#ifdef PRALINE
    uint32_t lpf_bw = requested_bw_hz;
    const uint8_t quarter_shift = radio::debug::get_cached_quarter_shift();
    if (quarter_shift != 0 && sample_rate_hz > 0) {
        const uint8_t resampling_n = portapack::clock_manager.get_resampling_n();
        const uint32_t afe_rate = sample_rate_hz << resampling_n;
        const uint32_t min_bw = (sample_rate_hz * 3U) / 4U + (afe_rate / 4U) * 2U;
        if (lpf_bw < min_bw) {
            lpf_bw = min_bw;
        }
    }
    radio::set_baseband_filter_bandwidth_rx(lpf_bw);
#else
    (void)sample_rate_hz;
    radio::set_baseband_filter_bandwidth_rx(requested_bw_hz);
#endif
}

static void ext_radio_disable() {
    radio::disable(!portapack::transmitter_model.has_antenna_fault());
    operacake::OperaCakeManager::instance().transmission_ended();
    standalone_radio_active = false;
    standalone_radio_tx = false;
}

/* An Opera Cake is not on its TX antenna: the radio stays off until the app is closed. */
static bool ext_radio_failed() {
    return portapack::transmitter_model.has_antenna_fault();
}

static bool ext_radio_enable(const standalone_radio_config_t* config) {
    if (config == nullptr || ext_radio_failed()) {
        return false;
    }

    const radio::Lock lock;  // no retune of another thread in between

    if (config->direction == STANDALONE_RADIO_TX) {
        if (portapack::persistent_memory::config_tx_disabled()) {
            ext_radio_disable();
            return false;
        }

        const bool rf_amp = (config->rf_amp != 0) && !portapack::persistent_memory::config_tx_amp_disabled();
        const int8_t max_tx_gain = static_cast<int8_t>(portapack::persistent_memory::config_tx_gain_max_db());
        const int8_t tx_gain = std::min<int8_t>(config->tx_gain_db, max_tx_gain);

        if (standalone_radio_tx)  // the old frequency must not go out on the new antenna
            ext_radio_disable();

        // Antenna first: nothing may go out on the one used to receive.
        if (!operacake::OperaCakeManager::instance().confirm_transmit(config->frequency_hz)) {
            portapack::transmitter_model.antenna_failed();
            return false;
        }
        radio::set_direction(rf::Direction::Transmit);
        radio::set_baseband_rate(config->sample_rate_hz);
        if (radio::set_tuning_frequency(config->frequency_hz))
            radio::resume_tx();
        else
            radio::pause_tx();
        radio::set_antenna_bias(config->antenna_bias != 0);
        radio::set_rf_amp(rf_amp);
        radio::set_baseband_filter_bandwidth_tx(config->baseband_bandwidth_hz);
        radio::set_tx_gain(tx_gain);
        standalone_radio_tx = true;
    } else {
        standalone_rx_sample_rate = config->sample_rate_hz;
        standalone_rx_bandwidth = config->baseband_bandwidth_hz;

        radio::set_direction(rf::Direction::Receive);
        radio::set_baseband_rate(config->sample_rate_hz);
        operacake::OperaCakeManager::instance().on_frequency_changed(config->frequency_hz, rf::Direction::Receive);
        radio::set_tuning_frequency(config->frequency_hz);
        radio::set_antenna_bias(config->antenna_bias != 0);
        radio::set_rf_amp(config->rf_amp != 0);
        apply_standalone_rx_bandwidth(standalone_rx_sample_rate, standalone_rx_bandwidth);
        radio::set_lna_gain(config->lna_gain_db);
        radio::set_vga_gain(config->vga_gain_db);
        standalone_radio_tx = false;
    }

    standalone_radio_active = true;

    if (ext_radio_failed()) {  // in the meantime, maybe before the radio was turned on
        ext_radio_disable();
        return false;
    }
    return true;
}

static bool ext_radio_set_frequency(uint64_t freq_hz) {
    if (ext_radio_failed())
        return false;

    if (standalone_radio_tx)
        return portapack::transmitter_model.retune(freq_hz);

    operacake::OperaCakeManager::instance().on_frequency_changed(freq_hz, rf::Direction::Receive);
    const bool ok = radio::set_tuning_frequency(freq_hz);
#ifdef PRALINE
    if (ok && standalone_radio_active) {
        apply_standalone_rx_bandwidth(standalone_rx_sample_rate, standalone_rx_bandwidth);
    }
#endif
    return ok;
}

static void ext_radio_set_sample_rate(uint32_t rate_hz) {
    if (ext_radio_failed())
        return;

    radio::set_baseband_rate(rate_hz);
    if (!standalone_radio_tx) {
        standalone_rx_sample_rate = rate_hz;
#ifdef PRALINE
        if (standalone_radio_active) {
            apply_standalone_rx_bandwidth(standalone_rx_sample_rate, standalone_rx_bandwidth);
        }
#endif
    }
}

static void ext_radio_set_baseband_bandwidth(uint32_t bw_hz, bool tx) {
    if (ext_radio_failed())
        return;

    if (tx) {
        radio::set_baseband_filter_bandwidth_tx(bw_hz);
    } else {
        standalone_rx_bandwidth = bw_hz;
        apply_standalone_rx_bandwidth(standalone_rx_sample_rate, standalone_rx_bandwidth);
    }
}

static void ext_radio_set_rx_gains(bool rf_amp, int8_t lna_db, int8_t vga_db) {
    if (ext_radio_failed())
        return;

    radio::set_rf_amp(rf_amp);
    radio::set_lna_gain(lna_db);
    radio::set_vga_gain(vga_db);
}

static void ext_radio_set_tx_gain(bool rf_amp, int8_t tx_gain_db) {
    if (ext_radio_failed())
        return;

    if (portapack::persistent_memory::config_tx_disabled()) {
        radio::set_rf_amp(false);
        radio::set_tx_gain(0);
        return;
    }
    const bool allow_amp = rf_amp && !portapack::persistent_memory::config_tx_amp_disabled();
    const int8_t max_tx_gain = static_cast<int8_t>(portapack::persistent_memory::config_tx_gain_max_db());
    radio::set_rf_amp(allow_amp);
    radio::set_tx_gain(std::min<int8_t>(tx_gain_db, max_tx_gain));
}

static void ext_radio_set_antenna_bias(bool on) {
    if (ext_radio_failed())
        return;

    radio::set_antenna_bias(on);
}

static void ext_audio_output_start(uint32_t rate_hz) {
    audio::Rate rate = audio::Rate::Hz_48000;
    if (rate_hz <= 12000U) {
        rate = audio::Rate::Hz_12000;
    } else if (rate_hz <= 24000U) {
        rate = audio::Rate::Hz_24000;
    }
    audio::set_rate(rate);
    audio::headphone::set_volume(portapack::persistent_memory::headphone_volume());
    audio::output::start();
    standalone_audio_active = true;
}

static void ext_audio_output_stop() {
    audio::output::stop();
    standalone_audio_active = false;
}

static void ext_audio_set_volume(uint8_t volume_0_99) {
    const uint8_t v = std::min<uint8_t>(volume_0_99, 99U);
    const auto new_volume = volume_t::decibel(static_cast<int>(v) - 99) + audio::headphone::volume_range().max;
    portapack::persistent_memory::set_headphone_volume(new_volume);
    audio::headphone::set_volume(new_volume);
}

static uint8_t ext_audio_get_volume() {
    const auto cur = portapack::persistent_memory::headphone_volume();
    const int32_t v = cur.decibel() - audio::headphone::volume_range().max.decibel() + 99;
    return static_cast<uint8_t>(std::clamp<int32_t>(v, 0, 99));
}

static void standalone_cleanup_hardware() {
    if (standalone_bb_running) {
        ext_baseband_stop();
    }
    if (standalone_radio_active) {
        ext_radio_disable();
    }
    if (standalone_audio_active) {
        ext_audio_output_stop();
    }
}

void exit_app() {
    if (standaloneView) standaloneView->exit();
}

void set_dirty() {
    if (standaloneView != nullptr)
        standaloneView->set_dirty();
}

standalone_application_api_t api = {
    .malloc = &alloc,
    .calloc = &calloc,
    .realloc = &realloc,
    .free = &chHeapFree,
    .create_thread = &create_thread,
    .fill_rectangle = &fill_rectangle,
    .swizzled_switches = &swizzled_switches,
    .get_switches_state = &get_switches_state_ulong,
    .fixed_5x8_glyph_data = ui::font::fixed_5x8.get_data(),
    .fixed_8x16_glyph_data = ui::font::fixed_8x16.get_data(),
    .fill_rectangle_unrolled8 = &fill_rectangle_unrolled8,
    .draw_bitmap = &draw_bitmap,
    .scroll_area_y = &scroll_area_y,
    .scroll_set_area = &scroll_set_area,
    .scroll_disable = &scroll_disable,
    .scroll_set_position = &scroll_set_position,
    .scroll = &scroll,
    .i2c_read = &i2c_read,
    .panic = &chDbgPanic,
    .set_dirty = &set_dirty,
    // Version 3
    .f_open = &ext_f_open,
    .f_close = &ext_f_close,
    .f_read = &ext_f_read,
    .f_write = &ext_f_write,
    .f_lseek = &ext_f_lseek,
    .f_truncate = &ext_f_truncate,
    .f_sync = &ext_f_sync,
    .f_opendir = &ext_f_opendir,
    .f_closedir = &ext_f_closedir,
    .f_readdir = &ext_f_readdir,
    .f_findfirst = &ext_f_findfirst,
    .f_findnext = &ext_f_findnext,
    .f_mkdir = &ext_f_mkdir,
    .f_unlink = &ext_f_unlink,
    .f_rename = &ext_f_rename,
    .f_stat = &ext_f_stat,
    .f_utime = &ext_f_utime,
    .f_getfree = &ext_f_getfree,
    .f_mount = &ext_f_mount,
    .f_putc = &ext_f_putc,
    .f_puts = &ext_f_puts,
    .f_printf = &ext_f_printf,
    .f_gets = &ext_f_gets,
    .draw_pixels = &ext_draw_pixels,
    .draw_pixel = &ext_draw_pixel,
    .exit_app = &exit_app,
    // version 4
    .screen_height = &screen_height,
    .screen_width = &screen_width,
    // version 5
    .baseband_start_file = &ext_baseband_start_file,
    .baseband_stop = &ext_baseband_stop,
    .baseband_signal = &ext_baseband_signal,
    .baseband_is_running = &ext_baseband_is_running,
    .radio_enable = &ext_radio_enable,
    .radio_disable = &ext_radio_disable,
    .radio_set_frequency = &ext_radio_set_frequency,
    .radio_set_sample_rate = &ext_radio_set_sample_rate,
    .radio_set_baseband_bandwidth = &ext_radio_set_baseband_bandwidth,
    .radio_set_rx_gains = &ext_radio_set_rx_gains,
    .radio_set_tx_gain = &ext_radio_set_tx_gain,
    .radio_set_antenna_bias = &ext_radio_set_antenna_bias,
    .audio_output_start = &ext_audio_output_start,
    .audio_output_stop = &ext_audio_output_stop,
    .audio_set_volume = &ext_audio_set_volume,
    .audio_get_volume = &ext_audio_get_volume,
};

StandaloneView::StandaloneView(NavigationView& nav, uint8_t* app_image)
    : nav_(nav),
      _app_image(*app_image) {
    if (app_image == nullptr) {
        chDbgPanic("Invalid application image");
    }

    // A standalone game can't reach the firmware itself; turn the chord gestures off
    // for it here, as the built-in games do.
    if (get_application_information()->menu_location == app_location_t::GAMES)
        EventDispatcher::set_chords_suppressed(true);

    set_focusable(true);

    standaloneView = this;
}

void StandaloneView::focus() {
    View::focus();
}

void StandaloneView::paint(Painter& painter) {
    (void)painter;

    if (initialized &&
        get_application_information()->header_version > 1) {
        get_application_information()->PaintViewMirror();
    }
}

void StandaloneView::on_focus() {
    if (get_application_information()->header_version > 1) {
        get_application_information()->OnFocus();
    }
}

bool StandaloneView::on_key(const KeyEvent key) {
    if (get_application_information()->header_version > 1) {
        return get_application_information()->OnKeyEvent((uint8_t)key);
    }
    return true;
}

bool StandaloneView::on_encoder(const EncoderEvent event) {
    if (get_application_information()->header_version > 1) {
        return get_application_information()->OnEncoder((int32_t)event);
    }
    return true;
}

bool StandaloneView::on_touch(const TouchEvent event) {
    if (get_application_information()->header_version > 1) {
        return get_application_information()->OnTouchEvent(event.point.x(), event.point.y(), (uint32_t)event.type);
    }
    return false;
}

bool StandaloneView::on_keyboard(const KeyboardEvent event) {
    if (get_application_information()->header_version > 1) {
        return get_application_information()->OnKeyboard((uint8_t)event);
    }
    return false;
}

void StandaloneView::frame_sync() {
    // skip first refresh
    if (!initialized) {
        initialized = true;
    } else {
        get_application_information()->on_event(STANDALONE_EVENT_FRAME_SYNC);
    }
}

void StandaloneView::baseband_event() {
    get_application_information()->on_event(STANDALONE_EVENT_BASEBAND);
}

void StandaloneView::on_after_attach() {
    context().focus_manager().setMirror(this);
    get_application_information()->initialize(api);
}

void StandaloneView::on_before_detach() {
    get_application_information()->shutdown();
    standalone_cleanup_hardware();
    standalone_clear_bundled_baseband();
    standaloneView = nullptr;
    context().focus_manager().clearMirror();
}

void StandaloneView::exit() {
    nav_.pop();
}

}  // namespace ui

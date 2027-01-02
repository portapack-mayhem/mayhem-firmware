/*
 * Copyright (C) 2023 Bernd Herzog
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

#include "usb_serial_shell.hpp"
#include "chibios_cpp.hpp"
#include "event_m0.hpp"
#include "baseband_api.hpp"
#include "radio.hpp"
#include "core_control.hpp"
#include "bitmap.hpp"
#include "png_writer.hpp"
#include "irq_controls.hpp"

#include "portapack.hpp"
#include "portapack_hal.hpp"
#include "gpio.hpp"
using namespace gpio_control;

#include "jtag_target_gpio.hpp"
#include "cpld_max5.hpp"
#include "portapack_cpld_data.hpp"
#include "crc.hpp"
#include "hackrf_cpld_data.hpp"
#include "performance_counter.hpp"

#include "usb_serial_asyncmsg.hpp"
#include "usb_serial_device_to_host.h"
#include "i2c_device_to_host.h"
#include "chprintf.h"
#include "chqueues.h"
#include "ui_external_items_menu_loader.hpp"
#include "ui_flash_utility.hpp"
#include "untar.hpp"
#include "ui_widget.hpp"
#include "file_path.hpp"

#include "ui_navigation.hpp"
#include "usb_serial_shell_filesystem.hpp"

#include "portapack_persistent_memory.hpp"

#include <string>
#include <cstring>
#include <libopencm3/lpc43xx/wwdt.h>

#define SHELL_WA_SIZE THD_WA_SIZE(1024 * 3)
#define palOutputPad(port, pad) (LPC_GPIO->DIR[(port)] |= 1 << (pad))

static EventDispatcher* _eventDispatcherInstance = NULL;
static bool shell_i2c_created = false;
static EventDispatcher* getEventDispatcherInstance() {
    return _eventDispatcherInstance;
}

static ui::NavigationView* get_navigation_view() {
    auto evtd = getEventDispatcherInstance();
    auto top_widget = evtd ? evtd->getTopWidget() : nullptr;
    return top_widget ? static_cast<ui::SystemView*>(top_widget)->get_navigation_view() : nullptr;
}

// Closes the app in the thread it runs in, so that the radio, the baseband and the SD card
// are at rest before a restart. Goes on without that if the app hangs.
static void close_app() {
    const auto go_home = [](void*) { get_navigation_view()->home(false); };
    if (get_navigation_view())
        getEventDispatcherInstance()->run_in_event_loop(go_home, nullptr, S2ST(2));
    m4_request_shutdown();
    chThdSleepMilliseconds(50);
}

// Restarts the device after about 2 s, for when an app hangs.
static void start_watchdog() {
    WWDT_MOD = WWDT_MOD_WDEN | WWDT_MOD_WDRESET;
    WWDT_TC = 6000000;
    WWDT_FEED_SEQUENCE;
}

static void cmd_reboot(BaseSequentialStream* chp, int argc, char* argv[]) {
    (void)chp;
    (void)argc;
    (void)argv;

    start_watchdog();
    close_app();

    LPC_RGU->RESET_CTRL[0] = (1 << 0);
}

static void cmd_dfu(BaseSequentialStream* chp, int argc, char* argv[]) {
    (void)chp;
    (void)argc;
    (void)argv;

    close_app();

    LPC_SCU->SFSP2_8 = (LPC_SCU->SFSP2_8 & ~(7)) | 4;
    palOutputPad(5, 7);
    palSetPad(5, 7);

    LPC_RGU->RESET_CTRL[0] = (1 << 0);
}

static void cmd_hackrf(BaseSequentialStream* chp, int argc, char* argv[]) {
    (void)chp;
    (void)argc;
    (void)argv;

    close_app();
    EventDispatcher::request_stop();
}

static void cmd_sd_over_usb(BaseSequentialStream* chp, int argc, char* argv[]) {
    (void)chp;
    (void)argc;
    (void)argv;
    auto evtd = getEventDispatcherInstance();
    auto nav = get_navigation_view();
    if (!nav) return;
    bool ret = false;
    evtd->run_in_event_loop([&] {
        nav->home(false);
        ret = ui::ExternalItemsMenuLoader::run_external_app(*nav, "sdusb");
    });
    if (ret) {
        chprintf(chp, "ok\r\n");
    } else {
        chprintf(chp, "Failed to start SD over USB\r\n");
    }
    evtd->wait_finish_frame();
    evtd->emulateKeyboard('\n');
}

bool strEndsWith(const std::u16string& str, const std::u16string& suffix) {
    if (str.length() >= suffix.length()) {
        std::u16string endOfString = str.substr(str.length() - suffix.length());
        return endOfString == suffix;
    } else {
        return false;
    }
}

static void cmd_flash(BaseSequentialStream* chp, int argc, char* argv[]) {
    if (argc != 1) {
        chprintf(chp, "Usage: flash /FIRMWARE/portapack-mayhem-firmware.bin\r\n");
        return;
    }

    auto path = path_from_string8(argv[0]);

    if (!std::filesystem::file_exists(path)) {
        chprintf(chp, "file not found.\r\n");
        return;
    }

    auto evtd = getEventDispatcherInstance();
    auto nav = get_navigation_view();
    if (!nav) return;
    ui::FlashUtilityView* open_view = nullptr;
    evtd->run_in_event_loop([&] {
        nav->home(false);
        // call nav with flash
        open_view = nav->push<ui::FlashUtilityView>();
    });
    chprintf(chp, "Flashing started\r\n");
    chThdSleepMilliseconds(150);  // to give display some time to paint the screen
    bool ok = false;
    evtd->run_in_event_loop([&] {
        ok = open_view->flash_firmware(path.native());
    });
    if (!ok) {
        chprintf(chp, "error\r\n");
    }
}

static void cmd_screenshot(BaseSequentialStream* chp, int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    ensure_directory(screenshots_dir);
    auto path = next_filename_matching_pattern(screenshots_dir / u"SCR_????.PNG");

    if (path.empty())
        return;

    PNGWriter png;
    auto error = png.create(path);
    if (error)
        return;

    std::vector<ui::ColorRGB888> row(ui::screen_width);
    for (int i = 0; i < ui::screen_height; i++) {
        portapack::display.read_pixels({0, i, ui::screen_width, 1}, row);
        png.write_scanline(row);
    }

    chprintf(chp, "generated %s\r\n", path.string().c_str());
}

static constexpr char hex_digits[] = "0123456789ABCDEF";

// calculates the 1 byte rgb value, and add 32 to it, so it can be a printable character.
static char getChrFromRgb(uint8_t r, uint8_t g, uint8_t b) {
    uint8_t chR = r >> 6;  // 3bit
    uint8_t chG = g >> 6;  // 3bit
    uint8_t chB = b >> 6;  // 3bit
    uint8_t res = chR << 4 | chG << 2 | chB;
    res += 32;
    return res;
}

// keep track of a buffer, and sends only if full. not only line by line
static void screenbuffer_helper_add(BaseSequentialStream* chp, char* buffer, size_t& wp, char ch) {
    buffer[wp++] = ch;
    if (wp > USBSERIAL_BUFFERS_SIZE - 1) {
        fillOBuffer(&((SerialUSBDriver*)chp)->oqueue, (const uint8_t*)buffer, USBSERIAL_BUFFERS_SIZE);
        wp = 0;
    }
}

// gives full color.
static void cmd_screenframe(BaseSequentialStream* chp, int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    auto evtd = getEventDispatcherInstance();
    evtd->enter_shell_working_mode();

    const size_t width = ui::screen_width;
    const size_t raw_bytes = width * sizeof(ui::ColorRGB888);
    const size_t line_bytes = width * 6 + 2;
    const bool use_usb_direct = (chp == reinterpret_cast<BaseSequentialStream*>(&SUSBD1));

    // Prefer 2 line buffers so USB DMA TX overlaps with the next LCD scanline read;
    // fall back to 1 line buffer or buffered queue writes if heap is tight.
    uint8_t* dma_mem = nullptr;
    size_t num_bufs = 0;
    if (use_usb_direct) {
        dma_mem = static_cast<uint8_t*>(chHeapAlloc(nullptr, line_bytes * 2));
        if (dma_mem) {
            num_bufs = 2;
        } else {
            dma_mem = static_cast<uint8_t*>(chHeapAlloc(nullptr, line_bytes));
            if (dma_mem) num_bufs = 1;
        }
    }

    if (dma_mem) {
        uint8_t* bufs[2] = {dma_mem, (num_bufs == 2) ? (dma_mem + line_bytes) : dma_mem};
        size_t cur = 0;
        bool ok = true;

        for (int y = 0; y < ui::screen_height; y++) {
            if (num_bufs == 1 && y > 0 && !usb_serial_tx_wait()) {
                ok = false;
                break;
            }

            uint8_t* dst = bufs[cur];
            // Read RGB888 into the second half of dst, then expand in-place to ASCII hex.
            auto* raw = reinterpret_cast<ui::ColorRGB888*>(dst + raw_bytes);
            portapack::display.read_pixels({0, y, static_cast<ui::Dim>(width), 1}, raw, width);

            const uint8_t* src = dst + raw_bytes;
            uint8_t* out = dst;
            for (size_t i = 0; i < raw_bytes; i++) {
                const uint8_t v = src[i];
                *out++ = hex_digits[v >> 4];
                *out++ = hex_digits[v & 0x0f];
            }
            *out++ = '\r';
            *out++ = '\n';

            if (!usb_serial_tx_direct_start(dst, line_bytes)) {
                ok = false;
                break;
            }
            cur ^= (num_bufs - 1);
        }

        if (ok) {
            usb_serial_tx_wait();
        }
        chHeapFree(dma_mem);
    } else {
        std::vector<ui::ColorRGB888> row(width);
        char buffer[USBSERIAL_BUFFERS_SIZE];
        size_t wp = 0;

        for (int y = 0; y < ui::screen_height; y++) {
            portapack::display.read_pixels({0, y, static_cast<ui::Dim>(width), 1}, row);
            const auto* src = reinterpret_cast<const uint8_t*>(row.data());
            for (size_t i = 0; i < raw_bytes; i++) {
                const uint8_t v = src[i];
                screenbuffer_helper_add(chp, buffer, wp, hex_digits[v >> 4]);
                screenbuffer_helper_add(chp, buffer, wp, hex_digits[v & 0x0f]);
            }
            screenbuffer_helper_add(chp, buffer, wp, '\r');
            screenbuffer_helper_add(chp, buffer, wp, '\n');
        }
        if (wp > 0) {
            fillOBuffer(&((SerialUSBDriver*)chp)->oqueue, (const uint8_t*)buffer, wp);
        }
    }

    evtd->exit_shell_working_mode();

    chprintf(chp, "ok\r\n");
}

// sends only 1 byte (printable only) per pixel, so around 96 colors
static void cmd_screenframeshort(BaseSequentialStream* chp, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    auto evtd = getEventDispatcherInstance();
    evtd->enter_shell_working_mode();

    const size_t width = ui::screen_width;
    const size_t raw_bytes = width * sizeof(ui::ColorRGB888);
    const size_t line_bytes = width + 2;
    const bool use_usb_direct = (chp == reinterpret_cast<BaseSequentialStream*>(&SUSBD1));

    uint8_t* dma_mem = nullptr;
    size_t num_bufs = 0;
    if (use_usb_direct) {
        dma_mem = static_cast<uint8_t*>(chHeapAlloc(nullptr, raw_bytes * 2));
        if (dma_mem) {
            num_bufs = 2;
        } else {
            dma_mem = static_cast<uint8_t*>(chHeapAlloc(nullptr, raw_bytes));
            if (dma_mem) num_bufs = 1;
        }
    }

    if (dma_mem) {
        uint8_t* bufs[2] = {dma_mem, (num_bufs == 2) ? (dma_mem + raw_bytes) : dma_mem};
        size_t cur = 0;
        bool ok = true;

        for (int y = 0; y < ui::screen_height; y++) {
            if (num_bufs == 1 && y > 0 && !usb_serial_tx_wait()) {
                ok = false;
                break;
            }

            uint8_t* dst = bufs[cur];
            auto* raw = reinterpret_cast<ui::ColorRGB888*>(dst);
            portapack::display.read_pixels({0, y, static_cast<ui::Dim>(width), 1}, raw, width);

            // Compress RGB888 in-place to 1 printable byte per pixel + "\r\n".
            for (size_t i = 0; i < width; ++i) {
                dst[i] = static_cast<uint8_t>(getChrFromRgb(raw[i].r, raw[i].g, raw[i].b));
            }
            dst[width] = '\r';
            dst[width + 1] = '\n';

            if (!usb_serial_tx_direct_start(dst, line_bytes)) {
                ok = false;
                break;
            }
            cur ^= (num_bufs - 1);
        }

        if (ok) {
            usb_serial_tx_wait();
        }
        chHeapFree(dma_mem);
    } else {
        std::vector<ui::ColorRGB888> row(width);
        char buffer[USBSERIAL_BUFFERS_SIZE];
        size_t wp = 0;
        for (int y = 0; y < ui::screen_height; y++) {
            portapack::display.read_pixels({0, y, static_cast<ui::Dim>(width), 1}, row);
            for (size_t i = 0; i < width; ++i) {
                screenbuffer_helper_add(chp, buffer, wp, getChrFromRgb(row[i].r, row[i].g, row[i].b));
            }
            screenbuffer_helper_add(chp, buffer, wp, '\r');
            screenbuffer_helper_add(chp, buffer, wp, '\n');
        }
        if (wp > 0) {
            fillOBuffer(&((SerialUSBDriver*)chp)->oqueue, (const uint8_t*)buffer, wp);
        }
    }

    evtd->exit_shell_working_mode();
    chprintf(chp, "\r\nok\r\n");
}

static void cmd_write_memory(BaseSequentialStream* chp, int argc, char* argv[]) {
    if (argc != 2) {
        chprintf(chp, "usage: write_memory <address> <value (1 or 4 bytes)>\r\n");
        chprintf(chp, "example: write_memory 0x40004008 0x00000002\r\n");
        return;
    }

    int value_length = strlen(argv[1]);
    if (value_length != 10 && value_length != 4) {
        chprintf(chp, "usage: write_memory <address> <value (1 or 4 bytes)>\r\n");
        chprintf(chp, "example: write_memory 0x40004008 0x00000002\r\n");
        return;
    }

    uint32_t address = strtoul(argv[0], NULL, 16);
    uint32_t value = strtoul(argv[1], NULL, 16);

    if (value_length == 10) {
        if (address & 3) {
            chprintf(chp, "error: address must be a multiple of 4\r\n");
            return;
        }
        uint32_t* data_pointer = (uint32_t*)address;
        *data_pointer = value;
    } else {
        uint8_t* data_pointer = (uint8_t*)address;
        *data_pointer = (uint8_t)value;
    }

    chprintf(chp, "ok\r\n");
}

static void cmd_read_memory(BaseSequentialStream* chp, int argc, char* argv[]) {
    if (argc != 1) {
        chprintf(chp, "usage: read_memory 0x40004008\r\n");
        return;
    }

    uint32_t address = strtoul(argv[0], NULL, 16);
    if (address & 3) {
        // A word read from an unaligned address is a Hard Fault on the M0: the device
        // stopped on a Guru screen for one mistyped (or miscomputed) address.
        chprintf(chp, "error: address must be a multiple of 4\r\n");
        return;
    }
    uint32_t* data_pointer = (uint32_t*)address;

    chprintf(chp, "%x\r\n", *data_pointer);
}

static void cmd_button(BaseSequentialStream* chp, int argc, char* argv[]) {
    if (argc != 1) {
        chprintf(chp, "usage: button 1\r\n");
        return;
    }

    int button = (int)strtol(argv[0], NULL, 10);
    if (button < 1 || button > 8) {
        chprintf(chp, "usage: button <number 1 to 8>\r\n");
        return;
    }

    control::debug::inject_switch(button);

    // Wait two frame syncs to ensure action has painted
    auto evtd = getEventDispatcherInstance();
    evtd->wait_finish_frame();
    evtd->wait_finish_frame();

    chprintf(chp, "ok\r\n");
}

static void cmd_touch(BaseSequentialStream* chp, int argc, char* argv[]) {
    if (argc != 2) {
        chprintf(chp, "usage: touch x y\r\n");
        return;
    }

    int x = (int)strtol(argv[0], NULL, 10);
    int y = (int)strtol(argv[1], NULL, 10);
    if (x < 0 || x >= ui::screen_width || y < 0 || y >= ui::screen_height) {
        chprintf(chp, "usage: touch x y\r\n");
        return;
    }

    auto evtd = getEventDispatcherInstance();
    if (evtd == NULL) {
        chprintf(chp, "error\r\n");
        return;
    }
    evtd->emulateTouch({{x, y}, ui::TouchEvent::Type::Start});
    evtd->emulateTouch({{x, y}, ui::TouchEvent::Type::End});

    // Wait two frame syncs to ensure action has painted
    evtd->wait_finish_frame();
    evtd->wait_finish_frame();

    chprintf(chp, "ok\r\n");
}

// send ascii keys in 2 char hex representation. Can send multiple keys at once like: keyboard 414243 (this will be ABC)
static void cmd_keyboard(BaseSequentialStream* chp, int argc, char* argv[]) {
    if (argc != 1) {
        chprintf(chp, "usage: keyboard XX\r\n");
        return;
    }

    auto evtd = getEventDispatcherInstance();
    if (evtd == NULL) {
        chprintf(chp, "error\r\n");
        return;
    }

    size_t data_string_len = strlen(argv[0]);
    if (data_string_len % 2 != 0) {
        chprintf(chp, "usage: keyboard XXXX\r\n");
        return;
    }

    for (size_t i = 0; i < data_string_len; i++) {
        char c = argv[0][i];
        if ((c < '0' || c > '9') && (c < 'A' || c > 'F')) {
            chprintf(chp, "usage: keyboard XX\r\n");
            return;
        }
    }

    char buffer[3] = {0, 0, 0};
    size_t ignored = 0;

    for (size_t i = 0; i < data_string_len / 2; i++) {
        buffer[0] = argv[0][i * 2];
        buffer[1] = argv[0][i * 2 + 1];
        uint8_t chr = (uint8_t)strtol(buffer, NULL, 16);
        if (!evtd->emulateKeyboard(chr)) ignored++;
    }

    // Wait two frame syncs to ensure action has painted
    evtd->wait_finish_frame();
    evtd->wait_finish_frame();

    if (ignored > 0) {
        chprintf(chp, "error, nothing took %d of the keys\r\n", ignored);
        return;
    }
    chprintf(chp, "ok\r\n");
}

static void cmd_rtcget(BaseSequentialStream* chp, int argc, char* argv[]) {
    (void)chp;
    (void)argc;
    (void)argv;

    rtc::RTC datetime;
    rtc_time::now(datetime);

    chprintf(chp, "Current time: %04d-%02d-%02d %02d:%02d:%02d\r\n", datetime.year(), datetime.month(), datetime.day(), datetime.hour(), datetime.minute(), datetime.second());
}

static void cmd_rtcset(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage =
        "usage: rtcset [year] [month] [day] [hour] [minute] [second]\r\n"
        "  all fields are required; milliseconds zero when set\r\n"
        "  (fractional seconds are not supported)\r\n";

    if (argc != 6) {
        chprintf(chp, usage);
        return;
    }

    // TODO: additional commands/parameters for DST?
    rtc::RTC new_datetime{
        (uint16_t)strtol(argv[0], NULL, 10), (uint8_t)strtol(argv[1], NULL, 10),
        (uint8_t)strtol(argv[2], NULL, 10), (uint32_t)strtol(argv[3], NULL, 10),
        (uint32_t)strtol(argv[4], NULL, 10), (uint32_t)strtol(argv[5], NULL, 10)};
    rtc_time::set(new_datetime);

    chprintf(chp, "ok\r\n");
}

static void cpld_info(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage =
        "usage: cpld_info <device>\r\n"
        "  supported modes:\r\n"
#ifndef PRALINE
        "    cpld_info hackrf\r\n"
#endif
        "    cpld_info portapack\r\n";
    if (argc != 1) {
        chprintf(chp, usage);
        return;
    }

    if (strncmp(argv[0], "hackrf", 5) == 0) {
#ifndef PRALINE
        jtag::GPIOTarget jtag_target_hackrf_cpld{
            cpld_tck,
            cpld_tms,
            cpld_tdi,
            cpld_tdo,
        };

        hackrf::one::cpld::CPLD hackrf_cpld{jtag_target_hackrf_cpld};
        {
            CRC<32> crc{0x04c11db7, 0xffffffff, 0xffffffff};

            hackrf_cpld.prepare_read_eeprom();

            for (const auto& block : hackrf::one::cpld::verify_blocks) {
                auto from_device = hackrf_cpld.read_block_eeprom(block.id);

                for (std::array<bool, 274UL>::reverse_iterator i = from_device.rbegin(); i != from_device.rend(); ++i) {
                    auto bit = *i;
                    crc.process_bit(bit);
                }
            }

            hackrf_cpld.finalize_read_eeprom();
            chprintf(chp, "CPLD eeprom firmware checksum: 0x%08X\r\n", crc.checksum());
        }

        {
            CRC<32> crc{0x04c11db7, 0xffffffff, 0xffffffff};

            hackrf_cpld.prepare_read_sram();

            for (const auto& block : hackrf::one::cpld::verify_blocks) {
                auto from_device = hackrf_cpld.read_block_sram(block);

                for (std::array<bool, 274UL>::reverse_iterator i = from_device.rbegin(); i != from_device.rend(); ++i) {
                    auto bit = *i;
                    crc.process_bit(bit);
                }
            }

            hackrf_cpld.finalize_read_sram(hackrf::one::cpld::verify_blocks[0].id);
            chprintf(chp, "CPLD sram firmware checksum: 0x%08X\r\n", crc.checksum());
        }
#else
        chprintf(chp, "HackRF CPLD not present on PRALINE\r\n");
#endif

    } else if (strncmp(argv[0], "portapack", 5) == 0) {
        jtag::GPIOTarget target{
            cpld_tck,
            portapack_cpld_tms,
            cpld_tdi,
            portapack_cpld_tdo};
        jtag::JTAG jtag{target};
        portapack::cpld::CPLD cpld{jtag};

        cpld.reset();
        cpld.run_test_idle();
        uint32_t idcode = cpld.get_idcode();

        chprintf(chp, "CPLD IDCODE: 0x%08X\r\n", idcode);

        if (idcode == 0x20A50DD) {
            chprintf(chp, "CPLD Model: Altera MAX V 5M40Z\r\n");
            cpld.reset();
            cpld.run_test_idle();
            cpld.sample();
            cpld.bypass();
            cpld.enable();

            CRC<32> crc{0x04c11db7, 0xffffffff, 0xffffffff};
            cpld.prepare_read(0x0000);

            for (size_t i = 0; i < 3328; i++) {
                uint16_t data = cpld.read();
                crc.process_byte((data >> 0) & 0xff);
                crc.process_byte((data >> 8) & 0xff);
                crc.process_byte((data >> 16) & 0xff);
                crc.process_byte((data >> 24) & 0xff);
            }

            cpld.prepare_read(0x0001);

            for (size_t i = 0; i < 512; i++) {
                uint16_t data = cpld.read();
                crc.process_byte((data >> 0) & 0xff);
                crc.process_byte((data >> 8) & 0xff);
                crc.process_byte((data >> 16) & 0xff);
                crc.process_byte((data >> 24) & 0xff);
            }

            chprintf(chp, "CPLD firmware checksum: 0x%08X\r\n", crc.checksum());

            m4_request_shutdown();
            chThdSleepMilliseconds(1000);

            WWDT_MOD = WWDT_MOD_WDEN | WWDT_MOD_WDRESET;
            WWDT_TC = 100000 & 0xFFFFFF;
            WWDT_FEED_SEQUENCE;

        } else if (idcode == 0x00025610) {
            chprintf(chp, "CPLD Model: AGM AG256SL100\r\n");

            if (cpld.AGM_enter_maintenance_mode() == false) {
                return;
            }

            cpld.AGM_enter_read_mode();

            CRC<32> crc{0x04c11db7, 0xffffffff, 0xffffffff};
            for (size_t i = 0; i < 2048; i++) {
                uint32_t data = cpld.AGM_read(i);
                crc.process_byte((data >> 0) & 0xff);
                crc.process_byte((data >> 8) & 0xff);
                crc.process_byte((data >> 16) & 0xff);
                crc.process_byte((data >> 24) & 0xff);
            }

            cpld.AGM_exit_maintenance_mode();

            chprintf(chp, "CPLD firmware checksum: 0x%08X\r\n", crc.checksum());

            m4_request_shutdown();
            chThdSleepMilliseconds(1000);

            WWDT_MOD = WWDT_MOD_WDEN | WWDT_MOD_WDRESET;
            WWDT_TC = 100000 & 0xFFFFFF;
            WWDT_FEED_SEQUENCE;

        } else {
            chprintf(chp, "CPLD Model: unknown\r\n");
        }

    } else {
        chprintf(chp, usage);
    }
}

// For output while the event loop, and so the whole UI, waits for a command. False if the host takes
// nothing for 3 s: one that was closed in the middle must not freeze the device.
static bool write_or_give_up(BaseSequentialStream* chp, const char* data, size_t size) {
    return size == 0 || chnWriteTimeout((BaseChannel*)chp, (const uint8_t*)data, size, S2ST(3)) == size;
}

// walks throught the given widget's childs in recurse to get all support text and pass it to a callback function, until that returns false
static bool widget_collect_accessibility(BaseSequentialStream* chp, ui::Widget* w, bool (*callback)(BaseSequentialStream*, const std::string&, const std::string&), ui::Widget* focusedWidget) {
    for (auto child : w->children()) {
        if (!child->hidden()) {
            std::string res = "";
            child->getAccessibilityText(res);
            std::string strtype = "";
            child->getWidgetName(strtype);
            const bool focused = child == focusedWidget;
            if (focused) {
                // Always listed, or a host cannot tell where its input goes.
                if (strtype.empty()) strtype = "Widget";
                strtype += "*";
            }
            if (callback != NULL && (focused || !res.empty()) && !callback(chp, res, strtype)) return false;
            if (!widget_collect_accessibility(chp, child, callback, focusedWidget)) return false;
        }
    }
    return true;
}

// callback when it found any response from a widget
static bool accessibility_callback(BaseSequentialStream* chp, const std::string& strResult, const std::string& wgType) {
    const std::string type = wgType.empty() ? "" : "[" + wgType + "] ";
    return write_or_give_up(chp, type.c_str(), type.length()) &&
           write_or_give_up(chp, strResult.c_str(), strResult.length()) &&
           write_or_give_up(chp, "\r\n", 2);
}

// gets all widget's accessibility helper text
static void cmd_accessibility_readall(BaseSequentialStream* chp, int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    auto evtd = getEventDispatcherInstance();
    if (evtd == NULL) {
        chprintf(chp, "error Can't get Event Dispatcher\r\n");
        return;
    }
    auto wg = evtd->getTopWidget();
    if (wg == NULL) {
        chprintf(chp, "error Can't get top Widget\r\n");
        return;
    }
    // An app can add and delete widgets at any time, so it has to wait meanwhile.
    evtd->enter_shell_working_mode();
    const bool ok = widget_collect_accessibility(chp, wg, accessibility_callback, evtd->getFocusedWidget());
    evtd->exit_shell_working_mode();
    chprintf(chp, ok ? "ok\r\n" : "\r\nerror\r\n");
}

// gets focused widget's accessibility helper text
static void cmd_accessibility_readcurr(BaseSequentialStream* chp, int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    auto evtd = getEventDispatcherInstance();
    if (evtd == NULL) {
        chprintf(chp, "error Can't get Event Dispatcher\r\n");
        return;
    }

    std::string res = "";
    std::string strtype = "";
    evtd->run_in_event_loop([&] {
        auto wg = evtd->getFocusedWidget();
        if (wg) wg->getAccessibilityText(res);
        if (wg && res.empty()) {
            // try with parent
            wg = wg->parent();
            if (wg) wg->getAccessibilityText(res);
        }
        if (wg) wg->getWidgetName(strtype);
    });
    if (res.empty()) {
        chprintf(chp, "error Widget not providing accessibility info\r\n");
        return;
    }
    accessibility_callback(chp, res, strtype);
    chprintf(chp, "\r\nok\r\n");
}

static void cmd_appstart(BaseSequentialStream* chp, int argc, char* argv[]) {
    if (argc != 1) {
        chprintf(chp, "Usage: appstart APPCALLNAME\r\n");
        return;
    }
    auto nav = get_navigation_view();
    if (!nav) return;
    // Start on the event loop's thread, as a tap on a tile would, so heavy view
    // constructors don't overflow the shell's 3 kB stack or race with painting.
    bool ok = false;
    getEventDispatcherInstance()->run_in_event_loop([&] { ok = nav->StartAppByName(argv[0]); });
    chprintf(chp, ok ? "ok\r\n" : "error\r\n");
}

static void print_app_info(BaseSequentialStream* chp, const char* id, const char* name, app_location_t location) {
    // In the order of app_location_t
    static const char* const locations[] = {"UTIL", "RX", "TX", "DEBUG", "HOME", "SETTINGS", "GAMES", "TRX"};

    if (id == nullptr || *id == 0) return;
    chprintf(chp, "%s %s [%s]\r\n", id, name, location <= TRX ? locations[location] : "OTHER");
}

// returns the installed apps, those can be called by appstart APPNAME
static void cmd_applist(BaseSequentialStream* chp, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    // todo U-foka : sort the list
    for (auto& element : ui::NavigationView::appList) {
        print_app_info(chp, element.id, element.displayName, element.menuLocation);
    }
    ui::ExternalItemsMenuLoader::load_all_external_items_callback([chp](ui::AppInfoConsole& info) {
        print_app_info(chp, info.appCallName, info.appFriendlyName, info.appLocation);
    });
    chprintf(chp, "ok\r\n");
}

static void cmd_cpld_read(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage =
        "usage: cpld_read <device> <target>\r\n"
        "  device can be: hackrf, portapack\r\n"
        "  target can be: sram (hackrf only), eeprom\r\n";

    if (argc != 2) {
        chprintf(chp, usage);
        return;
    }

    if (strncmp(argv[0], "hackrf", 5) == 0) {
#ifndef PRALINE
        if (strncmp(argv[1], "eeprom", 5) == 0) {
            jtag::GPIOTarget jtag_target_hackrf_cpld{
                cpld_tck,
                cpld_tms,
                cpld_tdi,
                cpld_tdo,
            };

            hackrf::one::cpld::CPLD hackrf_cpld{jtag_target_hackrf_cpld};

            hackrf_cpld.prepare_read_eeprom();

            for (const auto& block : hackrf::one::cpld::verify_blocks) {
                auto from_device = hackrf_cpld.read_block_eeprom(block.id);

                chprintf(chp, "bank %04X: ", block.id);
                uint32_t n = 6;
                uint8_t byte = 0;
                for (std::array<bool, 274UL>::reverse_iterator i = from_device.rbegin(); i != from_device.rend(); ++i) {
                    auto bit = *i;
                    byte |= bit << (7 - (n % 8));
                    if (n % 8 == 7) {
                        chprintf(chp, "%02X ", byte);
                        byte = 0;
                    }
                    n++;
                }
                chprintf(chp, "\r\n");
            }

            hackrf_cpld.finalize_read_eeprom();
        }

        else if (strncmp(argv[1], "sram", 5) == 0) {
            jtag::GPIOTarget jtag_target_hackrf_cpld{
                cpld_tck,
                cpld_tms,
                cpld_tdi,
                cpld_tdo,
            };

            hackrf::one::cpld::CPLD hackrf_cpld{jtag_target_hackrf_cpld};

            hackrf_cpld.prepare_read_sram();

            for (const auto& block : hackrf::one::cpld::verify_blocks) {
                auto from_device = hackrf_cpld.read_block_sram(block);

                chprintf(chp, "bank %04X: ", block.id);
                uint32_t n = 6;
                uint8_t byte = 0;
                for (std::array<bool, 274UL>::reverse_iterator i = from_device.rbegin(); i != from_device.rend(); ++i) {
                    auto bit = *i;
                    byte |= bit << (7 - (n % 8));
                    if (n % 8 == 7) {
                        chprintf(chp, "%02X ", byte);
                        byte = 0;
                    }
                    n++;
                }
                chprintf(chp, "\r\n");
            }

            hackrf_cpld.finalize_read_sram(hackrf::one::cpld::verify_blocks[0].id);
        }
#else
        chprintf(chp, "HackRF CPLD not present on PRALINE\r\n");
#endif
    } else if (strncmp(argv[0], "portapack", 5) == 0) {
        jtag::GPIOTarget target{
            cpld_tck,
            portapack_cpld_tms,
            cpld_tdi,
            portapack_cpld_tdo};
        jtag::JTAG jtag{target};
        portapack::cpld::CPLD cpld{jtag};

        cpld.reset();
        cpld.run_test_idle();
        uint32_t idcode = cpld.get_idcode();

        chprintf(chp, "CPLD IDCODE: 0x%08X\r\n", idcode);

        if (idcode == 0x20A50DD) {
            chprintf(chp, "CPLD Model: Altera MAX V 5M40Z\r\n");
            cpld.reset();
            cpld.run_test_idle();
            cpld.sample();
            cpld.bypass();
            cpld.enable();

            cpld.prepare_read(0x0000);

            for (size_t i = 0; i < 3328; i++) {
                uint16_t data = cpld.read();
                chprintf(chp, "%d: 0x%04X\r\n", i, data);
            }

            cpld.prepare_read(0x0001);

            for (size_t i = 0; i < 512; i++) {
                uint16_t data = cpld.read();
                chprintf(chp, "%d: 0x%04X\r\n", i, data);
            }

            m4_request_shutdown();
            chThdSleepMilliseconds(1000);

            WWDT_MOD = WWDT_MOD_WDEN | WWDT_MOD_WDRESET;
            WWDT_TC = 100000 & 0xFFFFFF;
            WWDT_FEED_SEQUENCE;

        } else if (idcode == 0x00025610) {
            chprintf(chp, "CPLD Model: AGM AG256SL100\r\n");

            if (cpld.AGM_enter_maintenance_mode() == false) {
                return;
            }

            cpld.AGM_enter_read_mode();

            for (size_t i = 0; i < 2048; i++) {
                uint32_t data = cpld.AGM_read(i);
                if (i % 4 == 0)
                    chprintf(chp, "%5d: ", i * 4);

                chprintf(chp, "0x%08X", data);

                if (i % 4 == 3)
                    chprintf(chp, "\r\n");
                else
                    chprintf(chp, " ");
            }

            cpld.AGM_exit_maintenance_mode();

            m4_request_shutdown();
            chThdSleepMilliseconds(1000);

            WWDT_MOD = WWDT_MOD_WDEN | WWDT_MOD_WDRESET;
            WWDT_TC = 100000 & 0xFFFFFF;
            WWDT_FEED_SEQUENCE;

        } else {
            chprintf(chp, "CPLD Model: unknown\r\n");
        }

    } else {
        chprintf(chp, usage);
    }
}

static uint32_t reverse(uint32_t x) {
    x = ((x >> 1) & 0x55555555u) | ((x & 0x55555555u) << 1);
    x = ((x >> 2) & 0x33333333u) | ((x & 0x33333333u) << 2);
    x = ((x >> 4) & 0x0f0f0f0fu) | ((x & 0x0f0f0f0fu) << 4);
    x = ((x >> 8) & 0x00ff00ffu) | ((x & 0x00ff00ffu) << 8);
    x = ((x >> 16) & 0xffffu) | ((x & 0xffffu) << 16);
    return x;
}

static void cmd_cpld_write(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage =
        "usage: cpld_write <device> <target> <file>\r\n"
        "  device can be: hackrf, portapack\r\n"
        "  target can be: sram (hackrf only), eeprom\r\n"
        "  currently only \"cpld_write portapack eeprom <file>\" is supported\r\n";

    if (argc != 3) {
        chprintf(chp, usage);
        return;
    }

    if (strncmp(argv[0], "hackrf", 5) == 0) {
        chprintf(chp, usage);
    } else if (strncmp(argv[0], "portapack", 5) == 0) {
        if (strncmp(argv[1], "eeprom", 5) == 0) {
            jtag::GPIOTarget target{
                cpld_tck,
                portapack_cpld_tms,
                cpld_tdi,
                portapack_cpld_tdo};
            jtag::JTAG jtag{target};
            portapack::cpld::CPLD cpld{jtag};

            cpld.reset();
            cpld.run_test_idle();
            uint32_t idcode = cpld.get_idcode();

            chprintf(chp, "CPLD IDCODE: 0x%08X\r\n", idcode);

            if (idcode == 0x00025610) {
                chprintf(chp, "CPLD Model: AGM AG256SL100\r\n");

                if (cpld.AGM_enter_maintenance_mode() == false) {
                    return;
                }

                File* file = new File();
                auto path = path_from_string8(argv[2]);
                auto error = file->open(path);

                if (error.is_valid()) {
                    chprintf(chp, "Error opening file: %s %d %s\r\n", argv[2], error.value().code(), error.value().what().c_str());
                    delete file;
                    cpld.AGM_exit_maintenance_mode();
                    return;
                }

                auto data = std::make_unique<std::array<uint32_t, 1801>>();
                uint32_t magic = 0;
                bool magic_found = false;
                uint32_t expected_address = 0;

                auto readData = std::vector<uint8_t>();

                chprintf(chp, "Reading file...\r\n");
                file->seek(0);

                while (!file->eof().value()) {
                    uint32_t remainingData = readData.size();
                    uint32_t bytesToRead = 512 - remainingData;

                    readData.resize(512);

                    auto result = file->read(readData.data() + remainingData, bytesToRead);

                    if (result.is_error()) {
                        chprintf(chp, "Error reading file: %d %s\r\n", result.error().code(), result.error().what().c_str());
                        cpld.AGM_exit_maintenance_mode();
                        file->close();
                        delete file;
                        return;
                    }

                    if (result.value() != 512)
                        readData.resize(remainingData + result.value());

                    do {
                        auto it = std::find(readData.begin(), readData.end(), '\n');
                        if (it != readData.end()) {
                            std::string line(readData.begin(), it);
                            readData.erase(readData.begin(), it + 1);

                            line.erase(std::remove(line.begin(), line.end(), '\r'), line.end());
                            line.erase(std::remove(line.begin(), line.end(), '\n'), line.end());

                            auto prefix = line.find("sdr 64 -tdi ", 0);
                            auto suffix = line.find("0040", line.size() - 4);

                            if (prefix == 0 && suffix == line.size() - 4) {
                                std::string dataString = line.substr(line.size() - 16, 16);

                                uint32_t address = reverse(std::stoul(dataString.substr(8, 8), nullptr, 16) - 64) / 4;
                                uint32_t value = std::stoul(dataString.substr(0, 8), nullptr, 16);

                                if (expected_address == 299 && address == 0) {
                                    magic = value;
                                    magic_found = true;
                                    chprintf(chp, "Magic found: %08X\r\n", magic);
                                    continue;
                                }

                                if (expected_address != address) {
                                    chprintf(chp, "Error: expected address %d, got %d\r\n", expected_address, address);
                                    cpld.AGM_exit_maintenance_mode();
                                    file->close();
                                    delete file;
                                    return;
                                }

                                (*data)[expected_address] = value;
                                expected_address++;

                                if (expected_address == 1801) {
                                    if (!magic_found) {
                                        chprintf(chp, "Error: magic not found\r\n");
                                        cpld.AGM_exit_maintenance_mode();
                                        file->close();
                                        delete file;
                                        return;
                                    }

                                    chprintf(chp, "Writing data to CPLD...\r\n");
                                    file->close();
                                    delete file;

                                    cpld.AGM_write(*data, magic);

                                    cpld.AGM_enter_read_mode();

                                    CRC<32> crc{0x04c11db7, 0xffffffff, 0xffffffff};
                                    for (size_t i = 0; i < 2048; i++) {
                                        uint32_t data = cpld.AGM_read(i);
                                        crc.process_byte((data >> 0) & 0xff);
                                        crc.process_byte((data >> 8) & 0xff);
                                        crc.process_byte((data >> 16) & 0xff);
                                        crc.process_byte((data >> 24) & 0xff);
                                    }

                                    cpld.AGM_exit_maintenance_mode();

                                    chprintf(chp, "New CPLD firmware checksum: 0x%08X\r\n", crc.checksum());

                                    m4_request_shutdown();
                                    chThdSleepMilliseconds(1000);

                                    WWDT_MOD = WWDT_MOD_WDEN | WWDT_MOD_WDRESET;
                                    WWDT_TC = 100000 & 0xFFFFFF;
                                    WWDT_FEED_SEQUENCE;

                                    return;
                                    break;
                                }
                            }
                        } else {
                            break;
                        }
                    } while (true);
                }

                file->close();
                delete file;

                cpld.AGM_exit_maintenance_mode();

            } else {
                chprintf(chp, "CPLD Model: unknown\r\n");
            }
        } else {
            chprintf(chp, usage);
        }
    } else {
        chprintf(chp, usage);
    }
}

static void cmd_gotgps(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage = "usage: gotgps <lat> <lon> [altitude] [speed] [satinuse]\r\n";
    if (argc < 2 || argc > 5) {
        chprintf(chp, usage);
        return;
    }
    float lat = atof(argv[0]);
    float lon = atof(argv[1]);
    int32_t altitude = 0;
    int32_t speed = 0;
    uint8_t satinuse = 0;
    if (argc >= 3) altitude = strtol(argv[2], NULL, 10);
    if (argc >= 4) speed = strtol(argv[3], NULL, 10);
    if (argc >= 5) satinuse = strtol(argv[4], NULL, 10);
    GPSPosDataMessage msg{lat, lon, altitude, speed, satinuse};
    EventDispatcher::send_message(msg);
    chprintf(chp, "ok\r\n");
}

static void cmd_gotorientation(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage = "usage: gotorientation <angle> [tilt]\r\n";
    if (argc != 1 && argc != 2) {
        chprintf(chp, usage);
        return;
    }
    uint16_t angle = strtol(argv[0], NULL, 10);
    int16_t tilt = 400;
    if (argc >= 2) tilt = strtol(argv[1], NULL, 10);
    OrientationDataMessage msg{angle, tilt};
    EventDispatcher::send_message(msg);
    chprintf(chp, "ok\r\n");
}

static void cmd_gotenv(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage = "usage: gotenv <temperature> [humidity] [pressure] [light]\r\n";  // keeping light here too for compatibility
    if (argc < 1 || argc > 4) {
        chprintf(chp, usage);
        return;
    }
    float temp = atof(argv[0]);
    float humi = 0;
    float pressure = 0;
    uint16_t light = 0;
    if (argc > 1) humi = atof(argv[1]);
    if (argc > 2) pressure = atof(argv[2]);
    if (argc > 3) light = strtol(argv[3], NULL, 10);
    EnvironmentDataMessage msg{temp, humi, pressure};
    EventDispatcher::send_message(msg);
    // compatibility:
    if (argc > 3) {
        LightDataMessage msg{light};
        EventDispatcher::send_message(msg);
    }
    chprintf(chp, "ok\r\n");
}

static void cmd_gotlight(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage = "usage: gotlight <light_lux>\r\n";
    if (argc != 1) {
        chprintf(chp, usage);
        return;
    }
    uint16_t light = strtol(argv[0], NULL, 10);
    LightDataMessage msg{light};
    EventDispatcher::send_message(msg);
    chprintf(chp, "ok\r\n");
}

static void cmd_sysinfo(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage = "usage: sysinfo\r\n";
    (void)argv;
    if (argc > 0) {
        chprintf(chp, usage);
        return;
    }
    auto utilisation = get_cpu_utilisation_in_percent();
    std::string info =
        "M0 heap: " + to_string_dec_uint(chibios::heap_size() - chibios::heap_used()) + "\r\n" +
        "M0 largest: " + to_string_dec_uint(chibios::heap_largest()) + "\r\n" +
        "M0 stack: " + to_string_dec_uint((uint32_t)get_free_stack_space()) + "\r\n" +
        "M0 cpu%: " + to_string_dec_uint(utilisation) + "\r\n" +
        "M4 heap: " + to_string_dec_uint(shared_memory.m4_heap_usage) + "\r\n" +
        "M4 stack: " + to_string_dec_uint(shared_memory.m4_stack_usage) + "\r\n" +
        "M4 cpu%: " + to_string_dec_uint(shared_memory.m4_performance_counter) + "\r\n" +
        "M4 miss: " + to_string_dec_uint(shared_memory.m4_buffer_missed) + "\r\n" +
        "uptime: " + to_string_dec_uint(chTimeNow() / CH_FREQUENCY) + "\r\n";

    fillOBuffer(&((SerialUSBDriver*)chp)->oqueue, (const uint8_t*)info.c_str(), info.length());
    return;
}

static void cmd_radioinfo(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage = "usage: radioinfo\r\n";
    (void)argv;
    if (argc > 0) {
        chprintf(chp, usage);
        return;
    }
    std::string info =
        "receiver_model.target_frequency: " + to_string_dec_uint(portapack::receiver_model.target_frequency()) + "\r\n" +
        "receiver_model.baseband_bandwidth: " + to_string_dec_uint(portapack::receiver_model.baseband_bandwidth()) + "\r\n" +
        "receiver_model.sampling_rate: " + to_string_dec_uint(portapack::receiver_model.sampling_rate()) + "\r\n" +
        "receiver_model.modulation: " + to_string_dec_uint((uint32_t)portapack::receiver_model.modulation()) + "\r\n" +
        "receiver_model.am_configuration: " + to_string_dec_uint(portapack::receiver_model.am_configuration()) + "\r\n" +
        "receiver_model.nbfm_configuration: " + to_string_dec_uint(portapack::receiver_model.nbfm_configuration()) + "\r\n" +
        "receiver_model.wfm_configuration: " + to_string_dec_uint(portapack::receiver_model.wfm_configuration()) + "\r\n" +
        "transmitter_model.target_frequency: " + to_string_dec_uint(portapack::transmitter_model.target_frequency()) + "\r\n" +
        "transmitter_model.baseband_bandwidth: " + to_string_dec_uint(portapack::transmitter_model.baseband_bandwidth()) + "\r\n" +
        "transmitter_model.sampling_rate: " + to_string_dec_uint(portapack::transmitter_model.sampling_rate()) + "\r\n";

    fillOBuffer(&((SerialUSBDriver*)chp)->oqueue, (const uint8_t*)info.c_str(), info.length());
    return;
}

static void cmd_pmemreset(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage = "usage: pmemreset yes\r\nThis will reset pmem to defaults!\r\n";
    (void)argv;
    if (argc != 1 || strcmp(argv[0], "yes") != 0) {
        chprintf(chp, usage);
        return;
    }
    auto evtd = getEventDispatcherInstance();
    auto nav = get_navigation_view();
    if (!nav) return;
    evtd->run_in_event_loop([&] { nav->home(true); });

    portapack::persistent_memory::cache::defaults();
    // system refresh
    StatusRefreshMessage message{};
    EventDispatcher::send_message(message);
    chprintf(chp, "ok\r\n");
}

static void cmd_settingsreset(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage = "usage: settingsreset yes\r\nThis will reset all app settings to defaults!\r\n";
    (void)argv;
    if (argc != 1 || strcmp(argv[0], "yes") != 0) {
        chprintf(chp, usage);
        return;
    }
    auto evtd = getEventDispatcherInstance();
    auto nav = get_navigation_view();
    if (!nav) return;
    evtd->run_in_event_loop([&] { nav->home(true); });  // to exit all running apps

    for (const auto& entry : std::filesystem::directory_iterator(settings_dir, u"*.ini")) {
        if (std::filesystem::is_regular_file(entry.status())) {
            std::filesystem::path pth = settings_dir;
            pth += u"/" + entry.path();
            chprintf(chp, pth.string().c_str());
            chprintf(chp, "\r\n");
            f_unlink(pth.tchar());
        }
    }
    // system refresh
    StatusRefreshMessage message{};
    EventDispatcher::send_message(message);
    chprintf(chp, "ok\r\n");
}

// Asks for size bytes and reads them.
static bool read_message(BaseSequentialStream* chp, uint8_t* msg, size_t size) {
    if (size == 0) return true;
    chprintf(chp, "send %d bytes\r\n", size);
    return chSequentialStreamRead(chp, msg, size) == size;
}

// Starts the app and hands it the message.
template <typename T>
static void send_to_app(BaseSequentialStream* chp, const char* app, T& message) {
    auto nav = get_navigation_view();
    if (!nav) return;
    if (portapack::tx_locked || portapack::persistent_memory::config_tx_disabled()) {
        chprintf(chp, "error, transmitting is disabled\r\n");
        return;
    }
    getEventDispatcherInstance()->run_in_event_loop([&] { nav->StartAppByName(app); });
    if (!EventDispatcher::has_handler(message.id)) {
        chprintf(chp, "error starting %s\r\n", app);
        return;
    }
    EventDispatcher::send_message(message);
    chprintf(chp, "ok\r\n");
}

static void cmd_sendpocsag(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage = "usage: sendpocsag <addr> <msglen> [baud] [type] [function] [polarity:S|I] \r\n";
    (void)argv;
    if (argc < 2) {
        chprintf(chp, usage);
        return;
    }
    uint64_t addr = atol(argv[0]);
    int msglen = atoi(argv[1]);  // without minimum limit, since addr only don't send anything
    if (msglen > (int)PocsagTosendMessage::MAX_LENGTH || msglen < 0) {
        chprintf(chp, "error, msglen max is %d\r\n", PocsagTosendMessage::MAX_LENGTH);
        return;
    }

    int baud = 1200;
    if (argc >= 3) {
        baud = atoi(argv[2]);
        if (baud != 512 && baud != 1200 && baud != 2400) {
            chprintf(chp, "error, baud can only be 512, 1200 or 2400\r\n");
            return;
        }
    }

    int type = 2;
    if (argc >= 4) {
        type = atoi(argv[3]);
        if (type > 2 || type < 0) {
            chprintf(chp, "error, type can be 0 (ADDRESS_ONLY) 1 (NUMERIC_ONLY) 2 (ALPHANUMERIC)\r\n");
            return;
        }
    }

    char function = 'A';
    if (argc >= 5) {
        function = *argv[4];
        if (function < 'A' || function > 'D') {
            chprintf(chp, "error, function can be A, B, C or D\r\n");
            return;
        }
    }

    char polarity = 'S'; /* Standard = CCIR Rec. 584 (bit 1 = negative deviation) */
    if (argc >= 6) {
        polarity = *argv[5];
        /*
         * Legacy compatibility: old firmware used 'P'/'N' with opposite semantics.
         *   Old 'P' (phase=positive) = inverted codewords = standard POCSAG = new 'S' (Standard)
         *   Old 'N' (phase=negative) = no inversion = inverted POCSAG = new 'I' (Inverted)
         * New firmware uses 'S'/'I':
         *   'S' = Standard (CCIR Rec. 584, bit 1 = negative deviation)
         *   'I' = Inverted (bit 1 = positive deviation)
         */
        if (polarity == 'P') polarity = 'S'; /* legacy 'P' maps to Standard */
        if (polarity == 'N') polarity = 'I'; /* legacy 'N' maps to Inverted */
        if (polarity != 'S' && polarity != 'I') {
            chprintf(chp, "error, polarity can be S (Standard) or I (Inverted)\r\n");
            return;
        }
    }

    uint8_t msg[PocsagTosendMessage::MAX_LENGTH];
    if (!read_message(chp, msg, msglen)) return;

    PocsagTosendMessage message{(uint16_t)baud, (uint8_t)type, function, polarity, (uint8_t)msglen, msg, addr};
    send_to_app(chp, "pocsag_tx", message);
}

static void cmd_sendflex(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage = "usage: sendflex <capcode> <type> <msglen>\r\n  type: 0=alpha 1=numeric 2=short/tone 3=short numeric\r\n";
    if (argc < 3) {
        chprintf(chp, usage);
        return;
    }
    uint64_t capcode = strtoull(argv[0], nullptr, 10);
    if (capcode < 1 || capcode > 4297068542ULL) {
        chprintf(chp, "error, capcode 1-4297068542\r\n");
        return;
    }
    int type = atoi(argv[1]);
    if (type < 0 || type > 3) {
        chprintf(chp, "error, type 0=alpha 1=numeric 2=short/tone 3=short numeric\r\n");
        return;
    }
    int msglen = atoi(argv[2]);
    if (msglen < 0 || msglen > 240) {
        chprintf(chp, "error, msglen max 240\r\n");
        return;
    }

    uint8_t msg[240] = {0};
    if (!read_message(chp, msg, msglen)) return;

    FlexTosendMessage message{capcode, (uint8_t)type, (uint8_t)msglen, msg};
    send_to_app(chp, "flex_tx", message);
}

static void cmd_asyncmsg(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage =
        "usage: asyncmsg x\r\n"
        "  enable: apps send their messages at any time\r\n"
        "  buffer: they are kept until the next read\r\n"
        "  read: print and forget the kept messages\r\n"
        "  disable: no messages\r\n";
    if (argc != 1) {
        chprintf(chp, usage);
        return;
    }
    auto evtd = getEventDispatcherInstance();
    if (!evtd) return;

    if (strcmp(argv[0], "read") == 0) {
        // Messages come from the event loop's thread, so none is added meanwhile.
        evtd->enter_shell_working_mode();
        size_t size = 0;
        const char* const messages = UsbSerialAsyncmsg::buffered(size);
        const bool ok = write_or_give_up(chp, messages, size);
        const uint32_t lost = ok ? UsbSerialAsyncmsg::forget_buffered() : 0;
        evtd->exit_shell_working_mode();
        if (lost > 0)
            chprintf(chp, "(%d more did not fit)\r\n", lost);
        chprintf(chp, ok ? "ok\r\n" : "\r\nerror\r\n");
        return;
    }

    const bool buffer = strcmp(argv[0], "buffer") == 0;
    const bool enable = buffer || strcmp(argv[0], "enable") == 0;
    if (!enable && strcmp(argv[0], "disable") != 0) {
        chprintf(chp, usage);
        return;
    }

    bool ok = false;
    evtd->run_in_event_loop([&] { ok = UsbSerialAsyncmsg::set_buffered(buffer); });
    portapack::async_tx_enabled = enable && ok;
    chprintf(chp, ok ? "ok\r\n" : "error, not enough memory\r\n");
}

// For a host that must not transmit, whatever it opens or presses. Kept until the host
// ends it or the device restarts.
static void cmd_txlock(BaseSequentialStream* chp, int argc, char* argv[]) {
    const bool enable = argc == 1 && strcmp(argv[0], "enable") == 0;
    if (!enable && (argc != 1 || strcmp(argv[0], "disable") != 0)) {
        chprintf(chp, "usage: txlock x, x can be enable or disable\r\n");
        return;
    }
    auto nav = get_navigation_view();
    if (!nav) return;
    getEventDispatcherInstance()->run_in_event_loop([&] {
        portapack::tx_locked = enable;
        if (enable && radio::is_tx_on())
            nav->home(true);  // stops what is on the air
    });
    chprintf(chp, "ok\r\n");
}

static void cmd_setfreq(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage = "usage: setfreq freq_in_hz\r\n";
    if (argc != 1) {
        chprintf(chp, usage);
        return;
    }
    int64_t freq = strtoll(argv[0], NULL, 10);

    if (freq <= 0) {
        chprintf(chp, usage);
        return;
    }
    if (!EventDispatcher::has_handler(Message::ID::FreqChangeCommand)) {
        chprintf(chp, "error, the open app takes no frequency\r\n");
        return;
    }
    // radio::set_tuning_frequency(freq); // sadly this doesn't update any widget, just change the frequency.
    FreqChangeCommandMessage message{freq};
    EventDispatcher::send_message(message);
    chprintf(chp, "ok\r\n");
}

static void cmd_getres(BaseSequentialStream* chp, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    std::string res = to_string_dec_uint(screen_width) + "x" + to_string_dec_uint(screen_height) + "\r\nok\r\n";
    chprintf(chp, res.c_str());
}

static void cmd_getflash(BaseSequentialStream* chp, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    // FLASH_SIZE_LIMIT_MB may be a float (e.g. 3.5 for HPro), always cast explicitly.
    uint8_t allowrun;
#ifdef PRALINE
    allowrun = 4;  // HackRF Pro
#else
    if (portapack::device_type == portapack::DeviceType::DEV_PORTAPACK) {
        allowrun = 1;  // PortaPack classic
    } else {
        allowrun = FLASH_SIZE_MB;  // PortaRF
    }
#endif
    std::string res = "ALLOWEDFW:" + to_string_dec_uint((uint32_t)FLASH_SIZE_MB) + "\r\nALLOWEDRUNTIME:" + to_string_dec_uint((uint32_t)allowrun) + "\r\nCURRENT:" + to_string_dec_uint((uint32_t)FLASH_SIZE_LIMIT_MB) + "\r\nok\r\n";
    chprintf(chp, res.c_str());
}

static void cmd_getdevtype(BaseSequentialStream* chp, int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    std::string res;
#ifdef PRALINE
    res = "HPRO";
#else
    if (portapack::device_type == portapack::DeviceType::DEV_PORTARF) {
        res = "PORTARF";
    } else {
        res = "PORTAPACK";
    }
#endif
    res += "\r\nok\r\n";
    chprintf(chp, res.c_str());
}

static void cmd_notification(BaseSequentialStream* chp, int argc, char* argv[]) {
    const char* usage = "usage: notif <iconindex> [appname]\r\n";
    if (argc < 1) {
        chprintf(chp, usage);
        return;
    }
    int iconindex = atoi(argv[0]);
    std::string appname = (argc > 1) ? argv[1] : "";
    chprintf(chp, "Send title, and a <CR>\r\n");
    std::string title{};
    uint8_t msg[1]{0};
    do {
        size_t bytes_read = chSequentialStreamRead(chp, &msg[0], 1);
        if (bytes_read != 1)
            break;
        if (msg[0] == '\r')  // end of title
            break;
        if (msg[0] == '\n') continue;
        title += (char)msg[0];
    } while (title.size() < 48);
    std::string message{};
    chprintf(chp, "Send message, and a <CR>\r\n");
    do {
        size_t bytes_read = chSequentialStreamRead(chp, &msg[0], 1);
        if (bytes_read != 1)
            break;
        if (msg[0] == '\r')  // end of message
            break;
        if (msg[0] == '\n') continue;
        message += (char)msg[0];
    } while (message.size() < 298);

    NotificationDataMessage msgn{appname.c_str(), title.c_str(), message.c_str(), (uint8_t)iconindex};
    EventDispatcher::send_message(msgn);

    chprintf(chp, "ok\r\n");
}

static const ShellCommand commands[] = {
    {"reboot", cmd_reboot},
    {"dfu", cmd_dfu},
    {"hackrf", cmd_hackrf},
    {"sd_over_usb", cmd_sd_over_usb},
    {"flash", cmd_flash},
    {"screenshot", cmd_screenshot},
    {"screenframe", cmd_screenframe},
    {"screenframeshort", cmd_screenframeshort},
    {"write_memory", cmd_write_memory},
    {"read_memory", cmd_read_memory},
    {"button", cmd_button},
    {"touch", cmd_touch},
    {"keyboard", cmd_keyboard},
    USB_SERIAL_SHELL_SD_COMMANDS,
    {"rtcget", cmd_rtcget},
    {"rtcset", cmd_rtcset},
    {"cpld_info", cpld_info},
    {"cpld_read", cmd_cpld_read},
    {"cpld_write", cmd_cpld_write},
    {"accessibility_readall", cmd_accessibility_readall},
    {"accessibility_readcurr", cmd_accessibility_readcurr},
    {"applist", cmd_applist},
    {"appstart", cmd_appstart},
    {"gotgps", cmd_gotgps},
    {"gotorientation", cmd_gotorientation},
    {"gotenv", cmd_gotenv},
    {"gotlight", cmd_gotlight},
    {"sysinfo", cmd_sysinfo},
    {"radioinfo", cmd_radioinfo},
    {"pmemreset", cmd_pmemreset},
    {"settingsreset", cmd_settingsreset},
    {"sendpocsag", cmd_sendpocsag},
    {"sendflex", cmd_sendflex},
    {"asyncmsg", cmd_asyncmsg},
    {"txlock", cmd_txlock},
    {"setfreq", cmd_setfreq},
    {"getres", cmd_getres},
    {"getflash", cmd_getflash},
    {"getdevtype", cmd_getdevtype},
    {"notif", cmd_notification},
    {NULL, NULL}};

static const ShellConfig shell_cfg1 = {
    (BaseSequentialStream*)&SUSBD1,
    commands};

static const ShellConfig shell_cfg2 = {
    (BaseSequentialStream*)&I2CD1,
    commands};

void create_shell(EventDispatcher* evtd) {
    _eventDispatcherInstance = evtd;
    shellCreate(&shell_cfg1, SHELL_WA_SIZE, NORMALPRIO + 10);
}

extern "C" void create_shell_i2c(EventDispatcher* evtd) {
    if (shell_i2c_created) return;
    shell_i2c_created = true;
    init_i2c_shell_driver(&I2CD1);
    _eventDispatcherInstance = evtd;
    shellCreate(&shell_cfg2, SHELL_WA_SIZE, NORMALPRIO + 10);
}

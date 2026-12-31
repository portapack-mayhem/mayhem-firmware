/*
 * Copyright (C) 2024 zxkmm
 * Copyright (C) 2024 HTotoo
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

#include "usb_serial_asyncmsg.hpp"
#include "usb_serial.hpp"

// Messages kept for "asyncmsg read", used only by the event loop's thread or while it waits.
static constexpr size_t buffer_size = 1024;
static char* buffer = nullptr;
static size_t buffer_used = 0;
static uint32_t buffer_lost = 0;

static bool is_on() {
    return portapack::async_tx_enabled && portapack::usb_serial.serial_connected();
}

static void send_line(const char* text) {
    if (buffer == nullptr) {
        chprintf((BaseSequentialStream*)&SUSBD1, "%s\r\n", text);
        return;
    }
    const size_t length = strlen(text);
    if (buffer_used + length + 2 > buffer_size) {
        buffer_lost++;
        return;
    }
    memcpy(&buffer[buffer_used], text, length);
    memcpy(&buffer[buffer_used + length], "\r\n", 2);
    buffer_used += length + 2;
}

bool UsbSerialAsyncmsg::set_buffered(bool buffered) {
    if (buffered == (buffer != nullptr))
        return true;  // what is in it stays
    if (buffered) {
        buffer = (char*)chHeapAlloc(NULL, buffer_size);  // new would stop the device if there is no room
    } else {
        chHeapFree(buffer);
        buffer = nullptr;
    }
    buffer_used = 0;
    buffer_lost = 0;
    return !buffered || buffer != nullptr;
}

void UsbSerialAsyncmsg::print_buffer(BaseSequentialStream* chp) {
    if (buffer_used > 0)
        chSequentialStreamWrite(chp, (const uint8_t*)buffer, buffer_used);
    if (buffer_lost > 0)
        chprintf(chp, "(%d more did not fit)\r\n", buffer_lost);
    buffer_used = 0;
    buffer_lost = 0;
}

/// value
// to_string_bin/ to_string_decimal/ to_string_hex/ to_string_hex_array/ to_string_dec_uint/ to_string_dec_int etc seems usellss so i didn't add them here
// usage:     UsbSerialAsyncmsg::asyncmsg(num);

template <>
void UsbSerialAsyncmsg::asyncmsg<int64_t>(const int64_t& data) {
    if (is_on()) send_line(to_string_dec_int(data).c_str());
}

template <>
void UsbSerialAsyncmsg::asyncmsg<int32_t>(const int32_t& data) {
    if (is_on()) send_line(to_string_dec_int((int64_t)data).c_str());
}

template <>
void UsbSerialAsyncmsg::asyncmsg<int16_t>(const int16_t& data) {
    if (is_on()) send_line(to_string_dec_int((int64_t)data).c_str());
}

template <>
void UsbSerialAsyncmsg::asyncmsg<int8_t>(const int8_t& data) {
    if (is_on()) send_line(to_string_dec_int((int64_t)data).c_str());
}

template <>
void UsbSerialAsyncmsg::asyncmsg<uint8_t>(const uint8_t& data) {
    if (is_on()) send_line(to_string_dec_int((int64_t)data).c_str());
}

template <>
void UsbSerialAsyncmsg::asyncmsg<uint16_t>(const uint16_t& data) {
    if (is_on()) send_line(to_string_dec_int((int64_t)data).c_str());
}

template <>
void UsbSerialAsyncmsg::asyncmsg<uint32_t>(const uint32_t& data) {
    if (is_on()) send_line(to_string_dec_int((int64_t)data).c_str());
}

template <>
void UsbSerialAsyncmsg::asyncmsg<uint64_t>(const uint64_t& data) {
    if (is_on()) send_line(to_string_dec_uint(data).c_str());
}

template <>
void UsbSerialAsyncmsg::asyncmsg<float>(const float& data) {
    if (is_on()) send_line(to_string_decimal(data, 7).c_str());
}

/// fs things

template <>
// usage:     UsbSerialAsyncmsg::asyncmsg(path);
void UsbSerialAsyncmsg::asyncmsg<std::filesystem::path>(const std::filesystem::path& data) {
    if (is_on()) send_line(data.string().c_str());
}

template <>
void UsbSerialAsyncmsg::asyncmsg<std::filesystem::path::string_type>(const std::filesystem::path::string_type& data) {
    if (is_on()) send_line(std::string(data.begin(), data.end()).c_str());
}

/// string

// string obj
template <>
// usage:     UsbSerialAsyncmsg::asyncmsg(str);
void UsbSerialAsyncmsg::asyncmsg<std::string>(const std::string& data) {
    if (is_on()) send_line(data.c_str());
}

// string literal AKA char[]
// usage: UsbSerialAsyncmsg::asyncmsg("abc");
void UsbSerialAsyncmsg::asyncmsg(const char* data) {
    if (is_on()) send_line(data);
}

/// bool
template <>
// usage:     UsbSerialAsyncmsg::asyncmsg(true);
void UsbSerialAsyncmsg::asyncmsg<bool>(const bool& data) {
    if (is_on()) send_line(data ? "true" : "false");
}

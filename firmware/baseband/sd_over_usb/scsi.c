/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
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

#include "scsi.h"
#include "diskio.h"
#include "gpio_lpc.h"
#include "delay.h"
#include <libopencm3/lpc43xx/scu.h>
#include <libopencm3/lpc43xx/rgu.h>
#include <libopencm3/lpc43xx/wwdt.h>
#include "string.h"

/* Maximum number of 512-byte blocks transferred per SD command / USB bulk
 * transfer. The data region of usb_bulk_buffer is 16 KiB (0x0000..0x3FFF),
 * so this must be <= 32. It is split into two equal halves for double
 * buffering. */
#define MAX_BLOCKS_PER_TRANSFER 32
#define HALF_BLOCKS (MAX_BLOCKS_PER_TRANSFER / 2)

volatile bool usb_bulk_block_done = false;
volatile unsigned int usb_bulk_bytes_transferred = 0;

static uint8_t pending_key = SCSI_SENSE_KEY_GOOD;
static uint8_t pending_asc = SCSI_ASENSE_NO_ADDITIONAL_INFORMATION;
static uint32_t cmd_residue = 0;

/* Per-buffer-half completion flags for the asynchronous (double-buffered)
 * bulk transfers. Index 0 = usb_bulk_buffer[0], index 1 = second half. */
volatile bool usb_bulk_block_done_async[2] = {false, false};

static uint32_t usb_bulk_buffer_index(const void* const data) {
    return (data == &usb_bulk_buffer[HALF_BLOCKS * 512]) ? 1 : 0;
}

void usb_bulk_block_cb_async(void* user_data, unsigned int bytes_transferred) {
    const uint32_t idx = (uint32_t)(uintptr_t)user_data;
    usb_bulk_block_done_async[idx] = true;

    (void)bytes_transferred;
}

void usb_bulk_block_cb(void* user_data, unsigned int bytes_transferred) {
    usb_bulk_bytes_transferred = bytes_transferred;
    usb_bulk_block_done = true;

    (void)user_data;
}

void usb_send_bulk(void* const data, const uint32_t maximum_length) {
    usb_bulk_block_done = false;

    usb_transfer_schedule_block(
        &usb_endpoint_bulk_in,
        data,
        maximum_length,
        usb_bulk_block_cb,
        NULL);

    while (!usb_bulk_block_done);
}

unsigned int usb_receive_bulk(void* const data, const uint32_t maximum_length) {
    usb_bulk_block_done = false;
    usb_bulk_bytes_transferred = 0;

    usb_transfer_schedule_block(
        &usb_endpoint_bulk_out,
        data,
        maximum_length,
        usb_bulk_block_cb,
        NULL);

    while (!usb_bulk_block_done);
    return usb_bulk_bytes_transferred;
}

/* Schedule a bulk IN transfer without waiting for it to complete. The caller
 * must later call usb_send_bulk_wait_finish() with the same buffer before
 * reusing it. */
void usb_send_bulk_start(void* const data, const uint32_t maximum_length) {
    const uint32_t idx = usb_bulk_buffer_index(data);
    usb_bulk_block_done_async[idx] = false;

    usb_transfer_schedule_block(
        &usb_endpoint_bulk_in,
        data,
        maximum_length,
        usb_bulk_block_cb_async,
        (void*)(uintptr_t)idx);
}

/* Wait for a bulk IN transfer scheduled by usb_send_bulk_start() to finish. */
void usb_send_bulk_wait_finish(void* const data) {
    const uint32_t idx = usb_bulk_buffer_index(data);
    while (!usb_bulk_block_done_async[idx]);
}

/* Schedule a bulk OUT transfer without waiting for it to complete. The caller
 * must later call usb_receive_bulk_finish() with the same buffer before
 * reading from it. */
void usb_receive_bulk_start(void* const data, const uint32_t maximum_length) {
    const uint32_t idx = usb_bulk_buffer_index(data);
    usb_bulk_block_done_async[idx] = false;

    usb_transfer_schedule_block(
        &usb_endpoint_bulk_out,
        data,
        maximum_length,
        usb_bulk_block_cb_async,
        (void*)(uintptr_t)idx);
}

/* Wait for a bulk OUT transfer scheduled by usb_receive_bulk_start() to
 * finish. */
void usb_receive_bulk_finish(void* const data) {
    const uint32_t idx = usb_bulk_buffer_index(data);
    while (!usb_bulk_block_done_async[idx]);
}

void usb_send_csw(msd_cbw_t* msd_cbw_data, uint8_t status) {
    msd_csw_t csw = {
        .signature = MSD_CSW_SIGNATURE,
        .tag = msd_cbw_data->tag,
        .data_residue = cmd_residue,
        .status = status};

    memcpy(&usb_bulk_buffer[0], &csw, sizeof(msd_csw_t));
    usb_send_bulk(&usb_bulk_buffer[0], sizeof(msd_csw_t));
}

static void __attribute__((noinline)) usb_send_response(const msd_cbw_t* cbw, const void* data, uint32_t len) {
    uint32_t send_len = (cbw->data_len < len) ? cbw->data_len : len;
    if (send_len > 0) {
        memcpy(&usb_bulk_buffer[0], data, send_len);
        usb_send_bulk(&usb_bulk_buffer[0], send_len);
    }
    cmd_residue = cbw->data_len - send_len;
}

/* Complete any remaining host-expected BOT data phase before sending the CSW:
 * zero-pad Bulk-IN (without exposing prior buffer contents) or drain Bulk-OUT. */
static void __attribute__((noinline)) finish_data_phase(uint32_t left, bool is_in) {
    if (left && is_in) {
        memset(usb_bulk_buffer, 0, left < 512 ? left : 512);
    }
    while (left) {
        uint32_t n = left < 512 ? left : 512;
        if (is_in) {
            usb_send_bulk(usb_bulk_buffer, n);
        } else if (usb_receive_bulk(usb_bulk_buffer, n) < n) {
            break;
        }
        left -= n;
    }
}

static void __attribute__((noinline)) reject_command(const msd_cbw_t* cbw, uint8_t key, uint8_t asc) {
    finish_data_phase(cbw->data_len, (cbw->flags & 0x80) != 0);
    cmd_residue = cbw->data_len;
    pending_key = key;
    pending_asc = asc;
}

uint8_t handle_inquiry(msd_cbw_t* msd_cbw_data) {
    scsi_inquiry_response_t ret = {
        0x00,  /* direct access block device     */
        0x80,  /* removable                      */
        0x00,  // 0x04,           /* SPC-2                          */
        0x00,  // 0x02,           /* response data format           */
        0x20,  /* response has 0x20 + 4 bytes    */
        0x00,
        0x00,
        0x00,
        "Mayhem",
        "Portapack MSD",
        {'v', '1', '.', '6'}};

    usb_send_response(msd_cbw_data, &ret, sizeof(ret));

    return 0;
}

uint8_t handle_inquiry_serial_number(msd_cbw_t* msd_cbw_data) {
    scsi_unit_serial_number_inquiry_response_t ret = {
        .peripheral = 0x00,
        .page_code = 0x80,
        .reserved = 0,
        .page_length = 0x08,
        .serialNumber = "Mayhem"};

    usb_send_response(msd_cbw_data, &ret, sizeof(ret));

    return 0;
}

uint8_t read_format_capacities(msd_cbw_t* msd_cbw_data) {
    uint16_t len = (msd_cbw_data->cmd_data[7] << 8) | msd_cbw_data->cmd_data[8];

    if (len != 0) {
        size_t num_blocks = get_capacity();

        scsi_read_format_capacities_response_t ret = {
            .header = {0, 0, 0, 1 * 8 /* num_entries * 8 */},
            .blocknum = {((num_blocks) >> 24) & 0xff, ((num_blocks) >> 16) & 0xff, ((num_blocks) >> 8) & 0xff, num_blocks & 0xff},
            .blocklen = {0b10 /* formated */, 0, (512) >> 8, 0},
        };

        usb_send_response(msd_cbw_data, &ret, sizeof(ret));
    } else if (msd_cbw_data->data_len != 0) {
        finish_data_phase(msd_cbw_data->data_len, (msd_cbw_data->flags & 0x80) != 0);
        cmd_residue = msd_cbw_data->data_len;
    }

    return 0;
}

uint8_t read_capacity10(msd_cbw_t* msd_cbw_data) {
    size_t num_blocks = get_capacity();

    scsi_read_capacity10_response_t ret = {
        .last_block_addr = cpu_to_be32(num_blocks - 1),
        .block_size = cpu_to_be32(512)};

    usb_send_response(msd_cbw_data, &ret, sizeof(ret));

    return 0;
}

uint8_t request_sense(msd_cbw_t* msd_cbw_data) {
    scsi_sense_response_t ret = {
        .byte = {0x70, 0, pending_key, 0,
                 0, 0, 0, sizeof(scsi_sense_response_t) - 8,
                 0, 0, 0, 0,
                 pending_asc, SCSI_ASENSEQ_NO_QUALIFIER, 0, 0,
                 0, 0}};

    pending_key = SCSI_SENSE_KEY_GOOD;
    pending_asc = SCSI_ASENSE_NO_ADDITIONAL_INFORMATION;
    usb_send_response(msd_cbw_data, &ret, sizeof(ret));

    return 0;
}

uint8_t mode_sense6(msd_cbw_t* msd_cbw_data) {
    scsi_mode_sense6_response_t ret = {
        .byte = {
            sizeof(scsi_mode_sense6_response_t) - 1,
            0,
            0,
            0}};

    usb_send_response(msd_cbw_data, &ret, sizeof(ret));

    return 0;
}

uint8_t mode_sense10(msd_cbw_t* msd_cbw_data) {
    scsi_mode_sense10_response_t ret = {
        .byte = {
            cpu_to_be16(sizeof(scsi_mode_sense6_response_t) - 2),
            0,
            0,
            0}};

    usb_send_response(msd_cbw_data, &ret, sizeof(ret));

    return 0;
}

static data_request_t decode_data_request(const uint8_t* cmd) {
    data_request_t req;
    uint32_t lba;
    uint16_t blk;

    memcpy(&lba, &cmd[2], sizeof(lba));
    memcpy(&blk, &cmd[7], sizeof(blk));

    req.first_lba = be32_to_cpu(lba);
    req.blk_cnt = be16_to_cpu(blk);

    return req;
}

uint8_t data_read10(msd_cbw_t* msd_cbw_data) {
    data_request_t req = decode_data_request(msd_cbw_data->cmd_data);

    uint32_t lba = req.first_lba;
    uint32_t remaining = req.blk_cnt;
    uint8_t* buf[2] = {&usb_bulk_buffer[0], &usb_bulk_buffer[HALF_BLOCKS * 512]};
    uint32_t buf_idx = 0;
    uint8_t* in_flight = NULL;
    uint32_t in_flight_bytes = 0;
    uint32_t sent_bytes = 0;

    if (remaining == 0) {
        if (msd_cbw_data->data_len != 0) {
            finish_data_phase(msd_cbw_data->data_len, (msd_cbw_data->flags & 0x80) != 0);
            cmd_residue = msd_cbw_data->data_len;
        }
        return 0;
    }

    /* Read the first chunk and start sending it. */
    uint32_t n = (remaining > HALF_BLOCKS) ? HALF_BLOCKS : remaining;
    if (read_block(lba, buf[0], n)) {
        reject_command(msd_cbw_data, SCSI_SENSE_KEY_MEDIUM_ERROR, SCSI_ASENSE_NO_ADDITIONAL_INFORMATION);
        return 1;
    }
    in_flight_bytes = n * 512;
    usb_send_bulk_start(buf[0], in_flight_bytes);
    in_flight = buf[0];
    lba += n;
    remaining -= n;

    /* While USB sends the previous chunk, read the next one into the other
     * half of the buffer. */
    while (remaining > 0) {
        buf_idx ^= 1;
        n = (remaining > HALF_BLOCKS) ? HALF_BLOCKS : remaining;

        if (read_block(lba, buf[buf_idx], n)) {
            usb_send_bulk_wait_finish(in_flight);
            sent_bytes += in_flight_bytes;
            uint32_t rem = (msd_cbw_data->data_len > sent_bytes) ? (msd_cbw_data->data_len - sent_bytes) : 0;
            finish_data_phase(rem, true);
            cmd_residue = rem;
            pending_key = SCSI_SENSE_KEY_MEDIUM_ERROR;
            pending_asc = SCSI_ASENSE_NO_ADDITIONAL_INFORMATION;
            return 1;
        }

        usb_send_bulk_wait_finish(in_flight);
        sent_bytes += in_flight_bytes;
        in_flight_bytes = n * 512;
        usb_send_bulk_start(buf[buf_idx], in_flight_bytes);
        in_flight = buf[buf_idx];

        lba += n;
        remaining -= n;
    }

    usb_send_bulk_wait_finish(in_flight);
    sent_bytes += in_flight_bytes;
    if (msd_cbw_data->data_len > sent_bytes) {
        cmd_residue = msd_cbw_data->data_len - sent_bytes;
        finish_data_phase(cmd_residue, true);
    }
    return 0;
}

uint8_t data_write10(msd_cbw_t* msd_cbw_data) {
    data_request_t req = decode_data_request(msd_cbw_data->cmd_data);

    uint32_t lba = req.first_lba;
    uint32_t remaining = req.blk_cnt;
    uint8_t* buf[2] = {&usb_bulk_buffer[0], &usb_bulk_buffer[HALF_BLOCKS * 512]};
    uint32_t buf_idx = 0;
    uint8_t* pending_buf = NULL;
    uint32_t pending_lba = 0;
    uint32_t pending_n = 0;
    uint32_t received_bytes = 0;
    uint32_t written_bytes = 0;

    if (remaining == 0) {
        if (msd_cbw_data->data_len != 0) {
            finish_data_phase(msd_cbw_data->data_len, (msd_cbw_data->flags & 0x80) != 0);
            cmd_residue = msd_cbw_data->data_len;
        }
        return 0;
    }

    /* Start receiving the first chunk. */
    uint32_t n = (remaining > HALF_BLOCKS) ? HALF_BLOCKS : remaining;
    usb_receive_bulk_start(buf[0], n * 512);
    pending_buf = buf[0];
    pending_lba = lba;
    pending_n = n;
    lba += n;
    remaining -= n;

    /* While USB receives the next chunk, write the previous one to the SD
     * card. */
    while (remaining > 0) {
        buf_idx ^= 1;
        n = (remaining > HALF_BLOCKS) ? HALF_BLOCKS : remaining;

        usb_receive_bulk_start(buf[buf_idx], n * 512);

        usb_receive_bulk_finish(pending_buf);
        received_bytes += pending_n * 512;
        if (write_block(pending_lba, pending_buf, pending_n)) {
            usb_receive_bulk_finish(buf[buf_idx]);
            received_bytes += n * 512;
            uint32_t to_drain = (msd_cbw_data->data_len > received_bytes) ? (msd_cbw_data->data_len - received_bytes) : 0;
            finish_data_phase(to_drain, false);
            cmd_residue = (msd_cbw_data->data_len > written_bytes) ? (msd_cbw_data->data_len - written_bytes) : 0;
            pending_key = SCSI_SENSE_KEY_MEDIUM_ERROR;
            pending_asc = SCSI_ASENSE_NO_ADDITIONAL_INFORMATION;
            return 1;
        }
        written_bytes += pending_n * 512;

        pending_buf = buf[buf_idx];
        pending_lba = lba;
        pending_n = n;
        lba += n;
        remaining -= n;
    }

    usb_receive_bulk_finish(pending_buf);
    received_bytes += pending_n * 512;
    if (write_block(pending_lba, pending_buf, pending_n)) {
        uint32_t to_drain = (msd_cbw_data->data_len > received_bytes) ? (msd_cbw_data->data_len - received_bytes) : 0;
        finish_data_phase(to_drain, false);
        cmd_residue = (msd_cbw_data->data_len > written_bytes) ? (msd_cbw_data->data_len - written_bytes) : 0;
        pending_key = SCSI_SENSE_KEY_MEDIUM_ERROR;
        pending_asc = SCSI_ASENSE_NO_ADDITIONAL_INFORMATION;
        return 1;
    }
    written_bytes += pending_n * 512;

    if (msd_cbw_data->data_len > received_bytes) {
        finish_data_phase(msd_cbw_data->data_len - received_bytes, false);
        cmd_residue = msd_cbw_data->data_len - written_bytes;
    }
    return 0;
}

void scsi_command(msd_cbw_t* msd_cbw_data) {
    uint8_t status = 1;
    cmd_residue = 0;

    if (msd_cbw_data->cmd_data[0] != SCSI_CMD_REQUEST_SENSE) {
        pending_key = SCSI_SENSE_KEY_GOOD;
        pending_asc = SCSI_ASENSE_NO_ADDITIONAL_INFORMATION;
    }

    switch (msd_cbw_data->cmd_data[0]) {
        case SCSI_CMD_INQUIRY:
            if ((msd_cbw_data->cmd_data[1] & 0b11) == 0b01 && msd_cbw_data->cmd_data[2] == 0x80) {
                status = handle_inquiry_serial_number(msd_cbw_data);
            } else if ((msd_cbw_data->cmd_data[1] & 0b11) || msd_cbw_data->cmd_data[2] != 0) {
                reject_command(msd_cbw_data, SCSI_SENSE_KEY_ILLEGAL_REQUEST, SCSI_ASENSE_INVALID_FIELD_IN_CDB);
                status = 1;
            } else {
                status = handle_inquiry(msd_cbw_data);
            }

            break;

        case SCSI_CMD_REQUEST_SENSE:
            status = request_sense(msd_cbw_data);
            break;

        case SCSI_CMD_READ_CAPACITY_10:
            status = read_capacity10(msd_cbw_data);
            break;

        case SCSI_CMD_READ_10:
            status = data_read10(msd_cbw_data);
            break;

        case SCSI_CMD_WRITE_10:
            status = data_write10(msd_cbw_data);
            break;

        case SCSI_CMD_TEST_UNIT_READY:
            status = 0;
            break;

        case SCSI_CMD_PREVENT_ALLOW_MEDIUM_REMOVAL:
            status = 0;
            break;

        case SCSI_CMD_MODE_SENSE_6:
            status = mode_sense6(msd_cbw_data);
            break;

        case SCSI_CMD_MODE_SENSE_10:
            status = mode_sense10(msd_cbw_data);
            break;

        case SCSI_CMD_READ_FORMAT_CAPACITIES:
            status = read_format_capacities(msd_cbw_data);
            break;

        case SCSI_CMD_VERIFY_10:
            if ((msd_cbw_data->cmd_data[1] & 0x06) || msd_cbw_data->data_len != 0) {
                reject_command(msd_cbw_data, SCSI_SENSE_KEY_ILLEGAL_REQUEST, SCSI_ASENSE_INVALID_FIELD_IN_CDB);
                status = 1;
            } else {
                status = 0;
            }
            break;

        case SCSI_CMD_START_STOP_UNIT:
            SCU_SFSP2_8 = (SCU_SFSP2_8 & ~(7)) | 4;
            struct gpio dfu = GPIO(5, 7);
            gpio_output(&dfu);
            gpio_clear(&dfu);

            delay_ms(50);

            RESET_CTRL0 = (1 << 0);
            break;

        default:
            reject_command(msd_cbw_data, SCSI_SENSE_KEY_ILLEGAL_REQUEST, SCSI_ASENSE_INVALID_COMMAND);
            status = 1;
            break;
    }

    usb_send_csw(msd_cbw_data, status);
}

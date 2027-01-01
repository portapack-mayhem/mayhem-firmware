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

#include "usb_serial_host_to_device.hpp"
#include "event_m0.hpp"
#include "usb_serial_device_to_host.h"

extern "C" {
#include <common/usb.h>
#include <hackrf_usb/usb_device.h>
#include <hackrf_usb/usb_endpoint.h>
}

static Thread* thread_usb_event = NULL;
usb_serial_input_handler_t usb_serial_active_input_handler = nullptr;

struct usb_bulk_buffer_t {
    uint8_t data[USB_BULK_OUT_TRANSFER_SIZE];
    volatile size_t length;
    volatile bool completed;
};

// Ring of buffers, only touched by the event thread. The ISR just sets length/completed.
static usb_bulk_buffer_t bulk_buffers[USB_BULK_OUT_BUFFER_COUNT];
static size_t bulk_head = 0;
static size_t bulk_count = 0;
static volatile bool bulk_reset_pending = false;

void serial_bulk_transfer_complete(void* user_data, unsigned int bytes_transferred) {
    usb_bulk_buffer_t* transfer_data = (usb_bulk_buffer_t*)user_data;

    transfer_data->length = bytes_transferred;
    transfer_data->completed = true;
}

void init_host_to_device() {
    thread_usb_event = chThdSelf();
}

// Called from the USB ISR, so the actual reset is deferred to the event thread.
void reset_transfer_queues() {
    bulk_reset_pending = true;
}

static void handle_pending_reset() {
    if (!bulk_reset_pending)
        return;

    bulk_reset_pending = false;
    usb_endpoint_flush(&usb_endpoint_bulk_out);
    bulk_head = 0;
    bulk_count = 0;
}

void schedule_host_to_device_transfer() {
    // One packet per transfer. A longer one would stall after a full packet if the host sends no ZLP.
    const uint32_t transfer_size = (usb_speed(&usb_device) == USB_SPEED_HIGH) ? USB_BULK_OUT_TRANSFER_SIZE : USB_BULK_BUFFER_SIZE;

    while (bulk_count < USB_BULK_OUT_BUFFER_COUNT) {
        usb_bulk_buffer_t* transfer_data = &bulk_buffers[(bulk_head + bulk_count) % USB_BULK_OUT_BUFFER_COUNT];
        transfer_data->length = 0;
        transfer_data->completed = false;

        int ret = usb_transfer_schedule(
            &usb_endpoint_bulk_out,
            transfer_data->data,
            transfer_size,
            serial_bulk_transfer_complete,
            transfer_data);

        if (ret == -1)
            return;

        bulk_count++;
    }
}

void complete_host_to_device_transfer() {
    handle_pending_reset();

    while (bulk_count > 0) {
        usb_bulk_buffer_t* transfer_data = &bulk_buffers[bulk_head];

        if (!transfer_data->completed)
            return;

        chSysLock();
        if (usb_serial_active_input_handler) {
            // An input handler is active: route raw bytes directly to it
            chSysUnlock();
            usb_serial_active_input_handler(transfer_data->data, transfer_data->length);
        } else {
            // Normal operation: feed bytes into the shell iqueue
            for (unsigned int i = 0; i < transfer_data->length; i++) {
                msg_t ret;
                do {
                    ret = chIQPutI(&SUSBD1.iqueue, transfer_data->data[i]);

                    if (ret == Q_FULL) {
                        chSchRescheduleS();
                        if (chIQIsFullI(&SUSBD1.iqueue)) {
                            chSysUnlock();
                            chThdSleepMilliseconds(1);  // shell thread is busy, wait before retrying
                            chSysLock();
                        }
                    }

                } while (ret == Q_FULL);
            }
            chSysUnlock();
        }

        bulk_head = (bulk_head + 1) % USB_BULK_OUT_BUFFER_COUNT;
        bulk_count--;
    }
}

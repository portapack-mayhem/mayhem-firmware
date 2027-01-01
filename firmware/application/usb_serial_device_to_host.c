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

#include "usb_serial_device_to_host.h"

#include "usb_serial_endpoints.h"

#pragma GCC diagnostic push
// external code, so ignore warnings
#pragma GCC diagnostic ignored "-Wstrict-prototypes"

#include <common/usb.h>
#include <common/usb_request.h>
#include <common/usb_standard_request.h>
#include <hackrf_usb/usb_device.h>
#include <hackrf_usb/usb_endpoint.h>

#pragma GCC diagnostic pop

#include <usb_request.h>
#include <string.h>

SerialUSBDriver SUSBD1;

/* Static because USB0 DMA reads it after usb_transfer_schedule() returns. */
static uint8_t tx_buff[USBSERIAL_BUFFERS_SIZE];
static volatile bool tx_busy = false;
static Thread* tx_waiter = NULL;

static void tx_transfer_complete(void* user_data, unsigned int bytes_transferred);

static void tx_wake_waiter_i(msg_t msg) {
    if (tx_waiter != NULL) {
        Thread* tp = tx_waiter;
        tx_waiter = NULL;
        tp->p_u.rdymsg = msg;
        chSchReadyI(tp);
    }
}

/* Moves queued bytes to tx_buff and claims it. Call locked, returns the byte count. */
static int tx_fill_i(void) {
    int n = 0;
    while (n < USBSERIAL_BUFFERS_SIZE && !chOQIsEmptyI(&SUSBD1.oqueue))
        tx_buff[n++] = chOQGetI(&SUSBD1.oqueue);
    tx_busy = n > 0;
    return n;
}

/* Call unlocked, as usb_transfer_schedule() enables interrupts. */
static void tx_send(int n) {
    if (n > 0 && usb_transfer_schedule(&usb_endpoint_bulk_in, tx_buff, n, tx_transfer_complete, NULL) == -1)
        tx_busy = false;
}

/* USB ISR: sends whatever was queued during the last transfer. */
static void tx_transfer_complete(void* user_data, unsigned int bytes_transferred) {
    (void)user_data;
    (void)bytes_transferred;

    chSysLockFromIsr();
    int n = tx_fill_i();
    if (n == 0) {
        tx_wake_waiter_i(RDY_OK);
    }
    chSysUnlockFromIsr();
    tx_send(n);
}

/* Called from the USB ISR when the Bulk IN endpoint is flushed/re-initialized
 * and any in-flight transfer is dropped without invoking tx_transfer_complete. */
void usb_serial_tx_reset(void) {
    chSysLockFromIsr();
    tx_busy = false;
    chOQResetI(&SUSBD1.oqueue);  // also releases writers waiting for space
    tx_wake_waiter_i(RDY_RESET);
    chSysUnlockFromIsr();
}

static bool tx_wait_idle_locked(systime_t timeout) {
    while (tx_busy || !chOQIsEmptyI(&SUSBD1.oqueue)) {
        if (!tx_busy) {
            int queued = tx_fill_i();
            if (queued > 0) {
                chSysUnlock();
                tx_send(queued);
                chSysLock();
                continue;
            }
        }
        tx_waiter = currp;
        msg_t msg = chSchGoSleepTimeoutS(THD_STATE_SUSPENDED, timeout);
        if (msg != RDY_OK) {
            if (tx_waiter == currp)
                tx_waiter = NULL;
            return false;
        }
    }
    return true;
}

bool usb_serial_tx_wait(systime_t timeout) {
    chSysLock();
    bool ok = tx_wait_idle_locked(timeout);
    chSysUnlock();
    return ok;
}

bool usb_serial_tx_direct_start(const uint8_t* data, size_t n, systime_t timeout) {
    if (n == 0)
        return true;

    chSysLock();
    if (!tx_wait_idle_locked(timeout)) {
        chSysUnlock();
        return false;
    }
    tx_busy = true;
    chSysUnlock();

    if (usb_transfer_schedule(&usb_endpoint_bulk_in, (void*)data, n, tx_transfer_complete, NULL) == -1) {
        chSysLock();
        tx_busy = false;
        int queued = tx_fill_i();
        chSysUnlock();
        tx_send(queued);
        return false;
    }
    return true;
}

static void onotify(GenericQueue* qp) {
    (void)qp;

    if (tx_busy)
        return;

    int n = tx_fill_i();
    chSysUnlock();
    tx_send(n);
    chSysLock();
}

static size_t write(void* ip, const uint8_t* bp, size_t n) {
    return chOQWriteTimeout(&((SerialUSBDriver*)ip)->oqueue, bp,
                            n, TIME_INFINITE);
}

static size_t read(void* ip, uint8_t* bp, size_t n) {
    return chIQReadTimeout(&((SerialUSBDriver*)ip)->iqueue, bp,
                           n, TIME_INFINITE);
}

static msg_t put(void* ip, uint8_t b) {
    return chOQPutTimeout(&((SerialUSBDriver*)ip)->oqueue, b, TIME_INFINITE);
}

static msg_t get(void* ip) {
    return chIQGetTimeout(&((SerialUSBDriver*)ip)->iqueue, TIME_INFINITE);
}

static msg_t putt(void* ip, uint8_t b, systime_t timeout) {
    return chOQPutTimeout(&((SerialUSBDriver*)ip)->oqueue, b, timeout);
}

static msg_t gett(void* ip, systime_t timeout) {
    return chIQGetTimeout(&((SerialUSBDriver*)ip)->iqueue, timeout);
}

static size_t writet(void* ip, const uint8_t* bp, size_t n, systime_t time) {
    return chOQWriteTimeout(&((SerialUSBDriver*)ip)->oqueue, bp, n, time);
}

static size_t readt(void* ip, uint8_t* bp, size_t n, systime_t time) {
    return chIQReadTimeout(&((SerialUSBDriver*)ip)->iqueue, bp, n, time);
}

static const struct SerialUSBDriverVMT vmt = {
    write, read, put, get,
    putt, gett, writet, readt};

void init_serial_usb_driver(SerialUSBDriver* sdp) {
    sdp->vmt = &vmt;
    chIQInit(&sdp->iqueue, sdp->ib, sizeof(sdp->ib), NULL, sdp);
    chOQInit(&sdp->oqueue, sdp->ob, sizeof(sdp->ob), onotify, sdp);
}

// queue handler from ch
static msg_t qwait(GenericQueue* qp, systime_t time) {
    if (TIME_IMMEDIATE == time)
        return Q_TIMEOUT;
    currp->p_u.wtobjp = qp;
    queue_insert(currp, &qp->q_waiting);
    return chSchGoSleepTimeoutS(THD_STATE_WTQUEUE, time);
}

// This function fills the output buffer, and sends all data in 1 packet
size_t fillOBuffer(OutputQueue* oqp, const uint8_t* bp, size_t n) {
    return fillOBufferTimeout(oqp, bp, n, TIME_INFINITE);
}

size_t fillOBufferTimeout(OutputQueue* oqp, const uint8_t* bp, size_t n, systime_t time) {
    qnotify_t nfy = oqp->q_notify;
    size_t w = 0;

    chDbgCheck(n > 0, "chOQWriteTimeout");
    chSysLock();
    while (TRUE) {
        while (chOQIsFullI(oqp)) {
            if (qwait((GenericQueue*)oqp, time) != Q_OK) {
                chSysUnlock();
                return w;
            }
        }
        while (!chOQIsFullI(oqp) && n > 0) {
            oqp->q_counter--;
            *oqp->q_wrptr++ = *bp++;
            if (oqp->q_wrptr >= oqp->q_top)
                oqp->q_wrptr = oqp->q_buffer;
            w++;
            --n;
        }
        if (nfy) nfy(oqp);

        chSysUnlock(); /* Gives a preemption chance in a controlled point.*/
        if (n == 0) return w;
        chSysLock();
    }
}

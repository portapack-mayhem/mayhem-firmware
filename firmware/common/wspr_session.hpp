/*
 * Copyright (C) 2026 Ivan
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

/* WSPR RX capture-session boundary.
 *
 * The M4 producer and the M0 UI do not share a lock. These two small state
 * objects are the whole handshake:
 *
 *  Session (M4): the event thread only RECORDS a request; the capture thread
 *  (the sole producer of the ring) performs take_reset() at the top of a
 *  buffer, resets the ring/filters, then commit_reset() publishes the new
 *  generation and the acknowledged request id. This keeps the matrix reset on
 *  the same thread as feed_sample() and makes stale decode results detectable
 *  by a plain generation comparison.
 *
 *  UiGate (M0): the UI stops accepting packets the moment it requests a
 *  restart and accepts them again only for the status whose restart_ack
 *  exactly matches its request id. Reports already queued from the previous
 *  session are therefore discarded deterministically, without depending on
 *  queue ordering. Once accepted, packets must also match the accepted
 *  generation (defence in depth against an M4-side publish bug).
 *
 * Both objects are header-only and free of ChibiOS: this header is also
 * compiled for the M0 (ui_wspr_rx.hpp) and by the host tests, which drive the
 * exact production logic through controlled interleavings. The one critical
 * section the handshake needs, around the two-word (generation, ack) pair, is
 * supplied by the M4 owner of Session (WSPRRxProcessor); see snapshot(). */
#ifndef __WSPR_SESSION_H__
#define __WSPR_SESSION_H__

#include <stdint.h>

#include <atomic>

namespace wspr {
namespace session {

/* M4 producer-side request/ack/generation state.
 *
 * Callers: ChibiOS threads on one core, never an ISR (the DMA completion IRQ
 * and the M0 event IRQ only wake their threads).
 *   event thread    NORMALPRIO       request()
 *   capture thread  NORMALPRIO + 20  take_reset(), commit_reset()
 *   decode thread   NORMALPRIO - 10  snapshot(), generation() */
class Session {
   public:
    /* A consistent (generation, ack) pair: the generation a reset produced
     * and the request id it acknowledged. */
    struct Snapshot {
        uint32_t generation;
        uint16_t ack;
    };

    /* Event thread: post a restart request. A request the capture thread has
     * not claimed yet is replaced, so the capture thread acknowledges the id
     * that was pending at the buffer boundary. Any 16-bit id is valid: the
     * pending state is a separate bit, not a reserved id. */
    void request(const uint16_t id) {
        request_.store(kPending | static_cast<uint32_t>(id), std::memory_order_relaxed);
    }

    /* Capture thread, at a buffer boundary: claim the pending request, if any
     * (false when there is none). Flag and id are claimed with ONE exchange:
     * a request posted meanwhile is left pending for the next buffer, never
     * taken together with the one just claimed. The reset work follows, then
     * commit_reset(). */
    bool take_reset(uint16_t& id) {
        const uint32_t word = request_.exchange(0, std::memory_order_relaxed);
        if ((word & kPending) == 0) return false;
        id = static_cast<uint16_t>(word & kIdMask);
        return true;
    }

    /* Capture thread, after the in-place reset has completed: publish the new
     * generation and the acknowledged request id. Returns the new generation.
     * The two stores are not atomic as a pair: call this, like snapshot(),
     * with the scheduler locked out (thread context, WSPRRxProcessor). */
    uint32_t commit_reset(const uint16_t id) {
        const uint32_t next = generation_.load(std::memory_order_relaxed) + 1u;
        // Release: the ring reset precedes this store, so the lock-free
        // generation() readers see the cleared ring with the new generation.
        generation_.store(next, std::memory_order_release);
        ack_id_.store(id, std::memory_order_relaxed);
        return next;
    }

    /* Decode thread: a consistent (generation, ack) pair. An OLD generation
     * must never be published together with a NEWER ack id: the UI would take
     * that as a stale-session status acknowledging its restart. Two words,
     * copied with the scheduler locked out: bounded on both sides, no retry
     * loop. */
    Snapshot snapshot() const {
        return Snapshot{generation_.load(std::memory_order_relaxed),
                        ack_id_.load(std::memory_order_relaxed)};
    }

    /* Decode thread: one word, consistent by itself, no critical section. */
    uint32_t generation() const {
        return generation_.load(std::memory_order_acquire);
    }

   private:
    /* Pending restart request: bit 16 is the flag, bits 15:0 the request id.
     * Nothing else travels with a request, so plain atomic access suffices. */
    static constexpr uint32_t kPending = 1u << 16;
    static constexpr uint32_t kIdMask = 0xFFFFu;

    std::atomic<uint32_t> request_{0};
    /* generation_ alone is also read lock-free; the pair as a whole only
     * through commit_reset() and snapshot(). */
    std::atomic<uint32_t> generation_{0};
    std::atomic<uint16_t> ack_id_{0xFFFF};  // no restart acknowledged yet
};

/* M0 UI-side acceptance gate. Not atomic: only the UI thread uses it, driven by
 * messages delivered on that thread. */
class UiGate {
   public:
    /* A restart was requested with this id: stop accepting reports now. The
     * session observed at request time is remembered so a reused request id
     * can never be satisfied by a status from that SAME session. */
    void request(const uint16_t expected_ack) {
        expected_ack_ = expected_ack;
        session_at_request_ = session_id_;
        session_known_at_request_ = session_known_;
        pending_ = true;
        accepting_ = false;
    }

    /* Feed one WSPRRxStatusMessage. Returns true only when this status
     * acknowledged the outstanding request AND reports a generation different
     * from the one seen when the request was made. 0xFFFF is also the ack of
     * every launch-session status, so that id is told apart by the generation
     * check alone.
     *
     * Statuses arrive in push order (the decode thread is their only producer,
     * MessageQueue appends under one write mutex and drops instead of
     * reordering, the UI thread is the only consumer), so a gate that is not
     * pending simply follows their generations: they never go backwards. */
    bool on_status(const uint32_t session_id, const uint16_t restart_ack) {
        if (pending_) {
            if (restart_ack != expected_ack_) return false;
            if (session_known_at_request_ && session_id == session_at_request_)
                return false;
            pending_ = false;
            accepting_ = true;
            session_id_ = session_id;
            session_known_ = true;
            return true;
        }
        session_id_ = session_id;
        session_known_ = true;
        accepting_ = true;
        return false;
    }

    /* Is a packet from this generation allowed through? Reports from a session
     * whose ACK has not arrived are dropped, and after acceptance a report from
     * any other generation is dropped too. */
    bool packet_allowed(const uint32_t session_id) const {
        if (!accepting_) return false;
        if (session_known_ && session_id != session_id_) return false;
        return true;
    }

    bool pending() const { return pending_; }

   private:
    uint16_t expected_ack_{0};
    bool pending_{false};
    /* Closed until the first status: a packet already queued from a previous
     * app instance must not be accepted under an unknown generation. The M4
     * queues a status before any possible report, so this costs nothing. */
    bool accepting_{false};
    bool session_known_{false};
    uint32_t session_id_{0};
    bool session_known_at_request_{false};
    uint32_t session_at_request_{0};
};

}  // namespace session
}  // namespace wspr

#endif  // __WSPR_SESSION_H__

/*
 * Copyright (C) 2026 PortaPack Mayhem Contributors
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

#include "standalone_baseband.hpp"

#include "ch.h"
#include "hal.h"

#include "baseband_sgpio.hpp"
#include "gpdma.hpp"
#include "i2s.hpp"
#include "lpc43xx_cpp.hpp"
#include "portapack_dma.hpp"
#include "thread_wait.hpp"

#include <array>
#include <cstring>

using namespace lpc43xx;

namespace {

constexpr eventmask_t EVT_HOST_SIGNAL = EVENT_MASK(0);

Thread* main_event_thread = nullptr;

// GPDMA SGPIO ring buffer (4 x 2048 complex int8 samples = 16 KiB)
constexpr size_t kBufferSamples = 8192;
constexpr size_t kTransfersPerBuffer = 4;
constexpr size_t kTransferSamples = kBufferSamples / kTransfersPerBuffer;
constexpr size_t kTransferBytes = kTransferSamples * sizeof(baseband::sample_t);
constexpr size_t kTransfersMask = kTransfersPerBuffer - 1;

constexpr uint32_t kGpdmaMasterSgpio = 0;
constexpr uint32_t kGpdmaMasterMemory = 1;
constexpr uint32_t kGpdmaMasterLliFetch = 0;

std::array<gpdma::channel::LLI, kTransfersPerBuffer> dma_lli_loop{};
constexpr auto& sgpio_dma_channel = gpdma::channels[portapack::sgpio_gpdma_channel_number];
Thread* volatile dma_wait_thread = nullptr;

volatile uint32_t dma_transferred = 0;
volatile uint32_t dma_handled = 0;
volatile uint32_t current_sampling_rate = 0;

baseband::SGPIO baseband_sgpio{};
baseband::sample_t sgpio_sample_buffer[kBufferSamples];

WORKING_AREA(standalone_bb_thread_wa, 3072);

struct StreamingContext {
    standalone_bb::Processor* processor;
    baseband::Direction direction;
};

constexpr gpdma::channel::LLIPointer make_lli_pointer(const void* lli) {
    return {
        .lm = kGpdmaMasterLliFetch,
        .r = 0,
        .lli = reinterpret_cast<uint32_t>(lli),
    };
}

constexpr gpdma::channel::Control make_dma_control(const baseband::Direction direction, const size_t buffer_words) {
    return {
        .transfersize = buffer_words,
        .sbsize = 0,
        .dbsize = 0,
        .swidth = 2,
        .dwidth = 2,
        .s = (direction == baseband::Direction::Transmit) ? kGpdmaMasterMemory : kGpdmaMasterSgpio,
        .d = (direction == baseband::Direction::Transmit) ? kGpdmaMasterSgpio : kGpdmaMasterMemory,
        .si = (direction == baseband::Direction::Transmit) ? 1U : 0U,
        .di = (direction == baseband::Direction::Transmit) ? 0U : 1U,
        .prot1 = 0,
        .prot2 = 0,
        .prot3 = 0,
        .i = 1,
    };
}

constexpr gpdma::channel::Config make_dma_config(const baseband::Direction direction) {
    return {
        .e = 0,
        .srcperipheral = 0,
        .destperipheral = 0,
        .flowcntrl = (direction == baseband::Direction::Transmit)
                         ? gpdma::FlowControl::MemoryToPeripheral_DMAControl
                         : gpdma::FlowControl::PeripheralToMemory_DMAControl,
        .ie = 1,
        .itc = 1,
        .l = 0,
        .a = 0,
        .h = 0,
    };
}

void dma_wake_i(const msg_t value) {
    Thread* thd = dma_wait_thread;
    if (thd) {
        thd->p_u.rdymsg = value;
        chSchReadyI(thd);
        dma_wait_thread = nullptr;
    }
}

void dma_transfer_complete() {
    const auto next_lli_index = sgpio_dma_channel.next_lli() - &dma_lli_loop[0];
    dma_transferred++;
    dma_wake_i(static_cast<msg_t>(next_lli_index));
}

void dma_transfer_error() {
    dma_wake_i(-1);
    sgpio_dma_channel.disable();
}

void dma_configure(baseband::sample_t* const buffer_base, const baseband::Direction direction) {
    const auto peripheral = reinterpret_cast<uint32_t>(&LPC_SGPIO->REG_SS[0]);
    const auto control_value = make_dma_control(direction, gpdma::buffer_words(kTransferBytes, 4));
    for (size_t i = 0; i < dma_lli_loop.size(); ++i) {
        const auto memory = reinterpret_cast<uint32_t>(&buffer_base[i * kTransferSamples]);
        dma_lli_loop[i].srcaddr = (direction == baseband::Direction::Transmit) ? memory : peripheral;
        dma_lli_loop[i].destaddr = (direction == baseband::Direction::Transmit) ? peripheral : memory;
        dma_lli_loop[i].lli = make_lli_pointer(&dma_lli_loop[(i + 1) % dma_lli_loop.size()]);
        dma_lli_loop[i].control = control_value;
    }
}

baseband::buffer_t dma_wait_for_buffer() {
    chSysLock();
    if (chThdShouldTerminate()) {
        chSysUnlock();
        return {};
    }
    dma_wait_thread = chThdSelf();
    chSchGoSleepS(THD_STATE_SUSPENDED);
    const msg_t next_index = chThdSelf()->p_u.rdymsg;
    chSysUnlock();

    dma_handled++;
    if (next_index >= 0) {
        const size_t free_index = (static_cast<size_t>(next_index) + kTransfersPerBuffer - 2U) & kTransfersMask;
        const auto src = dma_lli_loop[free_index].srcaddr;
        const auto dst = dma_lli_loop[free_index].destaddr;
        const auto p = (src == reinterpret_cast<uint32_t>(&LPC_SGPIO->REG_SS[0])) ? dst : src;
        return {reinterpret_cast<baseband::sample_t*>(p), kTransferSamples};
    }
    return {};
}

msg_t streaming_thread_fn(void* arg) {
    auto* ctx = reinterpret_cast<StreamingContext*>(arg);

    dma_transferred = 0;
    dma_handled = 0;

    baseband_sgpio.init();
    sgpio_dma_channel.set_handlers(dma_transfer_complete, dma_transfer_error);
    dma_configure(sgpio_sample_buffer, ctx->direction);
    baseband_sgpio.configure(ctx->direction);
    sgpio_dma_channel.configure(dma_lli_loop[0], make_dma_config(ctx->direction));
    sgpio_dma_channel.enable();
    baseband_sgpio.streaming_enable();

    while (!chThdShouldTerminate()) {
        const auto buf = dma_wait_for_buffer();
        if (buf && ctx->processor) {
            buffer_c8_t c8_buf{buf.p, buf.count, current_sampling_rate};
            ctx->processor->execute(c8_buf);
        }
    }

    i2s::i2s0::tx_mute();
    sgpio_dma_channel.disable();
    baseband_sgpio.streaming_disable();
    return 0;
}

void write_panic(const char* msg) {
    auto* b = standalone_bb::bridge();
    if (!b) {
        return;
    }
    if (!msg) {
        msg = "M4 Fault";
    }
    size_t i = 0;
    while (i + 1 < sizeof(b->panic_msg) && msg[i] != '\0') {
        b->panic_msg[i] = msg[i];
        ++i;
    }
    b->panic_msg[i] = '\0';
    b->status = STANDALONE_BB_FAULT;
    __DMB();
    creg::m4txevent::assert_event();
}

void halt_core() {
    port_disable();
    while (true) {
        port_wait_for_interrupt();
    }
}

}  // namespace

namespace standalone_bb {

standalone_baseband_bridge_t* bridge() {
    auto* ptr = *reinterpret_cast<standalone_baseband_bridge_t* const*>(
        STANDALONE_BASEBAND_BRIDGE_VECTOR_OFFSET);
    if (!ptr || ptr->magic != STANDALONE_BASEBAND_MAGIC) {
        return nullptr;
    }
    return ptr;
}

void signal_host() {
    __DMB();
    creg::m4txevent::assert_event();
}

bool should_stop() {
    auto* b = bridge();
    return !b || (b->shutdown_requested != 0);
}

void set_sampling_rate(uint32_t sampling_rate) {
    current_sampling_rate = sampling_rate;
}

uint32_t missed_buffers() {
    return dma_transferred - dma_handled;
}

void run(
    Processor& processor,
    baseband::Direction direction,
    uint32_t sampling_rate,
    bool enable_sgpio_dma) {
    auto* b = bridge();
    if (!b) {
        halt_core();
    }

    main_event_thread = chThdSelf();
    current_sampling_rate = sampling_rate;

    StreamingContext stream_ctx{&processor, direction};
    Thread* stream_thread = nullptr;
    if (enable_sgpio_dma) {
        stream_thread = chThdCreateStatic(
            standalone_bb_thread_wa,
            sizeof(standalone_bb_thread_wa),
            NORMALPRIO + 20,
            streaming_thread_fn,
            &stream_ctx);
    }

    creg::m0apptxevent::clear();
    creg::m0apptxevent::enable();

    b->status = STANDALONE_BB_READY;
    __DMB();

    while (b->shutdown_requested == 0) {
        const eventmask_t evts = chEvtWaitAny(ALL_EVENTS);
        if (b->shutdown_requested != 0) {
            break;
        }
        if (evts & EVT_HOST_SIGNAL) {
            __DMB();
            processor.on_signal();
        }
    }

    creg::m0apptxevent::disable();

    if (stream_thread) {
        chThdTerminate(stream_thread);
        // Wake the streaming thread if no SGPIO DMA IRQ is arriving (e.g. radio disabled).
        chSysLock();
        dma_wake_i(-1);
        chSysUnlock();
        chThdWait(stream_thread);
    }
}

}  // namespace standalone_bb

extern "C" {

CH_IRQ_HANDLER(MAPP_IRQHandler) {
    CH_IRQ_PROLOGUE();

    chSysLockFromIsr();
    if (main_event_thread) {
        chEvtSignalI(main_event_thread, EVT_HOST_SIGNAL);
    }
    chSysUnlockFromIsr();

    creg::m0apptxevent::clear();

    CH_IRQ_EPILOGUE();
}

void __late_init(void) {
    halInit();
    chSysInit();
    nvicEnableVector(DMA_IRQn, CORTEX_PRIORITY_MASK(LPC_DMA_IRQ_PRIORITY));
}

void _default_exit(void) {
    nvicDisableVector(DMA_IRQn);
    chSysDisable();
    systick_stop();

    if (auto* b = standalone_bb::bridge()) {
        b->status = STANDALONE_BB_STOPPED;
        __DMB();
    }

    halt_core();
}

// Satisfies IDLE_LOOP_HOOK in firmware/baseband/chconf.h without shared_memory.
void update_performance_counters(void) {
}

#if CH_DBG_ENABLED
void port_halt(void) {
    port_disable();
    write_panic(dbg_panic_msg ? dbg_panic_msg : "M4 Panic");
    halt_core();
}
#endif

CH_IRQ_HANDLER(MemManageVector) {
    write_panic("MemManage");
    halt_core();
}

CH_IRQ_HANDLER(BusFaultVector) {
    write_panic("BusFault");
    halt_core();
}

CH_IRQ_HANDLER(UsageFaultVector) {
    write_panic("UsageFault");
    halt_core();
}

CH_IRQ_HANDLER(HardFaultVector) {
    write_panic("HardFault");
    halt_core();
}

}  // extern "C"

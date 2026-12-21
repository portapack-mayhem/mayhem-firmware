#include "proc_antplus_rx.hpp"

#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

namespace {

alignas(8) uint8_t antplus_processor_storage[sizeof(AntPlusRxProcessor)];

inline int8_t sq_to_db(uint32_t max_sq) {
    if (max_sq == 0u) {
        return -96;
    }
    const uint32_t msb = 31u - static_cast<uint32_t>(__builtin_clz(max_sq));
    int32_t db = static_cast<int32_t>(msb * 3u) - 90;
    if (db < -96) db = -96;
    if (db > 0) db = 0;
    return static_cast<int8_t>(db);
}

inline uint32_t scan_peak_sq(const buffer_c16_t& buf) {
    uint32_t max_sq = 0u;
    const complex16_t* p = buf.p;
    const complex16_t* const end = p + buf.count;
    while (p < end) {
        const int32_t r = p->real();
        const int32_t q = p->imag();
        const uint32_t sq = static_cast<uint32_t>(r * r + q * q);
        if (sq > max_sq) {
            max_sq = sq;
        }
        p += 16;
    }
    return max_sq;
}

}  // namespace

void* AntPlusRxProcessor::operator new(size_t) {
    return antplus_processor_storage;
}

void AntPlusRxProcessor::operator delete(void*) noexcept {
}

AntPlusRxProcessor::AntPlusRxProcessor() {
    demod.reset();
    demod.set_callback(&AntPlusRxProcessor::on_packet_cb, this);
    baseband_thread.start();
}

void AntPlusRxProcessor::on_packet_cb(const antplus::Packet& pkt, void* ctx) {
    static_cast<AntPlusRxProcessor*>(ctx)->handle_packet(pkt);
}

void AntPlusRxProcessor::handle_packet(const antplus::Packet& pkt) {
    if (!configured) {
        return;
    }
    const AntPlusPacketMessage msg{pkt, tune_gen_};
    shared_memory.application_queue.push(msg);
}

void AntPlusRxProcessor::execute(const buffer_c8_t& buffer) {
    if (!configured) {
        return;
    }

    const auto decim_out = decim_0.execute(buffer, dst_buffer);
    const uint32_t blk_sq = scan_peak_sq(decim_out);
    if (blk_sq > stats_max_sq_) {
        stats_max_sq_ = blk_sq;
    }
    last_db_ = sq_to_db(blk_sq);

    if (++stats_blocks_ >= 195u) {
        const ChannelStatistics stats{static_cast<int32_t>(sq_to_db(stats_max_sq_)), 195u * 1024u};
        const ChannelStatisticsMessage msg{stats};
        shared_memory.application_queue.push(msg);
        stats_max_sq_ = 0u;
        stats_blocks_ = 0u;
    }

    demod.process_block(decim_out.p, decim_out.count, last_db_);
}

void AntPlusRxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::AntPlusRxConfigure) {
        const auto& cfg = *reinterpret_cast<const AntPlusRxConfigureMessage*>(message);
        tune_gen_ = cfg.tune_gen;
        if (cfg.reset_sync || !configured) {
            demod.reset();
            demod.set_callback(&AntPlusRxProcessor::on_packet_cb, this);
            stats_max_sq_ = 0u;
            stats_blocks_ = 0u;
            configured = true;
        }
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<AntPlusRxProcessor>()};
    event_dispatcher.run();
    return 0;
}

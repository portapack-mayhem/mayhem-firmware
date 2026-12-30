#ifndef __PROC_ANTPLUS_RX_HPP__
#define __PROC_ANTPLUS_RX_HPP__

#include <array>
#include <cstddef>
#include <cstdint>

#include "antplus_defs.hpp"
#include "antplus_dsp.hpp"
#include "baseband_processor.hpp"
#include "baseband_thread.hpp"
#include "dsp_decimate.hpp"
#include "message.hpp"

class AntPlusRxProcessor : public BasebandProcessor {
   public:
    AntPlusRxProcessor();

    AntPlusRxProcessor(const AntPlusRxProcessor&) = delete;
    AntPlusRxProcessor& operator=(const AntPlusRxProcessor&) = delete;

    static void* operator new(size_t size);
    static void operator delete(void* ptr) noexcept;

    void execute(const buffer_c8_t& buffer) override;
    void on_message(const Message* const message) override;

   private:
    static constexpr size_t baseband_fs = antplus::kFs;

    static void on_packet_cb(const antplus::Packet& pkt, void* ctx);
    void handle_packet(const antplus::Packet& pkt);

    std::array<complex16_t, 1024> dst{};
    const buffer_c16_t dst_buffer{
        dst.data(),
        dst.size()};

    dsp::decimate::TranslateByFSOver4AndDecimateBy2CIC3 decim_0{};
    antplus::Demodulator demod{};

    uint32_t stats_max_sq_{0u};
    uint32_t stats_blocks_{0u};
    int8_t last_db_{-96};
    uint16_t tune_gen_{0u};
    bool configured{false};

    BasebandThread baseband_thread{
        baseband_fs,
        this,
        baseband::Direction::Receive,
        false};
};

#endif

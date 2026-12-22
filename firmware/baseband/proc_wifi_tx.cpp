#include "proc_wifi_tx.hpp"

#include <cstring>

#include "event_m4.hpp"
#include "portapack_shared_memory.hpp"

namespace {

alignas(8) uint8_t wifi_tx_processor_storage[sizeof(WifiTxProcessor)];

constexpr int8_t kAmp = 100;

constexpr complex8_t kBarkerPos[11] = {
    {kAmp, 0},
    {-kAmp, 0},
    {kAmp, 0},
    {kAmp, 0},
    {-kAmp, 0},
    {kAmp, 0},
    {kAmp, 0},
    {kAmp, 0},
    {-kAmp, 0},
    {-kAmp, 0},
    {-kAmp, 0}};

constexpr complex8_t kBarkerNeg[11] = {
    {-kAmp, 0},
    {kAmp, 0},
    {-kAmp, 0},
    {-kAmp, 0},
    {kAmp, 0},
    {-kAmp, 0},
    {-kAmp, 0},
    {-kAmp, 0},
    {kAmp, 0},
    {kAmp, 0},
    {kAmp, 0}};

constexpr uint8_t kRatesIe[6] = {0x01u, 0x04u, 0x82u, 0x84u, 0x8Bu, 0x96u};
constexpr uint8_t kTimIe[6] = {0x05u, 0x04u, 0x00u, 0x01u, 0x00u, 0x00u};

constexpr uint8_t kWpa1Ie[24] = {
    0xDDu, 0x16u, 0x00u, 0x50u, 0xF2u, 0x01u, 0x01u, 0x00u,
    0x00u, 0x50u, 0xF2u, 0x02u, 0x01u, 0x00u, 0x00u, 0x50u,
    0xF2u, 0x02u, 0x01u, 0x00u, 0x00u, 0x50u, 0xF2u, 0x02u};

constexpr uint8_t kRsnWpa2PskIe[22] = {
    0x30u, 0x14u, 0x01u, 0x00u,
    0x00u, 0x0Fu, 0xACu, 0x04u,
    0x01u, 0x00u, 0x00u, 0x0Fu, 0xACu, 0x04u,
    0x01u, 0x00u, 0x00u, 0x0Fu, 0xACu, 0x02u,
    0x00u, 0x00u};

constexpr uint8_t kRsnWpa2EntIe[22] = {
    0x30u, 0x14u, 0x01u, 0x00u,
    0x00u, 0x0Fu, 0xACu, 0x04u,
    0x01u, 0x00u, 0x00u, 0x0Fu, 0xACu, 0x04u,
    0x01u, 0x00u, 0x00u, 0x0Fu, 0xACu, 0x01u,
    0x00u, 0x00u};

constexpr uint8_t kRsnWpa2Wpa3Ie[26] = {
    0x30u, 0x18u, 0x01u, 0x00u,
    0x00u, 0x0Fu, 0xACu, 0x04u,
    0x01u, 0x00u, 0x00u, 0x0Fu, 0xACu, 0x04u,
    0x02u, 0x00u,
    0x00u, 0x0Fu, 0xACu, 0x02u,
    0x00u, 0x0Fu, 0xACu, 0x08u,
    0x80u, 0x00u};

constexpr uint8_t kRsnWpa3SaeIe[22] = {
    0x30u, 0x14u, 0x01u, 0x00u,
    0x00u, 0x0Fu, 0xACu, 0x04u,
    0x01u, 0x00u, 0x00u, 0x0Fu, 0xACu, 0x04u,
    0x01u, 0x00u, 0x00u, 0x0Fu, 0xACu, 0x08u,
    0xC0u, 0x00u};

inline void write_le16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void write_le32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void write_le64(uint8_t* p, uint64_t v) {
    write_le32(p, static_cast<uint32_t>(v & 0xFFFFFFFFULL));
    write_le32(p + 4u, static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFULL));
}

}  // namespace

void* WifiTxProcessor::operator new(size_t) {
    return wifi_tx_processor_storage;
}

void WifiTxProcessor::operator delete(void*) noexcept {
}

WifiTxProcessor::WifiTxProcessor() {
    baseband_thread.start();
}

uint16_t WifiTxProcessor::compute_plcp_hec(const uint8_t* hdr4) {
    uint16_t crc = 0xFFFFu;
    for (size_t bi = 0u; bi < 4u; ++bi) {
        const uint8_t b = hdr4[bi];
        for (uint8_t k = 0u; k < 8u; ++k) {
            const uint8_t bit = static_cast<uint8_t>((b >> k) & 1u);
            const uint8_t fb = static_cast<uint8_t>(((crc >> 15) & 1u) ^ bit);
            crc = static_cast<uint16_t>((crc << 1) ^ (fb ? 0x1021u : 0u));
        }
    }
    return static_cast<uint16_t>(crc ^ 0xFFFFu);
}

uint32_t WifiTxProcessor::compute_crc32_ieee(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0u; i < len; ++i) {
        crc ^= data[i];
        for (uint8_t b = 0u; b < 8u; ++b) {
            if (crc & 1u) {
                crc = (crc >> 1) ^ 0xEDB88320u;
            } else {
                crc >>= 1;
            }
        }
    }
    return ~crc;
}

size_t WifiTxProcessor::append_security_ies(uint8_t* dst, wifi::Security sec) {
    switch (sec) {
        case wifi::Security::Wpa:
            std::memcpy(dst, kWpa1Ie, sizeof(kWpa1Ie));
            return sizeof(kWpa1Ie);
        case wifi::Security::Wpa2Psk:
            std::memcpy(dst, kRsnWpa2PskIe, sizeof(kRsnWpa2PskIe));
            return sizeof(kRsnWpa2PskIe);
        case wifi::Security::Wpa2Ent:
            std::memcpy(dst, kRsnWpa2EntIe, sizeof(kRsnWpa2EntIe));
            return sizeof(kRsnWpa2EntIe);
        case wifi::Security::WpaWpa2:
            std::memcpy(dst, kRsnWpa2PskIe, sizeof(kRsnWpa2PskIe));
            std::memcpy(dst + sizeof(kRsnWpa2PskIe), kWpa1Ie, sizeof(kWpa1Ie));
            return sizeof(kRsnWpa2PskIe) + sizeof(kWpa1Ie);
        case wifi::Security::Wpa2Wpa3:
            std::memcpy(dst, kRsnWpa2Wpa3Ie, sizeof(kRsnWpa2Wpa3Ie));
            return sizeof(kRsnWpa2Wpa3Ie);
        case wifi::Security::Wpa3Sae:
            std::memcpy(dst, kRsnWpa3SaeIe, sizeof(kRsnWpa3SaeIe));
            return sizeof(kRsnWpa3SaeIe);
        case wifi::Security::Open:
        case wifi::Security::Wep:
        default:
            return 0u;
    }
}

void WifiTxProcessor::prepare_frame() {
    uint8_t psdu[kMaxPsduBytes];
    size_t pos = 0u;

    psdu[0] = 0x80u;
    psdu[1] = 0x00u;
    psdu[2] = 0x00u;
    psdu[3] = 0x00u;
    std::memset(psdu + 4u, 0xFF, 6u);
    std::memcpy(psdu + 10u, cfg_bssid_, 6u);
    std::memcpy(psdu + 16u, cfg_bssid_, 6u);
    write_le16(psdu + 22u, static_cast<uint16_t>((seq_num_ & 0x0FFFu) << 4));
    seq_num_ = static_cast<uint16_t>((seq_num_ + 1u) & 0x0FFFu);

    write_le64(psdu + 24u, tsf_us_);
    tsf_us_ += kBurstPeriodUs;

    write_le16(psdu + 32u, 100u);
    const uint16_t cap = (cfg_security_ == wifi::Security::Open) ? 0x0001u : 0x0011u;
    write_le16(psdu + 34u, cap);
    pos = 36u;

    const uint8_t slen = (cfg_ssid_len_ > 32u) ? 32u : cfg_ssid_len_;
    psdu[pos++] = 0x00u;
    psdu[pos++] = slen;
    if (slen > 0u) {
        std::memcpy(psdu + pos, cfg_ssid_, slen);
        pos += slen;
    }

    std::memcpy(psdu + pos, kRatesIe, sizeof(kRatesIe));
    pos += sizeof(kRatesIe);

    psdu[pos++] = 0x03u;
    psdu[pos++] = 0x01u;
    psdu[pos++] = cfg_channel_;

    std::memcpy(psdu + pos, kTimIe, sizeof(kTimIe));
    pos += sizeof(kTimIe);

    pos += append_security_ies(psdu + pos, cfg_security_);

    const uint32_t fcs = compute_crc32_ieee(psdu, pos);
    write_le32(psdu + pos, fcs);
    pos += 4u;

    uint8_t plcp_hdr[4];
    plcp_hdr[0] = 0x0Au;
    plcp_hdr[1] = 0x00u;
    write_le16(plcp_hdr + 2u, static_cast<uint16_t>(pos * 8u));
    const uint16_t hec = compute_plcp_hec(plcp_hdr);

    const size_t total_bits = 192u + pos * 8u;
    const size_t total_bytes = (total_bits + 7u) >> 3;
    std::memset(phase_bits_, 0, total_bytes);

    uint8_t scram_reg = 0x5Au;
    uint8_t diff_phase = 0u;
    size_t out_idx = 0u;

    auto push_tx_bit = [&](uint8_t in_bit) {
        const uint8_t sbit = static_cast<uint8_t>(in_bit ^ ((scram_reg >> 3) & 1u) ^ ((scram_reg >> 6) & 1u));
        scram_reg = static_cast<uint8_t>(((scram_reg << 1) | sbit) & 0x7Fu);
        diff_phase = static_cast<uint8_t>(diff_phase ^ sbit);
        if (diff_phase != 0u) {
            phase_bits_[out_idx >> 3] = static_cast<uint8_t>(phase_bits_[out_idx >> 3] | (1u << (out_idx & 7u)));
        }
        ++out_idx;
    };

    for (size_t i = 0u; i < 128u; ++i) {
        push_tx_bit(1u);
    }

    const uint16_t sfd = 0xF3A0u;
    for (uint8_t k = 0u; k < 16u; ++k) {
        push_tx_bit(static_cast<uint8_t>((sfd >> k) & 1u));
    }

    for (size_t bi = 0u; bi < 4u; ++bi) {
        const uint8_t b = plcp_hdr[bi];
        for (uint8_t k = 0u; k < 8u; ++k) {
            push_tx_bit(static_cast<uint8_t>((b >> k) & 1u));
        }
    }

    for (int8_t k = 15; k >= 0; --k) {
        push_tx_bit(static_cast<uint8_t>((hec >> k) & 1u));
    }

    for (size_t bi = 0u; bi < pos; ++bi) {
        const uint8_t b = psdu[bi];
        for (uint8_t k = 0u; k < 8u; ++k) {
            push_tx_bit(static_cast<uint8_t>((b >> k) & 1u));
        }
    }

    total_bits_ = out_idx;
    bit_idx_ = 0u;
    chip_idx_ = 0u;
    cur_phase_ = (phase_bits_[0] & 1u);
}

void WifiTxProcessor::execute(const buffer_c8_t& buffer) {
    if (!tx_enabled_) {
        std::memset(static_cast<void*>(buffer.p), 0, buffer.count * sizeof(complex8_t));
        state_ = TxState::Idle;
        return;
    }

    if (state_ == TxState::Idle) {
        cfg_dirty_ = false;
        prepare_frame();
        state_ = TxState::Frame;
    }

    if (state_ == TxState::Gap) {
        std::memset(static_cast<void*>(buffer.p), 0, buffer.count * sizeof(complex8_t));
        if (cfg_dirty_ || gap_left_ <= 1u) {
            cfg_dirty_ = false;
            prepare_frame();
            state_ = TxState::Frame;
        } else {
            --gap_left_;
        }
        return;
    }

    complex8_t* dst = buffer.p;
    size_t i = 0u;
    const size_t n = buffer.count;

    while (i < n && bit_idx_ < total_bits_) {
        const complex8_t* seq = (cur_phase_ != 0u) ? kBarkerNeg : kBarkerPos;
        const size_t rem_chips = 11u - static_cast<size_t>(chip_idx_);
        const size_t rem_buf = n - i;
        const size_t take = (rem_chips < rem_buf) ? rem_chips : rem_buf;
        for (size_t k = 0u; k < take; ++k) {
            dst[i + k] = seq[chip_idx_ + k];
        }
        i += take;
        chip_idx_ = static_cast<uint8_t>(chip_idx_ + take);
        if (chip_idx_ >= 11u) {
            chip_idx_ = 0u;
            ++bit_idx_;
            if (bit_idx_ < total_bits_) {
                cur_phase_ = static_cast<uint8_t>((phase_bits_[bit_idx_ >> 3] >> (bit_idx_ & 7u)) & 1u);
            }
        }
    }

    if (i < n) {
        std::memset(static_cast<void*>(dst + i), 0, (n - i) * sizeof(complex8_t));
    }

    if (bit_idx_ >= total_bits_) {
        ++pkts_sent_;
        if (pkts_sent_ - last_reported_ >= 10u) {
            last_reported_ = pkts_sent_;
            txprogress_msg_.progress = pkts_sent_;
            txprogress_msg_.done = false;
            shared_memory.application_queue.push(txprogress_msg_);
        }
        gap_left_ = kGapBlocks;
        state_ = TxState::Gap;
    }
}

void WifiTxProcessor::on_message(const Message* const message) {
    if (message->id == Message::ID::WifiTxConfigure) {
        const auto& cfg = *reinterpret_cast<const WifiTxConfigureMessage*>(message);
        cfg_ssid_len_ = (cfg.ssid_len > 32u) ? 32u : cfg.ssid_len;
        std::memcpy(cfg_ssid_, cfg.ssid, cfg_ssid_len_);
        cfg_ssid_[cfg_ssid_len_] = '\0';
        std::memcpy(cfg_bssid_, cfg.bssid, 6u);
        cfg_channel_ = (cfg.channel >= 1u && cfg.channel <= 14u) ? cfg.channel : 1u;
        cfg_security_ = cfg.security;
        tx_enabled_ = cfg.tx_enable;
        if (tx_enabled_) {
            cfg_dirty_ = true;
        } else {
            state_ = TxState::Idle;
            gap_left_ = 0u;
        }
    }
}

int main() {
    EventDispatcher event_dispatcher{std::make_unique<WifiTxProcessor>()};
    event_dispatcher.run();
    return 0;
}

#include "wifi_dsp.hpp"

#include <cstring>

namespace wifi {

namespace {

inline uint16_t read_le16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[1]) << 8) | p[0]);
}

inline uint32_t read_le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline uint8_t bits_to_u8(const uint8_t* bits) {
    uint8_t v = 0u;
    for (uint8_t k = 0u; k < 8u; ++k) {
        v = static_cast<uint8_t>(v | (bits[k] << k));
    }
    return v;
}

inline int32_t iabs32(int32_t v) {
    return (v < 0) ? -v : v;
}

inline int8_t barker_pwr_to_db(uint32_t sum8_pwr) {
    if (sum8_pwr == 0u) {
        return -96;
    }
    const uint32_t msb = 31u - static_cast<uint32_t>(__builtin_clz(sum8_pwr));
    int32_t db = static_cast<int32_t>(msb * 3u) - 84;
    if (db < -96) db = -96;
    if (db > 0) db = 0;
    return static_cast<int8_t>(db);
}

void parse_rsn_ie(const uint8_t* body, uint8_t len, bool& has_psk, bool& has_ent, bool& has_sae) {
    if (len < 8u) {
        return;
    }
    size_t off = 6u;
    const uint16_t pair_cnt = read_le16(body + off);
    off += 2u;
    if (pair_cnt > 16u || off + static_cast<size_t>(pair_cnt) * 4u + 2u > len) {
        return;
    }
    off += static_cast<size_t>(pair_cnt) * 4u;
    const uint16_t akm_cnt = read_le16(body + off);
    off += 2u;
    if (akm_cnt > 16u || off + static_cast<size_t>(akm_cnt) * 4u > len) {
        return;
    }
    for (uint16_t i = 0u; i < akm_cnt; ++i) {
        const uint8_t* a = body + off + static_cast<size_t>(i) * 4u;
        if (a[0] == 0x00u && a[1] == 0x0Fu && a[2] == 0xACu) {
            if (a[3] == 8u || a[3] == 18u || a[3] == 24u) {
                has_sae = true;
            } else if (a[3] == 2u || a[3] == 4u || a[3] == 6u) {
                has_psk = true;
            } else if (a[3] == 1u || a[3] == 3u || a[3] == 5u) {
                has_ent = true;
            }
        }
    }
}

}

void BeaconDecoder::barker_corr(
    const complex8_t* p,
    int32_t dc_i,
    int32_t dc_q,
    int32_t& ri,
    int32_t& rq) {
    ri = static_cast<int32_t>(p[0].real()) -
         static_cast<int32_t>(p[1].real()) +
         static_cast<int32_t>(p[2].real()) +
         static_cast<int32_t>(p[3].real()) -
         static_cast<int32_t>(p[4].real()) +
         static_cast<int32_t>(p[5].real()) +
         static_cast<int32_t>(p[6].real()) +
         static_cast<int32_t>(p[7].real()) -
         static_cast<int32_t>(p[8].real()) -
         static_cast<int32_t>(p[9].real()) -
         static_cast<int32_t>(p[10].real()) -
         dc_i;
    rq = static_cast<int32_t>(p[0].imag()) -
         static_cast<int32_t>(p[1].imag()) +
         static_cast<int32_t>(p[2].imag()) +
         static_cast<int32_t>(p[3].imag()) -
         static_cast<int32_t>(p[4].imag()) +
         static_cast<int32_t>(p[5].imag()) +
         static_cast<int32_t>(p[6].imag()) +
         static_cast<int32_t>(p[7].imag()) -
         static_cast<int32_t>(p[8].imag()) -
         static_cast<int32_t>(p[9].imag()) -
         static_cast<int32_t>(p[10].imag()) -
         dc_q;
}

int8_t BeaconDecoder::next_descrambled_bit(DemodState& st) {
    if (st.pos + 12u >= st.count) {
        return -1;
    }

    int32_t ri = 0;
    int32_t rq = 0;

    if (++st.sym_track >= 64u && st.pos >= 1u) {
        st.sym_track = 0u;
        int32_t c_ri = 0;
        int32_t c_rq = 0;
        int32_t l_ri = 0;
        int32_t l_rq = 0;
        int32_t r_ri = 0;
        int32_t r_rq = 0;
        barker_corr(st.buf + st.pos, st.dc_i, st.dc_q, c_ri, c_rq);
        barker_corr(st.buf + st.pos - 1u, st.dc_i, st.dc_q, l_ri, l_rq);
        barker_corr(st.buf + st.pos + 1u, st.dc_i, st.dc_q, r_ri, r_rq);
        const uint32_t cp = static_cast<uint32_t>(c_ri * c_ri + c_rq * c_rq);
        const uint32_t lp = static_cast<uint32_t>(l_ri * l_ri + l_rq * l_rq);
        const uint32_t rp = static_cast<uint32_t>(r_ri * r_ri + r_rq * r_rq);
        const uint32_t thr = cp + (cp >> 2);
        if (lp > thr && lp >= rp) {
            --st.pos;
            ri = l_ri;
            rq = l_rq;
        } else if (rp > thr && rp > lp) {
            ++st.pos;
            ri = r_ri;
            rq = r_rq;
        } else {
            ri = c_ri;
            rq = c_rq;
        }
    } else {
        barker_corr(st.buf + st.pos, st.dc_i, st.dc_q, ri, rq);
    }

    st.pos += 11u;

    const int32_t di = ri * st.prev_ri + rq * st.prev_rq;
    const int32_t dq = rq * st.prev_ri - ri * st.prev_rq;
    st.prev_ri = ri;
    st.prev_rq = rq;

    const int32_t proj = (di >> 6) * st.rot_i + (dq >> 6) * st.rot_q;
    const uint8_t bit = (proj < 0) ? 1u : 0u;

    const int32_t sdi = (bit != 0u) ? -di : di;
    const int32_t sdq = (bit != 0u) ? -dq : dq;
    st.rot_i += ((sdi >> 9) - st.rot_i) >> 4;
    st.rot_q += ((sdq >> 9) - st.rot_q) >> 4;

    const int32_t mag = iabs32(st.rot_i) + iabs32(st.rot_q);
    if (mag > 2048) {
        st.rot_i >>= 1;
        st.rot_q >>= 1;
    } else if (mag > 0 && mag < 256) {
        st.rot_i <<= 1;
        st.rot_q <<= 1;
    }

    const uint8_t out = static_cast<uint8_t>(bit ^ ((st.desc_reg >> 3) & 1u) ^ ((st.desc_reg >> 6) & 1u));
    st.desc_reg = static_cast<uint8_t>(((st.desc_reg << 1) | bit) & 0x7Fu);
    return static_cast<int8_t>(out);
}

bool BeaconDecoder::verify_plcp_hec_48(const uint8_t* bits48) {
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0u; i < 48u; ++i) {
        const uint8_t fb = static_cast<uint8_t>(((crc >> 15) & 1u) ^ bits48[i]);
        crc = static_cast<uint16_t>((crc << 1) ^ (fb ? 0x1021u : 0u));
    }
    return crc == 0x1D0Fu;
}

uint32_t BeaconDecoder::crc32_ieee(const uint8_t* data, size_t len) {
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

bool BeaconDecoder::parse_mac_beacon(
    const uint8_t* mac,
    size_t avail_len,
    size_t expected_len,
    uint8_t rx_channel,
    int8_t rssi_db,
    BeaconPacket& out) {
    if (avail_len < 40u) {
        return false;
    }

    const uint8_t fc0 = mac[0];
    const uint8_t ftype = static_cast<uint8_t>((fc0 >> 2) & 0x03u);
    const uint8_t fsub = static_cast<uint8_t>((fc0 >> 4) & 0x0Fu);
    if (ftype != 0u || (fsub != 8u && fsub != 5u)) {
        return false;
    }

    if (avail_len < expected_len || expected_len < 40u || expected_len > kMaxMacBytes) {
        return false;
    }

    const uint32_t rx_fcs = read_le32(mac + expected_len - 4u);
    if (crc32_ieee(mac, expected_len - 4u) != rx_fcs) {
        return false;
    }

    const size_t ie_end = expected_len - 4u;

    bool all_zero_bssid = true;
    bool all_ff_bssid = true;
    for (size_t i = 0u; i < 6u; ++i) {
        if (mac[16u + i] != 0x00u) all_zero_bssid = false;
        if (mac[16u + i] != 0xFFu) all_ff_bssid = false;
    }
    if (all_zero_bssid || all_ff_bssid) {
        return false;
    }

    out = BeaconPacket{};
    std::memcpy(out.bssid, mac + 16u, 6u);
    out.beacon_int = read_le16(mac + 32u);
    out.cap_info = read_le16(mac + 34u);
    out.ds_channel = rx_channel;
    out.rssi_db = rssi_db;
    out.flags = static_cast<uint8_t>(kFlagFcsOk |
                                     ((fsub == 5u) ? kFlagProbeResp : 0u));

    bool has_rsn = false;
    bool has_wpa1 = false;
    bool rsn_psk = false;
    bool rsn_ent = false;
    bool rsn_sae = false;
    bool got_ssid_tag = false;

    size_t off = 36u;
    while (off + 2u <= ie_end) {
        const uint8_t tag = mac[off];
        const uint8_t tlen = mac[off + 1u];
        off += 2u;
        if (off + tlen > ie_end) {
            break;
        }
        const uint8_t* body = mac + off;

        if (tag == 0u && !got_ssid_tag) {
            got_ssid_tag = true;
            const uint8_t slen = (tlen > 32u) ? 32u : tlen;
            bool non_zero = false;
            for (uint8_t i = 0u; i < slen; ++i) {
                const uint8_t ch = body[i];
                if (ch != 0u) {
                    non_zero = true;
                }
                out.ssid[i] = (ch >= 32u && ch <= 126u) ? static_cast<char>(ch) : '?';
            }
            if (slen == 0u || !non_zero) {
                out.ssid_len = 0u;
                out.ssid[0] = '\0';
                out.flags |= kFlagHidden;
            } else {
                out.ssid_len = slen;
                out.ssid[slen] = '\0';
            }
        } else if (tag == 3u && tlen == 1u && body[0] >= 1u && body[0] <= 14u) {
            out.ds_channel = body[0];
        } else if (tag == 45u) {
            out.flags |= kFlagHt11n;
        } else if (tag == 48u) {
            has_rsn = true;
            parse_rsn_ie(body, tlen, rsn_psk, rsn_ent, rsn_sae);
        } else if (tag == 191u) {
            out.flags |= kFlagVht11ac;
        } else if (tag == 221u && tlen >= 4u) {
            if (body[0] == 0x00u && body[1] == 0x50u && body[2] == 0xF2u) {
                if (body[3] == 0x01u) {
                    has_wpa1 = true;
                } else if (body[3] == 0x04u) {
                    out.flags |= kFlagWps;
                }
            }
        } else if (tag == 255u && tlen >= 1u && body[0] == 35u) {
            out.flags |= kFlagHe11ax;
        }

        off += tlen;
    }

    if (has_rsn) {
        if (rsn_sae && rsn_psk) {
            out.security = Security::Wpa2Wpa3;
        } else if (rsn_sae) {
            out.security = Security::Wpa3Sae;
        } else if (has_wpa1) {
            out.security = Security::WpaWpa2;
        } else if (rsn_ent) {
            out.security = Security::Wpa2Ent;
        } else {
            out.security = Security::Wpa2Psk;
        }
    } else if (has_wpa1) {
        out.security = Security::Wpa;
    } else if ((out.cap_info & 0x0010u) != 0u) {
        out.security = Security::Wep;
    } else {
        out.security = Security::Open;
    }

    return true;
}

uint8_t BeaconDecoder::decode_burst(
    const complex8_t* samples,
    size_t count,
    uint8_t rx_channel,
    BeaconCallback cb,
    void* ctx) {
    if (count < 2600u) {
        return 0u;
    }

    const size_t dc_step = count >> 8;
    int32_t sum_i = 0;
    int32_t sum_q = 0;
    size_t dc_cnt = 0u;
    for (size_t k = 0u; k < count; k += (dc_step > 0u ? dc_step : 1u)) {
        sum_i += samples[k].real();
        sum_q += samples[k].imag();
        ++dc_cnt;
    }
    const int32_t dc_i = (dc_cnt > 0u) ? (sum_i / static_cast<int32_t>(dc_cnt)) : 0;
    const int32_t dc_q = (dc_cnt > 0u) ? (sum_q / static_cast<int32_t>(dc_cnt)) : 0;

    uint8_t found_count = 0u;
    size_t win = 0u;

    while (win + 2200u < count) {
        uint32_t sum_all = 0u;
        uint32_t best_p = 0u;
        size_t best_ph = 0u;

        for (size_t ph = 0u; ph < 11u; ++ph) {
            uint32_t acc = 0u;
            const complex8_t* p = samples + win + ph;
            for (uint8_t m = 0u; m < 8u; ++m) {
                int32_t ri = 0;
                int32_t rq = 0;
                barker_corr(p, dc_i, dc_q, ri, rq);
                acc += static_cast<uint32_t>(ri * ri + rq * rq);
                p += 11;
            }
            sum_all += acc;
            if (acc > best_p) {
                best_p = acc;
                best_ph = ph;
            }
        }

        const uint32_t avg_other = (sum_all - best_p) / 10u;
        if (best_p < 12000u || best_p < avg_other * 3u) {
            win += 352u;
            continue;
        }

        DemodState st{};
        st.buf = samples;
        st.count = count;
        st.pos = win + best_ph;
        st.dc_i = dc_i;
        st.dc_q = dc_q;
        barker_corr(samples + st.pos, dc_i, dc_q, st.prev_ri, st.prev_rq);
        st.pos += 11u;
        st.rot_i = 1024;
        st.rot_q = 0;
        st.desc_reg = 0u;
        st.sym_track = 0u;

        uint16_t sfd_sr = 0u;
        uint16_t ones_cnt = 0u;
        bool found_sfd = false;

        for (uint16_t s = 0u; s < 220u; ++s) {
            const int8_t b = next_descrambled_bit(st);
            if (b < 0) {
                break;
            }
            sfd_sr = static_cast<uint16_t>((sfd_sr >> 1) | (static_cast<uint16_t>(b) << 15));
            if (sfd_sr == 0xF3A0u && ones_cnt >= 16u) {
                found_sfd = true;
                break;
            }
            if (b != 0) {
                ++ones_cnt;
            } else if (ones_cnt < 16u) {
                ones_cnt = 0u;
            }
        }

        if (!found_sfd) {
            win += 352u;
            continue;
        }

        uint8_t hdr_bits[48];
        bool hdr_ok = true;
        for (size_t i = 0u; i < 48u; ++i) {
            const int8_t b = next_descrambled_bit(st);
            if (b < 0) {
                hdr_ok = false;
                break;
            }
            hdr_bits[i] = static_cast<uint8_t>(b);
        }

        if (!hdr_ok || !verify_plcp_hec_48(hdr_bits)) {
            win += 352u;
            continue;
        }

        const uint8_t sig = bits_to_u8(hdr_bits);
        const uint16_t length_us = static_cast<uint16_t>(
            static_cast<uint16_t>(bits_to_u8(hdr_bits + 16u)) |
            (static_cast<uint16_t>(bits_to_u8(hdr_bits + 24u)) << 8));

        if (sig != 0x0Au || (length_us & 7u) != 0u || length_us < 288u || length_us > 4096u) {
            win = st.pos;
            continue;
        }

        const size_t psdu_len = static_cast<size_t>(length_us >> 3);
        const size_t read_lim = (psdu_len > kMaxMacBytes) ? kMaxMacBytes : psdu_len;

        uint8_t mac[kMaxMacBytes];
        size_t avail = 0u;
        for (size_t bi = 0u; bi < read_lim; ++bi) {
            uint8_t val = 0u;
            bool byte_ok = true;
            for (uint8_t k = 0u; k < 8u; ++k) {
                const int8_t b = next_descrambled_bit(st);
                if (b < 0) {
                    byte_ok = false;
                    break;
                }
                val = static_cast<uint8_t>(val | (static_cast<uint8_t>(b) << k));
            }
            if (!byte_ok) {
                break;
            }
            mac[avail++] = val;
        }

        BeaconPacket pkt{};
        const int8_t rssi_db = barker_pwr_to_db(best_p);
        if (parse_mac_beacon(mac, avail, psdu_len, rx_channel, rssi_db, pkt)) {
            ++found_count;
            if (cb != nullptr) {
                cb(pkt, ctx);
            }
        }

        win = st.pos;
    }

    return found_count;
}

}

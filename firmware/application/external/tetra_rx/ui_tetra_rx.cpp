#include "ui_tetra_rx.hpp"

#include <cstring>

#include "baseband_api.hpp"
#include "lpc43xx_cpp.hpp"
#include "portapack.hpp"
#include "portapack_persistent_memory.hpp"
#include "portapack_shared_memory.hpp"
#include "tetra_crc.hpp"
#include "tetra_descrambler.hpp"
#include "tetra_interleave.hpp"
#include "tetra_rcpc.hpp"
#include "tetra_viterbi.hpp"

using namespace portapack;
using namespace ui;

namespace ui::external_app::tetra_rx {

namespace {

struct TetraBandSpec {
    const char* name;
    uint32_t dl_min_hz;
    uint32_t dl_max_hz;
    int32_t duplex_hz;
};

constexpr size_t kBandCount = 5u;

constexpr TetraBandSpec kBands[kBandCount] = {
    {"E390", 390000000u, 395000000u, -10000000},
    {"E395", 395000000u, 400000000u, -10000000},
    {"C420", 420000000u, 430000000u, -10000000},
    {"C460", 460000000u, 470000000u, -10000000},
    {"T850", 851000000u, 870000000u, -45000000},
};

TetraBand concrete_band(TetraBand b) {
    return (b == TetraBand::ALL) ? TetraBand::E390 : b;
}

const TetraBandSpec* band_spec(TetraBand b) {
    const size_t idx = static_cast<size_t>(b);
    return (idx < kBandCount) ? &kBands[idx] : nullptr;
}

const char* band_name(TetraBand b) {
    if (b == TetraBand::ALL) return "ALL";
    const auto* s = band_spec(b);
    return s ? s->name : "MAN";
}

bool find_band_for_freq(uint32_t hz, TetraBand& out_band) {
    for (size_t i = 0u; i < kBandCount; ++i) {
        if (hz >= kBands[i].dl_min_hz && hz <= kBands[i].dl_max_hz) {
            out_band = static_cast<TetraBand>(i);
            return true;
        }
    }
    return false;
}

uint32_t step_hz_for_idx(uint8_t idx) {
    return (idx == 2u) ? 12500u : 25000u;
}

uint32_t offset_hz_for_idx(uint8_t idx) {
    return (idx == 1u) ? 12500u : 0u;
}

[[gnu::noinline]] void set_text_cstr(Text& w, const char* s) {
    w.set(s);
}

[[gnu::noinline]] void set_btn_cstr(Button& w, const char* s) {
    w.set_text(s);
}

char* put_str(char* p, const char* s) {
    while (*s != '\0') {
        *p++ = *s++;
    }
    *p = '\0';
    return p;
}

char* put_uint(char* p, uint32_t v, size_t width = 0u, char pad = ' ') {
    char tmp[12];
    size_t n = 0u;
    do {
        tmp[n++] = static_cast<char>('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u);
    while (n < width) {
        *p++ = pad;
        --width;
    }
    while (n > 0u) {
        *p++ = tmp[--n];
    }
    *p = '\0';
    return p;
}

char* put_int(char* p, int32_t v, size_t width = 0u) {
    char tmp[14];
    char* q = tmp;
    if (v < 0) {
        *q++ = '-';
        v = -v;
    }
    q = put_uint(q, static_cast<uint32_t>(v));
    const size_t len = static_cast<size_t>(q - tmp);
    for (size_t i = len; i < width; ++i) {
        *p++ = ' ';
    }
    return put_str(p, tmp);
}

char* put_mhz_4(char* p, uint32_t hz) {
    const uint32_t h100 = hz / 100u;
    p = put_uint(p, h100 / 10000u, 3u, ' ');
    *p++ = '.';
    return put_uint(p, h100 % 10000u, 4u, '0');
}

char* put_mhz_2(char* p, uint32_t hz) {
    const uint32_t h10k = hz / 10000u;
    p = put_uint(p, h10k / 100u, 3u, ' ');
    *p++ = '.';
    return put_uint(p, h10k % 100u, 2u, '0');
}

const char* cmce_name(uint8_t cmce_type) {
    switch (cmce_type) {
        case 0:
            return "ALERTING";
        case 1:
            return "CALL PROCEEDING";
        case 2:
            return "CONNECT";
        case 3:
            return "CONNECT ACK";
        case 4:
            return "DISCONNECT";
        case 5:
            return "INFO";
        case 6:
            return "RELEASE";
        case 7:
            return "SETUP";
        case 8:
            return "STATUS";
        case 9:
            return "TX CEASED";
        case 10:
            return "TX CONTINUE";
        case 11:
            return "TX GRANTED";
        case 12:
            return "TX INTERRUPT";
        case 13:
            return "TX WAIT";
        case 14:
            return "SDS DATA";
        case 15:
            return "FACILITY";
        case 16:
            return "CALL RESTORE";
        case 31:
            return "NOT SUPPORTED";
        default:
            return nullptr;
    }
}

}  // namespace

template <size_t OutBytes>
bool TetraChannelDecoder::decode_block(
    const std::array<uint8_t, 63>& burst,
    size_t offset,
    size_t len_t5,
    size_t type1_bits,
    size_t type2_bits,
    size_t interleave_a,
    std::array<uint8_t, OutBytes>& out,
    uint16_t& crc,
    int& cost,
    uint32_t scramb_init) {
    std::array<uint8_t, 64> t5{};
    std::array<uint8_t, 64> t3{};
    std::array<uint8_t, 1200> mother{};
    std::array<uint8_t, 64> type2{};

    out.fill(0);

    for (size_t i = 0; i < len_t5; i++) {
        set_bit(t5, i, get_bit(burst, offset + i));
    }

    BitVector t5_bits{t5.data(), len_t5};
    Descrambler::descramble(t5_bits, scramb_init);

    BitVector t3_bits{t3.data(), len_t5};
    Interleave::block_deinterleave(t5_bits, t3_bits, len_t5, interleave_a);

    RCPC::depuncture_2_3(t3_bits, mother.data(), len_t5);
    Viterbi viterbi;
    cost = viterbi.decode_cch(mother.data(), type2_bits, type2.data(), trace_buffer);
    crc = CRC::crc16_itut_bits(type2.data(), type1_bits + 16);
    for (size_t i = 0; i < type1_bits; i++) {
        set_bit(out, i, (type2[i >> 3] >> (7 - (i & 7))) & 1);
    }
    return crc == CRC::CRC_OK;
}

TetraChannelDecoder::Result TetraChannelDecoder::decode_dnb(const TetraDnbMessage& message) {
    Result result{};
    result.inverted = message.inverted;

    if (!network_synced)
        return result;

    std::array<uint8_t, 63> buffer{};
    std::copy(message.payload.begin(), message.payload.end(), buffer.begin());

    uint32_t tmo_dnb_seed = (((uint32_t)last_mcc << 20) | ((uint32_t)last_mnc << 6) | (uint32_t)last_bcc) << 2 | 3;
    bool ok = decode_block(buffer, 0, SCH_F_LEN_BITS, SCH_F_TYPE1_BITS, SCH_F_TYPE2_BITS,
                           SCH_F_INTERLEAVE_A, result.payload, result.crc, result.cost, tmo_dnb_seed);

    if (!ok) {
        ok = decode_block(buffer, 0, BLK2_LEN_BITS, SB2_TYPE1_BITS, SB2_TYPE2_BITS,
                          SB2_INTERLEAVE_A, result.payload, result.crc, result.cost, tmo_dnb_seed);
    }

    if (!ok) {
        ok = decode_block(buffer, 216, BLK2_LEN_BITS, SB2_TYPE1_BITS, SB2_TYPE2_BITS,
                          SB2_INTERLEAVE_A, result.payload, result.crc, result.cost, tmo_dnb_seed);
    }

    if (ok) {
        result.type = Result::Type::Dnb;
        result.is_ok = true;
        parse_mac_pdu(result);
    }

    return result;
}

TetraChannelDecoder::Result TetraChannelDecoder::decode_burst(const TetraBurstMessage& message) {
    Result result{};
    result.sync_errors = message.sync_errors;
    result.inverted = message.inverted;

    bool ok = decode_block(
        message.payload, BLK1_OFFSET_BITS, BLK1_LEN_BITS,
        SB1_TYPE1_BITS, SB1_TYPE2_BITS, SB1_INTERLEAVE_A,
        result.payload, result.crc, result.cost,
        Descrambler::SCRAMB_INIT_BSCH);

    if (!ok) return result;

    result.type = Result::Type::Sync;
    result.is_ok = true;
    parse_sync_pdu(result);

    uint16_t current_mcc = result.mcc;
    uint16_t current_mnc = result.mnc;
    uint8_t current_bcc = result.bcc;
    uint8_t current_enc = result.encryption;

    uint16_t h_crc = 0;
    int h_cost = 0;

    ok = decode_block(
        message.payload, TMO_BLK2_OFFSET_BITS, BLK2_LEN_BITS,
        SB2_TYPE1_BITS, SB2_TYPE2_BITS, SB2_INTERLEAVE_A,
        result.payload, h_crc, h_cost,
        Descrambler::SCRAMB_INIT_BSCH);

    if (ok) {
        result.type = Result::Type::SyncFull;
        result.crc = h_crc;
        result.cost = h_cost;

        result.mcc = current_mcc;
        result.mnc = current_mnc;
        result.bcc = current_bcc;
        result.encryption = current_enc;

        parse_mac_pdu(result);
    } else {
        result.encryption = current_enc;
    }

    return result;
}

uint32_t TetraChannelDecoder::read_bits(const uint8_t* bytes, size_t bit, size_t count) const {
    uint32_t value = 0;
    for (size_t i = 0; i < count; i++) {
        value <<= 1;
        value |= (bytes[(bit + i) >> 3] >> (7 - ((bit + i) & 7))) & 1;
    }
    return value;
}

void TetraChannelDecoder::parse_sync_pdu(Result& result) {
    result.bcc = read_bits(result.payload.data(), 4, 6);
    result.timeslot = read_bits(result.payload.data(), 10, 2);
    result.frame_number = read_bits(result.payload.data(), 12, 5);
    result.encryption = read_bits(result.payload.data(), 30, 1);
    result.mcc = read_bits(result.payload.data(), 31, 10);
    result.mnc = read_bits(result.payload.data(), 41, 14);

    last_mcc = result.mcc;
    last_mnc = result.mnc;
    last_bcc = result.bcc;
    network_synced = true;
}

void TetraChannelDecoder::parse_mac_pdu(Result& result) {
    result.pdu_type = read_bits(result.payload.data(), 0, 2);

    if (result.pdu_type == 0) {
        result.encryption = read_bits(result.payload.data(), 4, 2);
        uint8_t length_ind = read_bits(result.payload.data(), 7, 6);

        if (result.encryption == 0 && length_ind > 0 && length_ind < 62) {
            size_t offset = 13;
            uint8_t addr_type = read_bits(result.payload.data(), offset, 3);
            offset += 3;

            if (addr_type == 1) {
                result.calling_ssi = read_bits(result.payload.data(), offset, 24);
                offset += 24;
            } else if (addr_type == 2) {
                offset += 10;
            } else if (addr_type == 3 || addr_type == 4) {
                result.calling_ssi = read_bits(result.payload.data(), offset, 24);
                offset += 24;
            } else if (addr_type == 5) {
                offset += 34;
            } else if (addr_type == 6) {
                offset += 30;
            } else if (addr_type == 7) {
                offset += 34;
            }

            if (read_bits(result.payload.data(), offset++, 1)) offset += 4;
            if (read_bits(result.payload.data(), offset++, 1)) offset += 8;

            uint8_t chan_alloc = read_bits(result.payload.data(), offset++, 1);

            if (chan_alloc == 0) {
                uint8_t llc_type = read_bits(result.payload.data(), offset, 4);
                offset += 4;

                if (llc_type == 0 || llc_type == 1)
                    offset += 2;
                else if (llc_type == 2 || llc_type == 3 || llc_type == 6 || llc_type == 7)
                    offset += 1;

                uint8_t mle_type = read_bits(result.payload.data(), offset, 3);
                offset += 3;

                if (mle_type == 1) {
                    result.cmce_type = read_bits(result.payload.data(), offset, 5);
                    offset += 5;
                    result.call_id = read_bits(result.payload.data(), offset, 14);
                }
            }
        }
    } else if (result.pdu_type == 2) {
        uint8_t bcast_type = read_bits(result.payload.data(), 2, 2);
        if (bcast_type == 0) {
            result.la = read_bits(result.payload.data(), 82, 14);
            result.encryption = read_bits(result.payload.data(), 122, 1);
        }
    }
}

void TetraSignalBar::set_db(int8_t db) {
    if (db < -96) db = -96;
    if (db > 0) db = 0;
    const int8_t prev = level_db_;
    const int8_t prev_pk = peak_db_;
    level_db_ = db;
    if (db >= peak_db_) {
        peak_db_ = db;
        peak_hold_ = 12u;
    } else if (peak_hold_ > 0u) {
        --peak_hold_;
    } else if (peak_db_ > db) {
        --peak_db_;
    }
    if (level_db_ != prev || peak_db_ != prev_pk) {
        set_dirty();
    }
}

void TetraSignalBar::reset_peak() {
    level_db_ = -96;
    peak_db_ = -96;
    peak_hold_ = 0u;
    set_dirty();
}

void TetraSignalBar::paint(Painter& painter) {
    const auto r = screen_rect();
    painter.draw_rectangle(r, Color::dark_grey());

    const Dim inner_w = r.width() - 2;
    const Dim inner_h = r.height() - 2;
    if (inner_w <= 2 || inner_h <= 0) {
        return;
    }

    int32_t clamped = level_db_;
    if (clamped < -96) clamped = -96;
    if (clamped > 0) clamped = 0;
    const Dim fill_w = static_cast<Dim>(((clamped + 96) * inner_w) / 96);

    Color bar_col = Color::red();
    if (clamped >= -35) {
        bar_col = Color::green();
    } else if (clamped >= -58) {
        bar_col = Color::yellow();
    }

    const Coord ix = r.left() + 1;
    const Coord iy = r.top() + 1;
    if (fill_w > 0) {
        painter.fill_rectangle({ix, iy, fill_w, inner_h}, bar_col);
    }
    if (fill_w < inner_w) {
        painter.fill_rectangle({ix + fill_w, iy, inner_w - fill_w, inner_h}, Color::black());
    }

    int32_t pk = peak_db_;
    if (pk < -96) pk = -96;
    if (pk > 0) pk = 0;
    const Dim pk_x = static_cast<Dim>(((pk + 96) * (inner_w - 2)) / 96);
    painter.fill_rectangle({ix + pk_x, iy, 2, inner_h}, Color::white());
}

TetraCellDetailView::TetraCellDetailView(NavigationView& nav)
    : nav_{nav} {
    add_children({
        &text_hdr,
        &text_net,
        &text_cell,
        &text_pdu,
        &text_dbg,
        &signal_bar,
        &console,
        &button_log,
        &button_unlock,
        &button_back,
    });

    text_hdr.set_style(Theme::getInstance()->fg_cyan);
    text_dbg.set_style(Theme::getInstance()->fg_medium);

    button_log.on_select = [this](Button&) {
        if (on_log_entry) {
            on_log_entry(entry_);
        }
    };

    button_unlock.on_select = [this](Button&) {
        if (on_unlock) {
            on_unlock();
        }
    };

    button_back.on_select = [this](Button&) {
        if (on_close) {
            on_close();
        }
    };
}

void TetraCellDetailView::focus() {
    button_back.focus();
}

void TetraCellDetailView::set_entry(const TetraCellEntry& entry, bool reset_live) {
    entry_ = entry;
    if (reset_live) {
        signal_bar.reset_peak();
        console.clear(true);
        live_db_ = entry_.max_db;
        set_text_cstr(text_dbg, "Syn:0 V:0 H:0 D:0 E:0");
    }
    signal_bar.set_db(live_db_);
    refresh_fields();
}

void TetraCellDetailView::update_db(int8_t max_db) {
    live_db_ = max_db;
    signal_bar.set_db(max_db);
}

void TetraCellDetailView::update_counters(uint32_t syn, uint32_t valid, uint32_t h_valid, uint32_t dnb, uint8_t errs) {
    char buf[64];
    char* p = put_str(buf, "Syn:");
    p = put_uint(p, syn);
    p = put_str(p, " V:");
    p = put_uint(p, valid);
    p = put_str(p, " H:");
    p = put_uint(p, h_valid);
    p = put_str(p, " D:");
    p = put_uint(p, dnb);
    p = put_str(p, " E:");
    put_uint(p, errs);
    set_text_cstr(text_dbg, buf);
}

void TetraCellDetailView::log_cmce(uint8_t cmce_type, uint16_t call_id, uint32_t calling_ssi) {
    char buf[36];
    const char* name = cmce_name(cmce_type);
    if (name != nullptr) {
        put_str(buf, name);
    } else {
        char* p = put_str(buf, "CMCE:");
        put_uint(p, cmce_type);
    }
    console.writeln(buf);
    if (call_id != 0xFFFFu) {
        char* p = put_str(buf, "ID:");
        p = put_uint(p, call_id);
        p = put_str(p, " SSI:");
        put_uint(p, calling_ssi);
        console.writeln(buf);
    }
}

void TetraCellDetailView::refresh_fields() {
    char buf[36];
    const auto& e = entry_;

    char* p = put_mhz_4(buf, e.freq_hz);
    p = put_str(p, "M ");
    const auto* bs = band_spec(e.band);
    if (bs != nullptr) {
        const uint32_t ul = static_cast<uint32_t>(static_cast<int64_t>(e.freq_hz) + bs->duplex_hz);
        p = put_str(p, "UL:");
        p = put_mhz_2(p, ul);
        *p++ = ' ';
        put_str(p, bs->name);
    } else {
        put_str(p, "MANUAL");
    }
    set_text_cstr(text_hdr, buf);

    p = put_str(buf, "MCC:");
    if (e.mcc != 0xFFFFu) {
        p = put_uint(p, e.mcc, 3u, '0');
    } else {
        p = put_str(p, "---");
    }
    p = put_str(p, " MNC:");
    if (e.mnc != 0xFFFFu) {
        p = put_uint(p, e.mnc, 4u, '0');
    } else {
        p = put_str(p, "----");
    }
    p = put_str(p, " BCC:");
    if (e.bcc != 0xFFu) {
        put_uint(p, e.bcc);
    } else {
        put_str(p, "--");
    }
    set_text_cstr(text_net, buf);

    p = put_str(buf, "LA:");
    if (e.la != 0xFFFFu) {
        p = put_uint(p, e.la, 4u);
    } else {
        p = put_str(p, "----");
    }
    p = put_str(p, " TS:");
    if (e.timeslot != 0xFFu) {
        p = put_uint(p, e.timeslot);
    } else {
        p = put_str(p, "-");
    }
    p = put_str(p, " FN:");
    if (e.frame_number != 0xFFu) {
        p = put_uint(p, e.frame_number, 2u);
    } else {
        p = put_str(p, "--");
    }
    p = put_str(p, " ENC:");
    if (e.encryption == 0xFFu) {
        put_str(p, "-");
    } else {
        put_str(p, (e.encryption != 0u) ? "Y" : "N");
    }
    set_text_cstr(text_cell, buf);

    p = put_str(buf, "PDU:");
    if (e.pdu_type != 0xFFu) {
        p = put_str(p, TetraChannelDecoder::get_pdu_name(e.pdu_type));
    } else {
        p = put_str(p, "----");
    }
    p = put_str(p, " DB:");
    put_int(p, live_db_);
    set_text_cstr(text_pdu, buf);
}

TetraRxView::TetraRxView(NavigationView& nav)
    : nav_{nav} {
    baseband::run_image(portapack::spi_flash::image_tag_tetrarx);
    radio::set_fast_retune(true);  // restart_channel_stats() drops what is received while it settles

    add_children({
        &field_mode,
        &field_band,
        &field_rf_amp,
        &field_lna,
        &field_vga,
        &label_sq,
        &field_squelch,
        &field_frequency,
        &text_ul,
        &button_scan,
        &field_sort,
        &field_step,
        &button_log,
        &button_clear,
        &text_cells,
        &text_status,
        &status_bar,
        &recent_entries_view_,
        &detail_view_,
    });

    detail_view_.hidden(true);

    label_sq.set_style(Theme::getInstance()->fg_medium);
    text_ul.set_style(Theme::getInstance()->fg_medium);
    text_cells.set_style(Theme::getInstance()->fg_medium);
    text_status.set_style(Theme::getInstance()->fg_cyan);

    if (mode_idx_ > 1u) mode_idx_ = 0u;
    if (band_idx_ > 5u) band_idx_ = 0u;
    if (step_idx_ > 2u) step_idx_ = 2u;
    if (sort_idx_ > 2u) sort_idx_ = 0u;

    field_mode.set_selected_index(mode_idx_, false);
    field_band.set_selected_index(band_idx_, false);
    field_step.set_selected_index(step_idx_, false);
    field_sort.set_selected_index(sort_idx_, false);
    field_squelch.set_value(squelch_db_, false);
    set_btn_cstr(button_log, logging_enabled_ ? "Log:Y" : "Log:N");

    field_mode.on_change = [this](size_t idx, OptionsField::value_t) {
        if (locked_detail_) {
            on_show_list();
        }
        mode_idx_ = static_cast<uint8_t>(idx);
        scanning_ = (mode_idx_ == 0u);
        set_btn_cstr(button_scan, scanning_ ? "Lock" : "Scan");
        if (scanning_) {
            reset_scan_cursor();
            tune_freq(scan_sub_band_, scan_freq_hz_);
        }
        update_status_bar();
    };

    field_band.on_change = [this](size_t idx, OptionsField::value_t) {
        if (locked_detail_) {
            on_show_list();
        }
        band_idx_ = static_cast<uint8_t>(idx);
        reset_scan_cursor();
        tune_freq(scan_sub_band_, scan_freq_hz_);
    };

    field_squelch.on_change = [this](int32_t v) {
        squelch_db_ = static_cast<int8_t>(v);
    };

    field_step.on_change = [this](size_t idx, OptionsField::value_t) {
        step_idx_ = static_cast<uint8_t>(idx);
        field_frequency.set_step(static_cast<rf::Frequency>(step_hz_for_idx(step_idx_)));
        if (scanning_) {
            reset_scan_cursor();
            tune_freq(scan_sub_band_, scan_freq_hz_);
        }
    };

    field_sort.on_change = [this](size_t idx, OptionsField::value_t) {
        sort_idx_ = static_cast<uint8_t>(idx);
        sort_entries();
    };

    field_frequency.set_step(static_cast<rf::Frequency>(step_hz_for_idx(step_idx_)));
    field_frequency.updated = [this](rf::Frequency f) {
        if (syncing_fields_) {
            return;
        }
        scanning_ = false;
        mode_idx_ = 1u;
        field_mode.set_selected_index(1u, false);
        set_btn_cstr(button_scan, "Scan");
        TetraBand b = active_band_;
        const uint32_t hz = static_cast<uint32_t>(f);
        if (!find_band_for_freq(hz, b)) {
            b = TetraBand::ALL;
        }
        tune_freq(b, hz);
    };

    button_scan.on_select = [this](Button&) {
        scanning_ = !scanning_;
        mode_idx_ = scanning_ ? 0u : 1u;
        field_mode.set_selected_index(mode_idx_, false);
        set_btn_cstr(button_scan, scanning_ ? "Lock" : "Scan");
        if (scanning_) {
            advance_scan_channel();
        }
        update_status_bar();
    };

    button_log.on_select = [this](Button&) {
        logging_enabled_ = !logging_enabled_;
        set_btn_cstr(button_log, logging_enabled_ ? "Log:Y" : "Log:N");
    };

    button_clear.on_select = [this](Button&) {
        recent_.clear();
        recent_entries_view_.set_dirty();
        set_text_cstr(text_cells, "C:0");
        update_status_bar();
    };

    recent_entries_view_.on_select = [this](const TetraCellEntry& entry) {
        on_show_detail(entry);
    };

    detail_view_.on_close = [this]() {
        on_show_list();
    };

    detail_view_.on_unlock = [this]() {
        on_show_list();
        scanning_ = true;
        mode_idx_ = 0u;
        field_mode.set_selected_index(0u, false);
        set_btn_cstr(button_scan, "Lock");
        advance_scan_channel();
    };

    detail_view_.on_log_entry = [this](const TetraCellEntry& entry) {
        log_cell_csv(entry);
    };

    receiver_model.set_modulation(ReceiverModel::Mode::NarrowbandFMAudio);
    receiver_model.set_sampling_rate(3072000);
    receiver_model.set_baseband_bandwidth(1750000);
    receiver_model.set_squelch_level(0);
    receiver_model.enable();

    reset_scan_cursor();
    scanning_ = (mode_idx_ == 0u);
    set_btn_cstr(button_scan, scanning_ ? "Lock" : "Scan");
    tune_freq(scan_sub_band_, scan_freq_hz_);

    signal_token_tick_second_ = rtc_time::signal_tick_second += [this]() {
        on_tick_second();
    };
}

TetraRxView::~TetraRxView() {
    rtc_time::signal_tick_second -= signal_token_tick_second_;
    receiver_model.disable();
    baseband::shutdown();
    radio::set_fast_retune(false);
    baseband::set_channel_stats_interval(baseband::default_channel_stats_interval);
}

void TetraRxView::set_parent_rect(const Rect new_parent_rect) {
    View::set_parent_rect(new_parent_rect);
    const Rect list_rect{0, kHeaderHeight, new_parent_rect.width(), new_parent_rect.height() - kHeaderHeight};
    const Rect detail_rect{0, 16, new_parent_rect.width(), new_parent_rect.height() - 16};
    recent_entries_view_.set_parent_rect(list_rect);
    detail_view_.set_parent_rect(detail_rect);
}

void TetraRxView::paint(Painter& painter) {
    const Rect r = screen_rect();
    if (locked_detail_) {
        painter.fill_rectangle({r.left(), r.top(), r.width(), 16}, style().background);
    } else {
        painter.fill_rectangle(r, style().background);
    }
}

void TetraRxView::focus() {
    if (locked_detail_) {
        detail_view_.focus();
    } else {
        field_mode.focus();
    }
}

void TetraRxView::reset_baseband_sync() {
    const RequestSignalMessage msg{RequestSignalMessage::Signal::Squelched};
    shared_memory.baseband_message = &msg;
    lpc43xx::creg::m0apptxevent::assert_event();
#ifdef PRALINE
    auto count = 200000000u;
#else
    auto count = UINT32_MAX;
#endif
    while (shared_memory.baseband_message && --count) {
    }
}

void TetraRxView::tune_freq(TetraBand band, uint32_t freq_hz) {
    active_band_ = band;
    active_freq_hz_ = freq_hz;
    cur_got_sync_ = false;
    cur_got_full_ = false;
    level_known_ = false;
    last_mcc_ = 0xFFFFu;
    last_mnc_ = 0xFFFFu;
    decoder_.reset();

    syncing_fields_ = true;
    field_frequency.set_value(static_cast<rf::Frequency>(freq_hz));
    syncing_fields_ = false;

    baseband::set_channel_stats_interval(scanning_ ? portapack::persistent_memory::scan_level_time() : baseband::default_channel_stats_interval);
    receiver_model.set_target_frequency(static_cast<rf::Frequency>(freq_hz));
    baseband::restart_channel_stats();
    tuned_at_ = chTimeNow();
    reset_baseband_sync();
    update_ul_display();
    update_status_bar();
}

void TetraRxView::update_ul_display() {
    char buf[16];
    char* p = buf;
    const auto* bs = band_spec(active_band_);
    if (bs != nullptr) {
        const uint32_t ul = static_cast<uint32_t>(static_cast<int64_t>(active_freq_hz_) + bs->duplex_hz);
        p = put_str(p, "U:");
        p = put_mhz_2(p, ul);
        *p++ = ' ';
        put_str(p, bs->name);
    } else {
        put_str(p, "Manual Band");
    }
    set_text_cstr(text_ul, buf);
}

void TetraRxView::update_status_bar() {
    if (locked_detail_) {
        return;
    }
    char buf[28];
    char* p = put_str(buf, scanning_ ? "SC " : "LK ");
    if (cur_got_sync_ && last_mcc_ != 0xFFFFu) {
        p = put_str(p, "SYNC ");
        p = put_uint(p, last_mcc_, 3u, '0');
        *p++ = '-';
        put_uint(p, last_mnc_, 4u, '0');
    } else {
        p = put_int(p, last_db_, 3u);
        p = put_str(p, "dB ");
        p = put_str(p, band_name(active_band_));
        p = put_str(p, " S:");
        put_uint(p, valid_count_);
    }
    if (std::strcmp(buf, last_status_buf_) != 0) {
        std::strcpy(last_status_buf_, buf);
        set_text_cstr(text_status, buf);
    }
}

void TetraRxView::reset_scan_cursor() {
    const TetraBand sel = static_cast<TetraBand>(band_idx_);
    scan_sub_band_ = concrete_band(sel);
    const auto* spec = band_spec(scan_sub_band_);
    scan_freq_hz_ = (spec ? spec->dl_min_hz : 390000000u) + offset_hz_for_idx(step_idx_);
}

void TetraRxView::advance_scan_channel() {
    const TetraBand sel = static_cast<TetraBand>(band_idx_);
    const uint32_t step = step_hz_for_idx(step_idx_);
    const uint32_t off = offset_hz_for_idx(step_idx_);
    const auto* spec = band_spec(scan_sub_band_);
    if (!spec) {
        reset_scan_cursor();
        tune_freq(scan_sub_band_, scan_freq_hz_);
        return;
    }

    if (scan_freq_hz_ + step <= spec->dl_max_hz) {
        scan_freq_hz_ += step;
    } else if (sel == TetraBand::ALL) {
        const size_t next_b = (static_cast<size_t>(scan_sub_band_) + 1u) % 4u;
        scan_sub_band_ = static_cast<TetraBand>(next_b);
        scan_freq_hz_ = kBands[next_b].dl_min_hz + off;
    } else {
        scan_freq_hz_ = spec->dl_min_hz + off;
    }

    tune_freq(scan_sub_band_, scan_freq_hz_);
}

void TetraRxView::sort_entries() {
    if (sort_idx_ == 1u) {
        sortEntriesBy(recent_, [](const TetraCellEntry& e) { return e.max_db; }, false);
    } else if (sort_idx_ == 2u) {
        sortEntriesBy(recent_, [](const TetraCellEntry& e) { return e.freq_hz; }, true);
    } else {
        sortEntriesBy(recent_, [](const TetraCellEntry& e) { return e.age_sec; }, true);
    }
    if (!locked_detail_) {
        recent_entries_view_.set_dirty();
    }
}

void TetraRxView::log_cell_csv(const TetraCellEntry& entry) {
    const auto path = logs_dir / u"TETRA_SCAN.CSV";

    File f;
    if (f.append(path).is_valid()) {
        ensure_directory(logs_dir);
        if (f.append(path).is_valid()) {
            return;
        }
    }

    if (f.size() == 0u) {
        static constexpr char kHeader[] = "timestamp,band,freq_mhz,ul_mhz,mcc,mnc,bcc,la,enc,pdu,db\r\n";
        f.write(kHeader, sizeof(kHeader) - 1u);
    }

    const auto dt = rtc_time::now();
    const auto* bs = band_spec(entry.band);
    const uint32_t ul = bs ? static_cast<uint32_t>(static_cast<int64_t>(entry.freq_hz) + bs->duplex_hz) : 0u;

    char row[128];
    char* p = row;
    p = put_uint(p, dt.year(), 4u, '0');
    *p++ = '-';
    p = put_uint(p, dt.month(), 2u, '0');
    *p++ = '-';
    p = put_uint(p, dt.day(), 2u, '0');
    *p++ = ' ';
    p = put_uint(p, dt.hour(), 2u, '0');
    *p++ = ':';
    p = put_uint(p, dt.minute(), 2u, '0');
    *p++ = ':';
    p = put_uint(p, dt.second(), 2u, '0');
    *p++ = ',';
    p = put_str(p, band_name(entry.band));
    *p++ = ',';
    p = put_mhz_4(p, entry.freq_hz);
    *p++ = ',';
    if (ul != 0u) {
        p = put_mhz_4(p, ul);
    }
    *p++ = ',';
    if (entry.mcc != 0xFFFFu) p = put_uint(p, entry.mcc);
    *p++ = ',';
    if (entry.mnc != 0xFFFFu) p = put_uint(p, entry.mnc);
    *p++ = ',';
    if (entry.bcc != 0xFFu) p = put_uint(p, entry.bcc);
    *p++ = ',';
    if (entry.la != 0xFFFFu) p = put_uint(p, entry.la);
    *p++ = ',';
    if (entry.encryption != 0xFFu) p = put_str(p, (entry.encryption != 0u) ? "Y" : "N");
    *p++ = ',';
    if (entry.pdu_type != 0xFFu) p = put_str(p, TetraChannelDecoder::get_pdu_name(entry.pdu_type));
    *p++ = ',';
    p = put_int(p, entry.max_db);
    *p++ = '\r';
    *p++ = '\n';

    f.write(row, static_cast<size_t>(p - row));
}

void TetraRxView::on_data_tetra(const TetraBurstMessage& message) {
    if (scanning_ && !level_known_) {
        return;
    }
    ++packet_count_;
    auto result = decoder_.decode_burst(message);
    last_sync_errs_ = result.sync_errors;

    if (result.type == TetraChannelDecoder::Result::Type::Sync ||
        result.type == TetraChannelDecoder::Result::Type::SyncFull) {
        ++valid_count_;
        if (!cur_got_sync_) {
            cur_got_sync_ = true;
            synced_at_ = chTimeNow();
        }
        last_mcc_ = result.mcc;
        last_mnc_ = result.mnc;

        const auto key = active_freq_hz_;
        auto it = find(recent_, key);
        const bool is_new = (it == recent_.end());
        if (is_new) {
            recent_.emplace_front(key);
            truncate_entries(recent_, kMaxCells);
            it = recent_.begin();
        }

        TetraCellEntry& e = *it;
        const bool had_la = (e.la != 0xFFFFu);
        e.band = active_band_;
        e.freq_hz = active_freq_hz_;
        e.mcc = result.mcc;
        e.mnc = result.mnc;
        e.bcc = result.bcc;
        e.timeslot = result.timeslot;
        e.frame_number = result.frame_number;
        e.encryption = result.encryption;
        e.max_db = last_db_;
        e.age_sec = 0u;
        if (e.hits < 65535u) ++e.hits;

        if (result.type == TetraChannelDecoder::Result::Type::SyncFull) {
            ++h_valid_count_;
            e.has_full = true;
            cur_got_full_ = true;
            if (result.la != 0xFFFFu) {
                e.la = result.la;
            }
            if (result.pdu_type != 0xFFu) {
                e.pdu_type = result.pdu_type;
            }
        }

        if (logging_enabled_ && (is_new || (!had_la && e.la != 0xFFFFu))) {
            log_cell_csv(e);
        }

        if (!locked_detail_) {
            char cbuf[10];
            char* cp = put_str(cbuf, "C:");
            put_uint(cp, static_cast<uint32_t>(recent_.size()));
            set_text_cstr(text_cells, cbuf);
            sort_entries();
            update_status_bar();
        } else if (detail_view_.entry().key() == key) {
            detail_view_.set_entry(e, false);
        }
    }

    if (locked_detail_) {
        detail_view_.update_counters(packet_count_, valid_count_, h_valid_count_, dnb_count_, last_sync_errs_);
    }
}

void TetraRxView::on_data_dnb(const TetraDnbMessage& message) {
    if (scanning_ && !level_known_) {
        return;
    }
    ++dnb_count_;
    auto result = decoder_.decode_dnb(message);

    if (result.is_ok && result.type == TetraChannelDecoder::Result::Type::Dnb) {
        auto it = find(recent_, active_freq_hz_);
        if (it != recent_.end()) {
            TetraCellEntry& e = *it;
            if (result.la != 0xFFFFu) {
                e.la = result.la;
                cur_got_full_ = true;
            }
            if (result.pdu_type != 0xFFu) {
                e.pdu_type = result.pdu_type;
            }
            if (result.encryption != 0xFFu) {
                e.encryption = result.encryption;
            }
            e.max_db = last_db_;
            e.age_sec = 0u;
            if (locked_detail_ && detail_view_.entry().key() == active_freq_hz_) {
                detail_view_.set_entry(e, false);
            }
        }

        if (locked_detail_ && result.cmce_type != 0xFFu) {
            detail_view_.log_cmce(result.cmce_type, result.call_id, result.calling_ssi);
        }
    }

    if (locked_detail_) {
        detail_view_.update_counters(packet_count_, valid_count_, h_valid_count_, dnb_count_, last_sync_errs_);
    }
}

void TetraRxView::on_channel_stats(const ChannelStatistics& stats) {
    if (!baseband::is_current(stats)) {  // the level of the previous channel
        return;
    }

    int32_t db = stats.max_db;
    if (db < -96) db = -96;
    if (db > 0) db = 0;
    last_db_ = static_cast<int8_t>(db);

    if (locked_detail_) {
        detail_view_.update_db(last_db_);
        return;
    }

    status_bar.set_db(last_db_);
    update_status_bar();

    if (!scanning_) {
        return;
    }

    if (!level_known_) {
        level_known_ = true;
        if (last_db_ < squelch_db_) {
            advance_scan_channel();
            return;
        }
    }

    const systime_t now = chTimeNow();
    const systime_t elapsed = now - tuned_at_;

    if ((cur_got_full_ && elapsed >= MS2ST(400)) ||
        (cur_got_sync_ && now - synced_at_ >= MS2ST(600)) ||
        (!cur_got_sync_ && elapsed >= MS2ST(1400)) ||
        elapsed >= MS2ST(2200)) {
        advance_scan_channel();
    }
}

void TetraRxView::on_tick_second() {
    for (auto& e : recent_) {
        if (e.age_sec < 60000u) {
            ++e.age_sec;
        }
    }
    if (!locked_detail_) {
        recent_entries_view_.set_dirty();
    }
}

void TetraRxView::set_list_hidden(bool hide) {
    Widget* const widgets[] = {
        &field_frequency,
        &text_ul,
        &button_scan,
        &field_sort,
        &field_step,
        &button_log,
        &button_clear,
        &text_cells,
        &text_status,
        &status_bar,
        &recent_entries_view_,
    };
    for (auto* w : widgets) {
        w->hidden(hide);
    }
}

void TetraRxView::on_show_list() {
    locked_detail_ = false;
    detail_view_.hidden(true);
    set_list_hidden(false);
    last_status_buf_[0] = '\0';
    update_status_bar();
    set_dirty();
    recent_entries_view_.set_dirty();
    recent_entries_view_.focus();
}

void TetraRxView::on_show_detail(const TetraCellEntry& entry) {
    locked_detail_ = true;
    scanning_ = false;
    mode_idx_ = 1u;
    field_mode.set_selected_index(1u, false);
    set_btn_cstr(button_scan, "Scan");

    packet_count_ = 0u;
    valid_count_ = 0u;
    h_valid_count_ = 0u;
    dnb_count_ = 0u;
    last_sync_errs_ = 0u;

    set_list_hidden(true);
    detail_view_.set_entry(entry, true);
    detail_view_.hidden(false);
    tune_freq(entry.band, entry.freq_hz);
    detail_view_.set_dirty();
    detail_view_.focus();
}

}  // namespace ui::external_app::tetra_rx

namespace ui {

template <>
void RecentEntriesTable<ui::external_app::tetra_rx::TetraCellEntries>::draw(
    const Entry& entry,
    const Rect& target_rect,
    Painter& painter,
    const Style& style,
    RecentEntriesColumns&) {
    using namespace ui::external_app::tetra_rx;
    char buf[36];
    char* p = buf;

    p = put_mhz_4(p, entry.freq_hz);
    *p++ = ' ';
    if (entry.mcc != 0xFFFFu) {
        p = put_uint(p, entry.mcc, 3u, ' ');
    } else {
        p = put_str(p, "---");
    }
    *p++ = ' ';
    if (entry.mnc != 0xFFFFu) {
        p = put_uint(p, entry.mnc, 4u, ' ');
    } else {
        p = put_str(p, "----");
    }
    *p++ = ' ';
    if (entry.la != 0xFFFFu) {
        p = put_uint(p, entry.la, 4u, ' ');
    } else {
        p = put_str(p, "----");
    }
    *p++ = ' ';
    p = put_int(p, entry.max_db, 3u);
    *p++ = ' ';

    if (entry.age_sec < 60u) {
        p = put_uint(p, entry.age_sec, 2u, ' ');
        *p++ = 's';
    } else {
        uint32_t mins = entry.age_sec / 60u;
        if (mins > 99u) mins = 99u;
        p = put_uint(p, mins, 2u, ' ');
        *p++ = 'm';
    }
    while (p < buf + 30) {
        *p++ = ' ';
    }
    *p = '\0';

    Color fg = style.foreground;
    if (!has_focus() || style.background.v == Theme::getInstance()->bg_darkest->background.v) {
        if (entry.age_sec <= 20u) {
            fg = (entry.has_full || entry.la != 0xFFFFu)
                     ? Theme::getInstance()->fg_green->foreground
                     : Theme::getInstance()->fg_cyan->foreground;
        } else if (entry.age_sec > 60u) {
            fg = Theme::getInstance()->fg_medium->foreground;
        }
    }
    const Style row_style{style.font, style.background, fg};
    painter.draw_string(target_rect.location(), row_style, buf);
}

}  // namespace ui

/*
 * Copyright (C) 2026 HTotoo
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
 * the Free Software Foundation; either version 2, or (at your option)
 * any later version.
 */

#ifndef __RDS_DECODER_HPP__
#define __RDS_DECODER_HPP__

#include <cstddef>
#include <cstdint>

namespace ui::external_app::rds_rx {

struct RdsRawGroup {
    uint16_t block_a{0};
    uint16_t block_b{0};
    uint16_t block_c{0};
    uint16_t block_d{0};
    uint8_t valid_blocks{0};
    bool is_c_prime{false};
};

struct RtPlusTag {
    uint8_t type{0};   // 1..63 (0 = unused)
    uint8_t start{0};  // start index in RT
    uint8_t len{0};    // length in chars (1..64)
    bool valid{false};
    char text[65]{};
};

struct OdaEntry {
    uint8_t app_group{0};  // (group_type << 1) | version
    uint16_t aid{0};
    uint16_t msg{0};
};

struct EonEntry {
    static constexpr size_t kMaxAf = 6;
    uint16_t pi{0};
    char ps[9]{};
    uint8_t ps_mask{0};
    bool has_tp{false};
    bool tp{false};
    bool has_ta{false};
    bool ta{false};
    bool has_pty{false};
    uint8_t pty{0};
    uint16_t af_mhz10[kMaxAf]{};  // sorted ascending, in 0.1 MHz units (e.g. 948 = 94.8 MHz)
    uint8_t af_count{0};
    bool af_next_lf_mf{false};
};

struct RdsState {
    static constexpr size_t kMaxAf = 25;
    static constexpr size_t kMaxAmAf = 4;
    static constexpr size_t kMaxRtPlusTags = 8;
    static constexpr size_t kMaxOdas = 8;
    static constexpr size_t kMaxEons = 8;
    static constexpr size_t kRawRingSize = 20;

    // Identity (Block A)
    bool has_pi{false};
    uint16_t pi{0};
    uint16_t pending_pi{0};
    uint8_t pending_pi_count{0};

    // Metadata (Block B)
    bool has_meta{false};
    uint8_t pty{0};
    bool tp{false};

    // Switching / DI (Group 0A/0B/15B)
    bool has_flags{false};
    bool ta{false};
    bool ms{false};
    uint8_t di{0};
    uint8_t di_mask{0};

    // Program Service Name (Group 0A/0B)
    char ps[9]{};
    uint8_t ps_seg_mask{0};

    // Program Type Name (Group 10A)
    char ptyn[9]{};
    uint8_t ptyn_seg_mask{0};
    int8_t ptyn_ab{-1};

    // RadioText (Group 2A/2B)
    char rt_raw[65]{};
    uint64_t rt_char_mask{0};
    uint64_t rt_cr_mask{0};
    uint8_t rt_max_len{64};
    int8_t rt_ab{-1};
    char rt_clean[65]{};  // trimmed printable RT

    // RadioText+ (Group 3A AID 0x4BD7 + ODA group)
    uint8_t rtplus_group{0};
    bool rtplus_for_ert{false};
    int8_t rtplus_toggle{-1};
    bool rtplus_running{false};
    RtPlusTag rtplus_tags[kMaxRtPlusTags]{};
    uint8_t rtplus_tag_count{0};

    // Enhanced RadioText (Group 3A AID 0x6552 + ODA group)
    uint8_t ert_group{0};
    bool ert_utf8{false};
    uint8_t ert_raw[65]{};
    uint64_t ert_char_mask{0};
    uint64_t ert_cr_mask{0};
    char ert_clean[65]{};

    // Alternative Frequencies (Group 0A Block C)
    uint16_t af_mhz10[kMaxAf]{};  // sorted ascending, 0.1 MHz units
    uint8_t af_count{0};
    uint16_t af_am_khz[kMaxAmAf]{};
    uint8_t af_am_count{0};
    bool af_next_lf_mf{false};

    // Clock Time & Date (Group 4A)
    bool has_ct{false};
    uint16_t ct_year{0};
    uint8_t ct_month{0};
    uint8_t ct_day{0};
    uint8_t ct_hour{0};
    uint8_t ct_minute{0};
    int8_t ct_offset_half_hours{0};  // signed half-hours from UTC (-24..+24)

    // Program Item Number (Group 1A/1B Block D)
    bool has_pin{false};
    uint8_t pin_day{0};
    uint8_t pin_hour{0};
    uint8_t pin_minute{0};

    // Slow Labeling Codes (Group 1A Block C)
    bool has_slc{false};
    bool slc_la{false};
    bool has_ecc{false};
    uint8_t ecc{0};
    bool has_lic{false};
    uint8_t lic{0};
    bool has_tmc_id{false};
    uint16_t tmc_id{0};
    bool has_ews_id{false};
    uint16_t ews_id{0};

    // Open Data Applications (Group 3A)
    OdaEntry odas[kMaxOdas]{};
    uint8_t oda_count{0};

    // TMC (Group 8A or ODA 0xCD46/0xCD47)
    uint8_t tmc_group{0};
    bool tmc_has_info{false};
    uint8_t tmc_ltn{0};
    uint8_t tmc_sid{0};
    bool tmc_has_msg{false};
    uint16_t tmc_event{0};
    uint16_t tmc_location{0};
    uint8_t tmc_extent{0};
    uint8_t tmc_duration{0};
    bool tmc_dir_neg{false};
    bool tmc_diversion{false};
    uint32_t tmc_msg_count{0};
    char tmc_spn[9]{};
    uint8_t tmc_spn_mask{0};

    // Enhanced Other Networks (Group 14A/14B)
    EonEntry eons[kMaxEons]{};
    uint8_t eon_count{0};

    // Group stats & raw monitor ring buffer
    uint32_t groups_seen_mask{0};  // bit (group_type * 2 + group_version)
    uint32_t total_groups{0};
    uint32_t valid4_groups{0};
    uint16_t recent_quality_window{0};  // sliding 16-group bitmask (1=full4, 0=partial)
    uint8_t recent_quality_count{0};

    RdsRawGroup raw_ring[kRawRingSize]{};
    uint8_t raw_head{0};
    uint8_t raw_count{0};
    uint32_t raw_seq{0};
};

class RdsDecoder {
   public:
    RdsDecoder();

    void reset();

    // Feed a received group (valid_blocks: 2=A+B, 3=A+B+C, 4=A+B+C+D).
    // Returns true if decoded station data changed.
    bool feed(uint16_t block_a, uint16_t block_b, uint16_t block_c, uint16_t block_d,
              uint8_t valid_blocks, bool is_c_prime);

    const RdsState& state() const { return state_; }

    // Helpers for formatting / lookup
    static char rds_g0_to_ascii(uint8_t b);
    static const char* pty_name(uint8_t pty, bool rbds);
    static const char* area_coverage_name(uint16_t pi);
    static const char* country_code(uint16_t pi, uint8_t ecc);
    static const char* language_name(uint8_t lic);
    static const char* rtplus_type_name(uint8_t type);
    static const char* oda_name(uint16_t aid);
    static bool rbds_callsign(uint16_t pi, char out[5]);
    static void mjd_to_ymd(uint32_t mjd, uint16_t& year, uint8_t& month, uint8_t& day);

    uint8_t quality_percent() const;

   private:
    RdsState state_{};

    void clear_station_data();
    bool process_group_0(uint16_t b, uint16_t c, uint16_t d, uint8_t valid_blocks, bool is_c_prime);
    bool process_group_1(uint16_t b, uint16_t c, uint16_t d, uint8_t valid_blocks, bool is_c_prime);
    bool process_group_2(uint16_t b, uint16_t c, uint16_t d, uint8_t valid_blocks, bool is_c_prime);
    bool process_group_3a(uint16_t b, uint16_t c, uint16_t d);
    bool process_group_4a(uint16_t b, uint16_t c, uint16_t d);
    bool process_group_10a(uint16_t b, uint16_t c, uint16_t d);
    bool process_group_14(uint16_t b, uint16_t c, uint16_t d, bool is_c_prime);
    bool process_group_15b(uint16_t b);
    bool process_rtplus(uint16_t b, uint16_t c, uint16_t d);
    bool process_ert(uint16_t b, uint16_t c, uint16_t d);
    bool process_tmc(uint16_t b, uint16_t c, uint16_t d);

    bool add_af_code(uint8_t code);
    bool add_fm_freq(uint16_t* list, uint8_t& count, size_t max_count, uint16_t mhz10);
    bool add_am_freq(uint16_t khz);
    bool put_rt_char(uint8_t pos, uint8_t raw_byte);
    void rebuild_rt_clean();
    void rebuild_ert_clean();
    bool update_rtplus_tag(uint8_t type, uint8_t start, uint8_t len);
    bool refresh_rtplus_texts();
    EonEntry* find_or_insert_eon(uint16_t pi_on);
};

}  // namespace ui::external_app::rds_rx

#endif  // __RDS_DECODER_HPP__

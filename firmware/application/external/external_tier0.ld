/*
    Copyright (C) 2023 Bernd Herzog
    Copyright (C) 2024 Mark Thompson

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

        http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.
*/

MEMORY
{
    /*
     * External apps: regions can't overlap so addresses are corrected after build.
     * Picking uncommon address values for search & replace in binaries (no false positives) - 0xADB00000-0xADEF0000 seems to be good.
     * Also need to consider processor memory map - reading 0xADxxxxxx generates a fault which may be better than unexpected behavior.
     * External app address ranges below must match those in python file "external_app_info.py".
     */
    ram_external_app_afsk_rx               (rwx) : org = 0xADB10000, len = 32k
    ram_external_app_calculator            (rwx) : org = 0xADB20000, len = 32k
    ram_external_app_font_viewer           (rwx) : org = 0xADB30000, len = 32k
    ram_external_app_blespam               (rwx) : org = 0xADB40000, len = 32k
    ram_external_app_analogtv              (rwx) : org = 0xADB50000, len = 32k
    ram_external_app_nrf_rx                (rwx) : org = 0xADB60000, len = 32k
    ram_external_app_coasterp              (rwx) : org = 0xADB70000, len = 32k
    ram_external_app_lge                   (rwx) : org = 0xADB80000, len = 32k
    ram_external_app_lcr                   (rwx) : org = 0xADB90000, len = 32k
    ram_external_app_jammer                (rwx) : org = 0xADBA0000, len = 32k
    ram_external_app_gpssim                (rwx) : org = 0xADBB0000, len = 32k
    ram_external_app_spainter              (rwx) : org = 0xADBC0000, len = 32k
    ram_external_app_keyfob                (rwx) : org = 0xADBD0000, len = 32k
    ram_external_app_tetris                (rwx) : org = 0xADBE0000, len = 32k
    ram_external_app_extsensors            (rwx) : org = 0xADBF0000, len = 32k
    ram_external_app_foxhunt_rx            (rwx) : org = 0xADC00000, len = 32k
    ram_external_app_audio_test            (rwx) : org = 0xADC10000, len = 32k
    ram_external_app_wardrivemap           (rwx) : org = 0xADC20000, len = 32k
    ram_external_app_tpmsrx                (rwx) : org = 0xADC30000, len = 32k
    ram_external_app_protoview             (rwx) : org = 0xADC40000, len = 32k
    ram_external_app_adsbtx                (rwx) : org = 0xADC50000, len = 32k
    ram_external_app_sstvtx                (rwx) : org = 0xADC60000, len = 32k
    ram_external_app_random_password       (rwx) : org = 0xADC70000, len = 32k
    ram_external_app_acars_rx              (rwx) : org = 0xADC80000, len = 32k
    ram_external_app_shoppingcart_lock     (rwx) : org = 0xADC90000, len = 32k
    ram_external_app_cvs_spam              (rwx) : org = 0xADCA0000, len = 32k
    ram_external_app_ookbrute              (rwx) : org = 0xADCB0000, len = 32k
    ram_external_app_flippertx             (rwx) : org = 0xADCC0000, len = 32k
    ram_external_app_ook_editor            (rwx) : org = 0xADCD0000, len = 32k
    ram_external_app_remote                (rwx) : org = 0xADCE0000, len = 32k
    ram_external_app_mcu_temperature       (rwx) : org = 0xADCF0000, len = 32k
    ram_external_app_fmradio               (rwx) : org = 0xADD00000, len = 32k
    ram_external_app_tuner                 (rwx) : org = 0xADD10000, len = 32k
    ram_external_app_metronome             (rwx) : org = 0xADD20000, len = 32k
    ram_external_app_app_manager           (rwx) : org = 0xADD30000, len = 32k
    ram_external_app_hopper                (rwx) : org = 0xADD40000, len = 32k
    ram_external_app_antenna_length        (rwx) : org = 0xADD50000, len = 32k
    ram_external_app_view_wav              (rwx) : org = 0xADD60000, len = 32k
    ram_external_app_sd_wipe               (rwx) : org = 0xADD70000, len = 32k
    ram_external_app_playlist_editor       (rwx) : org = 0xADD80000, len = 32k
    ram_external_app_snake                 (rwx) : org = 0xADD90000, len = 32k
    ram_external_app_stopwatch             (rwx) : org = 0xADDA0000, len = 32k
    ram_external_app_wefax_rx              (rwx) : org = 0xADDB0000, len = 32k
    ram_external_app_breakout              (rwx) : org = 0xADDC0000, len = 32k
    ram_external_app_doom                  (rwx) : org = 0xADDD0000, len = 32k
    ram_external_app_debug_pmem            (rwx) : org = 0xADDE0000, len = 32k
    ram_external_app_scanner               (rwx) : org = 0xADDF0000, len = 32k
    ram_external_app_level                 (rwx) : org = 0xADE00000, len = 32k
    ram_external_app_gfxeq                 (rwx) : org = 0xADE10000, len = 32k
    ram_external_app_noaaapt_rx            (rwx) : org = 0xADE20000, len = 32k
    ram_external_app_detector_rx           (rwx) : org = 0xADE30000, len = 32k
    ram_external_app_dinogame              (rwx) : org = 0xADE40000, len = 32k
    ram_external_app_spaceinv              (rwx) : org = 0xADE50000, len = 32k
    ram_external_app_blackjack             (rwx) : org = 0xADE60000, len = 32k
    ram_external_app_battleship            (rwx) : org = 0xADE70000, len = 32k
    ram_external_app_ert                   (rwx) : org = 0xADE80000, len = 32k
    ram_external_app_epirb_rx              (rwx) : org = 0xADE90000, len = 32k
    ram_external_app_soundboard            (rwx) : org = 0xADEA0000, len = 32k
    ram_external_app_game2048              (rwx) : org = 0xADEB0000, len = 32k
    ram_external_app_bht_tx                (rwx) : org = 0xADEC0000, len = 32k
    ram_external_app_morse_practice        (rwx) : org = 0xADED0000, len = 32k
    ram_external_app_adult_toys_controller (rwx) : org = 0xADEE0000, len = 32k
    ram_external_app_flex_rx               (rwx) : org = 0xADEF0000, len = 32k
    ram_external_app_sstvrx                (rwx) : org = 0xADF00000, len = 32k
    ram_external_app_subcarrx              (rwx) : org = 0xADF10000, len = 32k
    ram_external_app_siggen                (rwx) : org = 0xADF20000, len = 32k
    ram_external_app_sdusb                 (rwx) : org = 0xADF30000, len = 32k
    ram_external_app_morse_radio           (rwx) : org = 0xADF40000, len = 32k
    ram_external_app_waterfall_designer    (rwx) : org = 0xADF50000, len = 32k
    ram_external_app_morseradiotx          (rwx) : org = 0xADF60000, len = 32k
    ram_external_app_keeloqtx              (rwx) : org = 0xADF70000, len = 32k
    ram_external_app_rtty_rx               (rwx) : org = 0xADF80000, len = 32k
    ram_external_app_rtty_tx               (rwx) : org = 0xADF90000, len = 32k
    ram_external_app_tpmstx                (rwx) : org = 0xADFA0000, len = 32k
    ram_external_app_pocsag_tx             (rwx) : org = 0xADFB0000, len = 32k
    ram_external_app_time_sink             (rwx) : org = 0xADFC0000, len = 32k
    ram_external_app_same_tx               (rwx) : org = 0xADFD0000, len = 32k
    ram_external_app_kiss_tnc              (rwx) : org = 0xADFE0000, len = 32k
    ram_external_app_mdc_tx                (rwx) : org = 0xADFF0000, len = 32k
    ram_external_app_epirb_tx              (rwx) : org = 0xAE000000, len = 32k
    ram_external_app_fpv_detect            (rwx) : org = 0xAE010000, len = 32k
    ram_external_app_p25_tx                (rwx) : org = 0xAE020000, len = 32k
    ram_external_app_two_tone_pager        (rwx) : org = 0xAE030000, len = 32k
    ram_external_app_two_tone_rx           (rwx) : org = 0xAE040000, len = 32k
    ram_external_app_flex_tx               (rwx) : org = 0xAE050000, len = 32k
    ram_external_app_hard_reset            (rwx) : org = 0xAE060000, len = 32k
    ram_external_app_secplustx             (rwx) : org = 0xAE070000, len = 32k
    ram_external_app_vor_rx                (rwx) : org = 0xAE080000, len = 32k
    ram_external_app_vor_tx                (rwx) : org = 0xAE090000, len = 32k
    ram_external_app_signal_hunter         (rwx) : org = 0xAE0A0000, len = 32k
    ram_external_app_tetra_rx              (rwx) : org = 0xAE0B0000, len = 32k
    ram_external_app_adsbrx                (rwx) : org = 0xAE0C0000, len = 32k
    ram_external_app_ais_rx                (rwx) : org = 0xAE0D0000, len = 32k
    ram_external_app_aprs_rx               (rwx) : org = 0xAE0E0000, len = 32k
    ram_external_app_aprs_tx               (rwx) : org = 0xAE0F0000, len = 32k
    ram_external_app_ft8_rx                (rwx) : org = 0xAE100000, len = 32k
    ram_external_app_rds_rx                (rwx) : org = 0xAE110000, len = 32k
    ram_external_app_wmbus_rx              (rwx) : org = 0xAE120000, len = 32k
    ram_external_app_spec_an               (rwx) : org = 0xAE130000, len = 32k
    ram_external_app_lcd_gamma             (rwx) : org = 0xAE140000, len = 32k
    ram_external_app_subghz_chat           (rwx) : org = 0xAE150000, len = 32k
    ram_external_app_vdl2_rx               (rwx) : org = 0xAE160000, len = 32k
    ram_external_app_horus_rx              (rwx) : org = 0xAE170000, len = 32k
    ram_external_app_wspr_rx               (rwx) : org = 0xAE180000, len = 32k
    ram_external_app_fileshare             (rwx) : org = 0xAE190000, len = 32k
    ram_external_app_dab_rx                (rwx) : org = 0xAE1A0000, len = 32k
    ram_external_app_odid_rx               (rwx) : org = 0xAE1B0000, len = 32k
    ram_external_app_gsm_rx                (rwx) : org = 0xAE1C0000, len = 32k
    ram_external_app_lte_rx                (rwx) : org = 0xAE1D0000, len = 32k
    ram_external_app_iridium_rx            (rwx) : org = 0xAE1E0000, len = 32k
    ram_external_app_nr_rx                 (rwx) : org = 0xAE1F0000, len = 32k
    ram_external_app_umts_rx               (rwx) : org = 0xAE200000, len = 32k
    ram_external_app_wifi_rx               (rwx) : org = 0xAE210000, len = 32k
    ram_external_app_antplus_rx            (rwx) : org = 0xAE220000, len = 32k
    ram_external_app_ehs_rx                (rwx) : org = 0xAE230000, len = 32k
    ram_external_app_wifi_tx               (rwx) : org = 0xAE240000, len = 32k
    ram_external_app_antplus_tx            (rwx) : org = 0xAE250000, len = 32k
    ram_external_app_tv_tx                 (rwx) : org = 0xAE260000, len = 32k
    ram_external_app_tempest_rx            (rwx) : org = 0xAE270000, len = 32k
    ram_external_app_gps_tx                (rwx) : org = 0xAE280000, len = 32k
}

SECTIONS
{
    .external_app_afsk_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_afsk_rx.application_information));
        */external/afsk_rx/*(*ui*external_app*afsk_rx*);
    } > ram_external_app_afsk_rx

    .external_app_calculator : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_calculator.application_information));
        */external/calculator/*(*ui*external_app*calculator*);
    } > ram_external_app_calculator

    .external_app_font_viewer : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_font_viewer.application_information));
        */external/font_viewer/*(*ui*external_app*font_viewer*);
    } > ram_external_app_font_viewer

    .external_app_blespam : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_blespam.application_information));
        */external/blespam/*(*ui*external_app*blespam*);
    } > ram_external_app_blespam

    .external_app_analogtv : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_analogtv.application_information));
        */external/analogtv/*(*ui*external_app*analogtv*);
    } > ram_external_app_analogtv

    .external_app_nrf_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_nrf_rx.application_information));
        */external/nrf_rx/*(*ui*external_app*nrf_rx*);
    } > ram_external_app_nrf_rx

    .external_app_coasterp : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_coasterp.application_information));
        */external/coasterp/*(*ui*external_app*coasterp*);
    } > ram_external_app_coasterp

    .external_app_lge : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_lge.application_information));
        */external/lge/*(*ui*external_app*lge*);
    } > ram_external_app_lge

    .external_app_lcr : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_lcr.application_information));
        */external/lcr/*(*ui*external_app*lcr*);
    } > ram_external_app_lcr

    .external_app_jammer : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_jammer.application_information));
        */external/jammer/*(*ui*external_app*jammer*);
    } > ram_external_app_jammer

    .external_app_gpssim : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_gpssim.application_information));
        */external/gpssim/*(*ui*external_app*gpssim*);
    } > ram_external_app_gpssim

    .external_app_spainter : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_spainter.application_information));
        */external/spainter/*(*ui*external_app*spainter*);
    } > ram_external_app_spainter

    .external_app_keyfob : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_keyfob.application_information));
        */external/keyfob/*(*ui*external_app*keyfob*);
    } > ram_external_app_keyfob

    .external_app_tetris : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_tetris.application_information));
        */external/tetris/*(*ui*external_app*tetris*);
    } > ram_external_app_tetris

    .external_app_extsensors : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_extsensors.application_information));
        */external/extsensors/*(*ui*external_app*extsensors*);
    } > ram_external_app_extsensors

    .external_app_foxhunt_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_foxhunt_rx.application_information));
        */external/foxhunt/*(*ui*external_app*foxhunt_rx*);
    } > ram_external_app_foxhunt_rx

    .external_app_audio_test : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_audio_test.application_information));
        */external/audio_test/*(*ui*external_app*audio_test*);
    } > ram_external_app_audio_test

    .external_app_wardrivemap : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_wardrivemap.application_information));
        */external/wardrivemap/*(*ui*external_app*wardrivemap*);
    } > ram_external_app_wardrivemap

    .external_app_tpmsrx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_tpmsrx.application_information));
        */external/tpmsrx/*(*ui*external_app*tpmsrx*);
    } > ram_external_app_tpmsrx

    .external_app_protoview : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_protoview.application_information));
        */external/protoview/*(*ui*external_app*protoview*);
    } > ram_external_app_protoview

    .external_app_adsbtx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_adsbtx.application_information));
        */external/adsbtx/*(*ui*external_app*adsbtx*);
    } > ram_external_app_adsbtx

    .external_app_sstvtx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_sstvtx.application_information));
        */external/sstvtx/*(*ui*external_app*sstvtx*);
    } > ram_external_app_sstvtx

    .external_app_random_password : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_random_password.application_information));
        */external/random_password/*(*ui*external_app*random_password*);
    } > ram_external_app_random_password

    .external_app_acars_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_acars_rx.application_information));
        */external/acars_rx/*(*ui*external_app*acars_rx*);
    } > ram_external_app_acars_rx

    .external_app_shoppingcart_lock : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_shoppingcart_lock.application_information));
        */external/shoppingcart_lock/*(*ui*external_app*shoppingcart_lock*);
    } > ram_external_app_shoppingcart_lock

    .external_app_cvs_spam : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_cvs_spam.application_information));
        */external/cvs_spam/*(*ui*external_app*cvs_spam*);
    } > ram_external_app_cvs_spam

    .external_app_ookbrute : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_ookbrute.application_information));
        */external/ookbrute/*(*ui*external_app*ookbrute*);
    } > ram_external_app_ookbrute

    .external_app_flippertx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_flippertx.application_information));
        */external/flippertx/*(*ui*external_app*flippertx*);
    } > ram_external_app_flippertx

    .external_app_ook_editor : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_ook_editor.application_information));
        */external/ook_editor/*(*ui*external_app*ook_editor*);
    } > ram_external_app_ook_editor

    .external_app_remote : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_remote.application_information));
        */external/remote/*(*ui*external_app*remote*);
    } > ram_external_app_remote

    .external_app_mcu_temperature : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_mcu_temperature.application_information));
        */external/mcu_temperature/*(*ui*external_app*mcu_temperature*);
    } > ram_external_app_mcu_temperature

    .external_app_fmradio : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_fmradio.application_information));
        */external/fmradio/*(*ui*external_app*fmradio*);
    } > ram_external_app_fmradio

    .external_app_tuner : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_tuner.application_information));
        */external/tuner/*(*ui*external_app*tuner*);
    } > ram_external_app_tuner

    .external_app_metronome : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_metronome.application_information));
        */external/metronome/*(*ui*external_app*metronome*);
    } > ram_external_app_metronome

    .external_app_app_manager : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_app_manager.application_information));
        */external/app_manager/*(*ui*external_app*app_manager*);
    } > ram_external_app_app_manager

    .external_app_hopper : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_hopper.application_information));
        */external/hopper/*(*ui*external_app*hopper*);
    } > ram_external_app_hopper

    .external_app_antenna_length : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_antenna_length.application_information));
        */external/antenna_length/*(*ui*external_app*antenna_length*);
    } > ram_external_app_antenna_length

    .external_app_view_wav : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_view_wav.application_information));
        */external/wav_view/*(*ui*external_app*view_wav*);
    } > ram_external_app_view_wav

    .external_app_sd_wipe : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_sd_wipe.application_information));
        */external/sd_wipe/*(*ui*external_app*sd_wipe*);
    } > ram_external_app_sd_wipe

    .external_app_playlist_editor : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_playlist_editor.application_information));
        */external/playlist_editor/*(*ui*external_app*playlist_editor*);
    } > ram_external_app_playlist_editor

    .external_app_snake : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_snake.application_information));
        */external/snake/*(*ui*external_app*snake*);
    } > ram_external_app_snake

    .external_app_stopwatch : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_stopwatch.application_information));
        */external/stopwatch/*(*ui*external_app*stopwatch*);
    } > ram_external_app_stopwatch

    .external_app_wefax_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_wefax_rx.application_information));
        */external/wefax_rx/*(*ui*external_app*wefax_rx*);
    } > ram_external_app_wefax_rx

    .external_app_breakout : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_breakout.application_information));
        */external/breakout/*(*ui*external_app*breakout*);
    } > ram_external_app_breakout

    .external_app_doom : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_doom.application_information));
        */external/doom/*(*ui*external_app*doom*);
    } > ram_external_app_doom

    .external_app_debug_pmem : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_debug_pmem.application_information));
        */external/debug_pmem/*(*ui*external_app*debug_pmem*);
    } > ram_external_app_debug_pmem

    .external_app_scanner : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_scanner.application_information));
        */external/scanner/*(*ui*external_app*scanner*);
    } > ram_external_app_scanner

    .external_app_level : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_level.application_information));
        */external/level/*(*ui*external_app*level*);
    } > ram_external_app_level

    .external_app_gfxeq : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_gfxeq.application_information));
        */external/gfxeq/*(*ui*external_app*gfxeq*);
    } > ram_external_app_gfxeq

    .external_app_noaaapt_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_noaaapt_rx.application_information));
        */external/noaaapt_rx/*(*ui*external_app*noaaapt_rx*);
    } > ram_external_app_noaaapt_rx

    .external_app_detector_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_detector_rx.application_information));
        */external/detector_rx/*(*ui*external_app*detector_rx*);
    } > ram_external_app_detector_rx

    .external_app_dinogame : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_dinogame.application_information));
        */external/dinogame/*(*ui*external_app*dinogame*);
    } > ram_external_app_dinogame

    .external_app_spaceinv : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_spaceinv.application_information));
        */external/spaceinv/*(*ui*external_app*spaceinv*);
    } > ram_external_app_spaceinv

    .external_app_blackjack : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_blackjack.application_information));
        */external/blackjack/*(*ui*external_app*blackjack*);
    } > ram_external_app_blackjack

    .external_app_battleship : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_battleship.application_information));
        */external/battleship/*(*ui*external_app*battleship*);
    } > ram_external_app_battleship

    .external_app_ert : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_ert.application_information));
        */external/ert/*(*ui*external_app*ert*);
    } > ram_external_app_ert

    .external_app_epirb_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_epirb_rx.application_information));
        */external/epirb_rx/*(*ui*external_app*epirb_rx*);
    } > ram_external_app_epirb_rx

    .external_app_soundboard : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_soundboard.application_information));
        */external/soundboard/*(*ui*external_app*soundboard*);
    } > ram_external_app_soundboard

    .external_app_game2048 : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_game2048.application_information));
        */external/game2048/*(*ui*external_app*game2048*);
    } > ram_external_app_game2048

    .external_app_bht_tx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_bht_tx.application_information));
        */external/bht_tx/*(*ui*external_app*bht_tx*);
    } > ram_external_app_bht_tx

    .external_app_morse_practice : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_morse_practice.application_information));
        */external/morse_practice/*(*ui*external_app*morse_practice*);
    } > ram_external_app_morse_practice

    .external_app_adult_toys_controller : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_adult_toys_controller.application_information));
        */external/adult_toys_controller/*(*ui*external_app*adult_toys_controller*);
    } > ram_external_app_adult_toys_controller

    .external_app_flex_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_flex_rx.application_information));
        */external/flex_rx/*(*ui*external_app*flex_rx*);
    } > ram_external_app_flex_rx

    .external_app_sstvrx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_sstvrx.application_information));
        */external/sstvrx/*(*ui*external_app*sstvrx*);
    } > ram_external_app_sstvrx

    .external_app_subcarrx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_subcarrx.application_information));
        */external/subcarrx/*(*ui*external_app*subcarrx*);
    } > ram_external_app_subcarrx

    .external_app_siggen : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_siggen.application_information));
        */external/siggen/*(*ui*external_app*siggen*);
    } > ram_external_app_siggen

    .external_app_sdusb : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_sdusb.application_information));
        */external/sdusb/*(*ui*external_app*sdusb*);
    } > ram_external_app_sdusb

    .external_app_morse_radio : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_morse_radio.application_information));
        */external/morse_radio/*(*ui*external_app*morse_radio*);
    } > ram_external_app_morse_radio

    .external_app_waterfall_designer : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_waterfall_designer.application_information));
        */external/waterfall_designer/*(*ui*external_app*waterfall_designer*);
    } > ram_external_app_waterfall_designer

    .external_app_morseradiotx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_morseradiotx.application_information));
        */external/morseradiotx/*(*ui*external_app*morseradiotx*);
    } > ram_external_app_morseradiotx

    .external_app_keeloqtx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_keeloqtx.application_information));
        */external/keeloqtx/*(*ui*external_app*keeloqtx*);
    } > ram_external_app_keeloqtx

    .external_app_rtty_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_rtty_rx.application_information));
        */external/rtty_rx/*(*ui*external_app*rtty_rx*);
    } > ram_external_app_rtty_rx

    .external_app_rtty_tx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_rtty_tx.application_information));
        */external/rtty_tx/*(*ui*external_app*rtty_tx*);
    } > ram_external_app_rtty_tx

    .external_app_tpmstx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_tpmstx.application_information));
        */external/tpmstx/*(*ui*external_app*tpmstx*);
    } > ram_external_app_tpmstx

    .external_app_pocsag_tx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_pocsag_tx.application_information));
        */external/pocsag_tx/*(*ui*external_app*pocsag_tx*);
    } > ram_external_app_pocsag_tx

    .external_app_time_sink : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_time_sink.application_information));
        */external/time_sink/*(*ui*external_app*time_sink*);
    } > ram_external_app_time_sink

    .external_app_same_tx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_same_tx.application_information));
        */external/same_tx/*(*ui*external_app*same_tx*);
    } > ram_external_app_same_tx

    .external_app_kiss_tnc : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_kiss_tnc.application_information));
        */external/kiss_tnc/*(*ui*external_app*kiss_tnc*);
    } > ram_external_app_kiss_tnc

    .external_app_mdc_tx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_mdc_tx.application_information));
        */external/mdc_tx/*(*ui*external_app*mdc_tx*);
    } > ram_external_app_mdc_tx

    .external_app_epirb_tx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_epirb_tx.application_information));
        */external/epirb_tx/*(*ui*external_app*epirb_tx*);
    } > ram_external_app_epirb_tx

    .external_app_fpv_detect : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_fpv_detect.application_information));
        */external/fpv_detect/*(*ui*external_app*fpv_detect*);
    } > ram_external_app_fpv_detect

    .external_app_p25_tx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_p25_tx.application_information));
        */external/p25_tx/*(*ui*external_app*p25_tx*);
    } > ram_external_app_p25_tx

    .external_app_two_tone_pager : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_two_tone_pager.application_information));
        */external/two_tone_pager/*(*ui*external_app*two_tone_pager*);
    } > ram_external_app_two_tone_pager

    .external_app_two_tone_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_two_tone_rx.application_information));
        */external/two_tone_rx/*(*ui*external_app*two_tone_rx*);
    } > ram_external_app_two_tone_rx

    .external_app_flex_tx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_flex_tx.application_information));
        */external/flex_tx/*(*ui*external_app*flex_tx*);
    } > ram_external_app_flex_tx

    .external_app_hard_reset : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_hard_reset.application_information));
        */external/hard_reset/*(*ui*external_app*hard_reset*);
    } > ram_external_app_hard_reset

    .external_app_secplustx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_secplustx.application_information));
        */external/secplustx/*(*ui*external_app*secplustx*);
    } > ram_external_app_secplustx

    .external_app_vor_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_vor_rx.application_information));
        */external/vor_rx/*(*ui*external_app*vor_rx*);
    } > ram_external_app_vor_rx

    .external_app_vor_tx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_vor_tx.application_information));
        */external/vor_tx/*(*ui*external_app*vor_tx*);
    } > ram_external_app_vor_tx

    .external_app_signal_hunter : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_signal_hunter.application_information));
        */external/signal_hunter/*(*ui*external_app*signal_hunter*);
    } > ram_external_app_signal_hunter

    .external_app_tetra_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_tetra_rx.application_information));
        */external/tetra_rx/*(*ui*external_app*tetra_rx*);
    } > ram_external_app_tetra_rx

    .external_app_adsbrx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_adsbrx.application_information));
        *(*ui*external_app*adsbrx*);
    } > ram_external_app_adsbrx

    .external_app_ais_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_ais_rx.application_information));
        *(*ui*external_app*ais_rx*);
    } > ram_external_app_ais_rx

    .external_app_aprs_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_aprs_rx.application_information));
        *(*ui*external_app*aprs_rx*);
    } > ram_external_app_aprs_rx

    .external_app_aprs_tx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_aprs_tx.application_information));
        *(*ui*external_app*aprs_tx*);
    } > ram_external_app_aprs_tx

    .external_app_ft8_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_ft8_rx.application_information));
        */external/ft8_rx/*(*ui*external_app*ft8_rx*);
    } > ram_external_app_ft8_rx

    .external_app_rds_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_rds_rx.application_information));
        *(*ui*external_app*rds_rx*);
    } > ram_external_app_rds_rx

    .external_app_wmbus_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_wmbus_rx.application_information));
        *(*ui*external_app*wmbus_rx*);
    } > ram_external_app_wmbus_rx

    .external_app_spec_an : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_spec_an.application_information));
        */external/spec_an/*(*ui*external_app*spec_an*);
    } > ram_external_app_spec_an

    .external_app_lcd_gamma : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_lcd_gamma.application_information));
        */external/lcd_gamma/*(*ui*external_app*lcd_gamma*);
    } > ram_external_app_lcd_gamma

    .external_app_subghz_chat : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_subghz_chat.application_information));
        */external/subghz_chat/*(*ui*external_app*subghz_chat*);
    } > ram_external_app_subghz_chat

    .external_app_vdl2_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_vdl2_rx.application_information));
        */external/vdl2_rx/*(*ui*external_app*vdl2_rx*);
    } > ram_external_app_vdl2_rx

    .external_app_horus_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_horus_rx.application_information));
        */external/horus_rx/*(*ui*external_app*horus_rx*);
    } > ram_external_app_horus_rx

    .external_app_wspr_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_wspr_rx.application_information));
        */external/wspr_rx/*(*ui*external_app*wspr_rx*);
    } > ram_external_app_wspr_rx

    .external_app_fileshare : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_fileshare.application_information));
        */external/fileshare/*(*ui*external_app*fileshare*);
    } > ram_external_app_fileshare

    .external_app_dab_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_dab_rx.application_information));
        */external/dab_rx/*(*ui*external_app*dab_rx*);
    } > ram_external_app_dab_rx

    .external_app_odid_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_odid_rx.application_information));
        */external/odid_rx/*(*ui*external_app*odid_rx*);
    } > ram_external_app_odid_rx

    .external_app_gsm_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_gsm_rx.application_information));
        */external/gsm_rx/*(*ui*external_app*gsm_rx*);
    } > ram_external_app_gsm_rx

    .external_app_lte_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_lte_rx.application_information));
        */external/lte_rx/*(*ui*external_app*lte_rx*);
    } > ram_external_app_lte_rx

    .external_app_iridium_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_iridium_rx.application_information));
        */external/iridium_rx/*(*ui*external_app*iridium_rx*);
    } > ram_external_app_iridium_rx

    .external_app_nr_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_nr_rx.application_information));
        */external/nr_rx/*(*ui*external_app*nr_rx*);
    } > ram_external_app_nr_rx

    .external_app_umts_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_umts_rx.application_information));
        */external/umts_rx/*(*ui*external_app*umts_rx*);
    } > ram_external_app_umts_rx

    .external_app_wifi_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_wifi_rx.application_information));
        */external/wifi_rx/*(*ui*external_app*wifi_rx*);
    } > ram_external_app_wifi_rx

    .external_app_antplus_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_antplus_rx.application_information));
        */external/antplus_rx/*(*ui*external_app*antplus_rx*);
    } > ram_external_app_antplus_rx

    .external_app_ehs_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_ehs_rx.application_information));
        */external/ehs_rx/*(*ui*external_app*ehs_rx*);
    } > ram_external_app_ehs_rx

    .external_app_wifi_tx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_wifi_tx.application_information));
        */external/wifi_tx/*(*ui*external_app*wifi_tx*);
    } > ram_external_app_wifi_tx

    .external_app_antplus_tx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_antplus_tx.application_information));
        */external/antplus_tx/*(*ui*external_app*antplus_tx*);
    } > ram_external_app_antplus_tx

    .external_app_tv_tx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_tv_tx.application_information));
        */external/tv_tx/*(*ui*external_app*tv_tx*);
    } > ram_external_app_tv_tx

    .external_app_tempest_rx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_tempest_rx.application_information));
        */external/tempest_rx/*(*ui*external_app*tempest_rx*);
    } > ram_external_app_tempest_rx

    .external_app_gps_tx : ALIGN(4) SUBALIGN(4)
    {
        KEEP(*(.external_app.app_gps_tx.application_information));
        */external/gps_tx/*(*ui*external_app*gps_tx*);
    } > ram_external_app_gps_tx
}

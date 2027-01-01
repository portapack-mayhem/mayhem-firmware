/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2016 Furrtek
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

#ifndef __MESSAGE_H__
#define __MESSAGE_H__

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <array>
#include <functional>
#include <algorithm>

#include "baseband_packet.hpp"

#include "adsb_frame.hpp"
#include "ert_packet.hpp"
#include "pocsag_packet.hpp"
#include "flex_defs.hpp"
#include "aprs_packet.hpp"
#include "sonde_packet.hpp"
#include "tpms_packet.hpp"
#include "jammer.hpp"
#include "dsp_fir_taps.hpp"
#include "dsp_iir.hpp"
#include "fifo.hpp"
#include "spec_an_shared.hpp"
#include "gsm_defs.hpp"
#include "lte_defs.hpp"
#include "iridium_defs.hpp"
#include "nr_defs.hpp"
#include "umts_defs.hpp"
#include "wifi_defs.hpp"
#include "antplus_defs.hpp"
#include "satellite_tx_types.hpp"

#include "utility.hpp"

#include "ch.h"

class Message {
   public:
    static constexpr size_t MAX_SIZE = 512;

    enum class ID : uint32_t {
        /* Assign consecutive IDs. IDs are used to index array. */
        RSSIStatistics = 0,
        BasebandStatistics = 1,
        ChannelStatistics = 2,
        DisplayFrameSync = 3,
        AudioStatistics = 4,
        Shutdown = 5,
        TPMSPacket = 6,
        ACARSPacket = 7,
        AISPacket = 8,
        ERTPacket = 9,
        SondePacket = 10,
        UpdateSpectrum = 11,
        NBFMConfigure = 12,
        WFMConfigure = 13,
        AMConfigure = 14,
        ChannelSpectrumConfig = 15,
        SpectrumStreamingConfig = 16,
        DisplaySleep = 17,
        CaptureConfig = 18,
        CaptureThreadDone = 19,
        ReplayConfig = 20,
        ReplayThreadDone = 21,
        AFSKRxConfigure = 22,
        StatusRefresh = 23,
        SampleRateConfig = 24,
        BTLERxConfigure = 25,
        NRFRxConfigure = 26,
        TXProgress = 27,
        Retune = 28,
        TonesConfigure = 29,
        AFSKTxConfigure = 30,
        PitchRSSIConfigure = 31,
        OOKConfigure = 32,
        RDSConfigure = 33,
        AudioTXConfig = 34,
        POCSAGConfigure = 35,
        DTMFTXConfig = 36,
        ADSBConfigure = 37,
        JammerConfigure = 38,
        WidebandSpectrumConfig = 39,
        FSKConfigure = 40,
        SSTVConfigure = 41,
        SigGenConfig = 42,
        SigGenTone = 43,
        POCSAGPacket = 44,
        ADSBFrame = 45,
        AFSKData = 46,
        TestAppPacket = 47,
        RequestSignal = 48,
        FIFOData = 49,
        AudioLevelReport = 50,
        CodedSquelch = 51,
        AudioSpectrum = 52,
        APRSPacket = 53,
        APRSRxConfigure = 54,
        SpectrumPainterBufferRequestConfigure = 55,
        SpectrumPainterBufferResponseConfigure = 56,
        POCSAGStats = 57,
        FSKRxConfigure = 58,
        BlePacket = 58,
        BTLETxConfigure = 59,
        SubGhzFPRxConfigure = 60,
        WeatherData = 61,
        SubGhzDData = 62,
        GPSPosData = 63,
        OrientationData = 64,
        EnvironmentData = 65,
        AudioBeep = 66,
        PocsagTosend = 67,
        BatteryStateData = 68,
        ProtoViewData = 69,
        FreqChangeCommand = 70,
        I2CDevListChanged = 71,
        LightData = 72,
        WeFaxRxConfigure = 73,
        WeFaxRxStatusData = 74,
        WeFaxRxImageData = 75,
        WFMAMConfigure = 76,
        NoaaAptRxConfigure = 77,
        NoaaAptRxStatusData = 78,
        NoaaAptRxImageData = 79,
        FSKPacket = 80,
        EPIRBPacket = 81,
        FlexPacket = 82,
        FlexStats = 83,
        FlexConfigure = 84,
        FlexDebug = 85,
        SSTVRXConfigure = 86,
        SSTVRXProgress = 87,
        SSTVRXPhaseSlant = 88,
        SSTVRXCalibration = 89,
        SubCarData = 90,
        MorseRXData = 91,
        MorseRXfreq = 92,
        MorseRXConfig = 93,
        TXDisabled = 94,
        MorseTXConfigure = 95,
        MorseTXkey = 96,
        StreamTXConfiguration = 97,
        RTTYData = 98,
        NotificationData = 99,
        TimeSinkConfig = 100,
        EPIRBTXData = 101,
        P25TxConfigure = 102,
        ToneDetectData = 103,
        ToneDetectConfig = 104,
        FlexTosend = 105,
        EPIRBRXConfig = 106,
        VorRxConfigure = 107,
        VorRxStatusData = 108,
        VorTxConfigure = 109,
        HunterConfig = 110,
        HunterTrigger = 111,
        HunterStop = 112,
        TetraBsch = 113,
        TetraDnb = 114,
        AudioDDCConfig = 115,
        RxFs4Config = 116,
        FT8Packet = 117,
        FT8RxStatus = 118,
        RdsData = 119,
        SpecAnConfig = 120,
        SpecAnCaptured = 121,
        SpecAnSlice = 122,
        WMBusPacketMessageID = 123,
        VDL2Frame = 124,
        SubGhzChatPacket = 125,
        HorusPacket = 126,
        HorusRxStatus = 127,
        WSPRPacket = 128,
        WSPRRxStatus = 129,
        WFMStereoStatus = 130,
        WFMRdsReset = 131,
        WSPRRestart = 132,
        DabConfigure = 133,
        DabFib = 134,
        DabPad = 135,
        DabStatus = 136,
        GsmRxConfigure = 137,
        GsmCell = 138,
        GsmNeighbor = 139,
        GsmTelemetry = 140,
        LteRxConfigure = 141,
        LteCell = 142,
        LteTelemetry = 143,
        IridiumRxConfigure = 144,
        IridiumIra = 145,
        IridiumTelemetry = 146,
        NrRxConfigure = 147,
        NrCell = 148,
        NrTelemetry = 149,
        UmtsRxConfigure = 150,
        UmtsCell = 151,
        UmtsTelemetry = 152,
        WifiRxConfigure = 153,
        WifiBeacon = 154,
        AntPlusRxConfigure = 155,
        AntPlusPacket = 156,
        WifiTxConfigure = 157,
        AntPlusTxConfigure = 158,
        TvTxConfigure = 159,
        TvTxLine = 160,
        TempestConfigure = 161,
        TempestSliceReq = 162,
        GpsTxConfigure = 163,
        GpsTxSvData = 164,
        GpsTxStatus = 165,
        LrptRxStatus = 166,
        LrptRxFrame = 167,
        LrptRxBlock = 168,
        FpvRx = 169,
        SatelliteTxConfigure = 170,
        MAX
    };

    constexpr Message(
        ID id)
        : id{id} {
    }

    const ID id;
};

struct RSSIStatistics {
    uint32_t accumulator{0};
    uint8_t min{0};
    uint8_t max{0};
    uint16_t count{0};
};

class RSSIStatisticsMessage : public Message {
   public:
    constexpr RSSIStatisticsMessage(
        const RSSIStatistics& statistics)
        : Message{ID::RSSIStatistics},
          statistics{statistics} {
    }

    RSSIStatistics statistics;
};

struct BasebandStatistics {
    uint32_t idle_ticks{0};
    uint32_t main_ticks{0};
    uint32_t rssi_ticks{0};
    uint32_t baseband_ticks{0};
    bool saturation{false};
};

class BasebandStatisticsMessage : public Message {
   public:
    constexpr BasebandStatisticsMessage(
        const BasebandStatistics& statistics)
        : Message{ID::BasebandStatistics},
          statistics{statistics} {
    }

    BasebandStatistics statistics;
};

struct ChannelStatistics {
    int32_t max_db;
    size_t count;

    constexpr ChannelStatistics(
        int32_t max_db = -120,
        size_t count = 0)
        : max_db{max_db},
          count{count} {
    }
};

class ChannelStatisticsMessage : public Message {
   public:
    constexpr ChannelStatisticsMessage(
        const ChannelStatistics& statistics)
        : Message{ID::ChannelStatistics},
          statistics{statistics} {
    }

    ChannelStatistics statistics;
};

class DisplayFrameSyncMessage : public Message {
   public:
    constexpr DisplayFrameSyncMessage()
        : Message{ID::DisplayFrameSync} {
    }
};

struct AudioStatistics {
    int32_t rms_db;
    int32_t max_db;
    size_t count;

    constexpr AudioStatistics()
        : rms_db{-120},
          max_db{-120},
          count{0} {
    }

    constexpr AudioStatistics(
        int32_t rms_db,
        int32_t max_db,
        size_t count)
        : rms_db{rms_db},
          max_db{max_db},
          count{count} {
    }
};

class DisplaySleepMessage : public Message {
   public:
    constexpr DisplaySleepMessage()
        : Message{ID::DisplaySleep} {
    }
};

class StatusRefreshMessage : public Message {
   public:
    constexpr StatusRefreshMessage()
        : Message{ID::StatusRefresh} {
    }
};

class AudioStatisticsMessage : public Message {
   public:
    constexpr AudioStatisticsMessage(
        const AudioStatistics& statistics)
        : Message{ID::AudioStatistics},
          statistics{statistics} {
    }

    AudioStatistics statistics;
};

class SpectrumStreamingConfigMessage : public Message {
   public:
    enum class Mode : uint32_t {
        Stopped = 0,
        Running = 1,
    };

    constexpr SpectrumStreamingConfigMessage(
        Mode mode)
        : Message{ID::SpectrumStreamingConfig},
          mode{mode} {
    }

    Mode mode{Mode::Stopped};
};

// Application sample-rate translation, independent of PRALINE's AFE shift.
enum class RxFs4Direction : uint8_t { Down,
                                      Up };

class RxFs4ConfigMessage : public Message {
   public:
    constexpr RxFs4ConfigMessage(RxFs4Direction direction)
        : Message{ID::RxFs4Config}, direction{direction} {}

    const RxFs4Direction direction;
};

class AudioDDCConfigMessage : public Message {
   public:
    constexpr AudioDDCConfigMessage(int32_t frequency)
        : Message{ID::AudioDDCConfig},
          frequency{frequency} {
    }

    int32_t frequency{0};
};

class WidebandSpectrumConfigMessage : public Message {
   public:
    constexpr WidebandSpectrumConfigMessage(
        size_t sampling_rate,
        size_t trigger)
        : Message{ID::WidebandSpectrumConfig},
          sampling_rate{sampling_rate},
          trigger{trigger} {
    }

    size_t sampling_rate{0};
    size_t trigger{0};
};

class TimeSinkConfigMessage : public Message {
   public:
    constexpr TimeSinkConfigMessage(
        size_t sampling_rate,
        size_t trigger)
        : Message{ID::TimeSinkConfig},
          sampling_rate{sampling_rate},
          trigger{trigger} {
    }

    size_t sampling_rate{0};
    size_t trigger{0};
};

struct AudioSpectrum {
    std::array<uint8_t, 128> db{{0}};
    // uint32_t sampling_rate { 0 };
};

class AudioSpectrumMessage : public Message {
   public:
    constexpr AudioSpectrumMessage(
        AudioSpectrum* data)
        : Message{ID::AudioSpectrum},
          data{data} {
    }

    AudioSpectrum* data{nullptr};
};

struct ChannelSpectrum {
    std::array<uint8_t, 256> db{{0}};
    uint32_t sampling_rate{0};
    int32_t channel_filter_offset{0};
    int32_t channel_filter_low_frequency{0};
    int32_t channel_filter_high_frequency{0};
    int32_t channel_filter_transition{0};
};

using ChannelSpectrumFIFO = FIFO<ChannelSpectrum>;

class ChannelSpectrumConfigMessage : public Message {
   public:
    static constexpr size_t fifo_k = 2;

    constexpr ChannelSpectrumConfigMessage(
        ChannelSpectrumFIFO* fifo)
        : Message{ID::ChannelSpectrumConfig},
          fifo{fifo} {
    }

    ChannelSpectrumFIFO* fifo{nullptr};
};

class AISPacketMessage : public Message {
   public:
    constexpr AISPacketMessage(
        const baseband::Packet& packet)
        : Message{ID::AISPacket},
          packet{packet} {
    }

    baseband::Packet packet;
};

class EPIRBPacketMessage : public Message {
   public:
    constexpr EPIRBPacketMessage(
        const baseband::Packet& packet)
        : Message{ID::EPIRBPacket},
          packet{packet} {
    }

    baseband::Packet packet;
};

class EPIRBRXConfig : public Message {
   public:
    constexpr EPIRBRXConfig()
        : Message{ID::EPIRBRXConfig} {
    }
    bool spectrum_on = false;
    bool audio_on = true;
    uint8_t squelch{50};
};

/* One decoded FT8 transmission, already unpacked to text by the baseband. */
class FT8PacketMessage : public Message {
   public:
    /* Longest text an FT8 payload unpacks to: callsign[13], space, callsign[13], space,
     * report[6], terminator. */
    static constexpr size_t text_length = 35;

    constexpr FT8PacketMessage(
        const char* message_text,
        int16_t audio_frequency)
        : Message{ID::FT8Packet},
          text{},
          frequency{audio_frequency} {
        size_t i = 0;
        for (; i < text_length - 1 && message_text[i] != '\0'; i++)
            text[i] = message_text[i];
        text[i] = '\0';
    }

    char text[text_length];
    /* Audio frequency inside the 200-2500 Hz passband. Every station on the band shares
     * one dial and picks its own slot, so this is what places a decode in the passband. */
    int16_t frequency;
};

/* Sent once per 15 s slot so the UI can tell the user whether the receiver has found
 * the slot boundary; an unsynchronised FT8 receiver decodes nothing and looks identical
 * to a dead band. */
class FT8RxStatusMessage : public Message {
   public:
    enum class SyncState : uint8_t {
        Searching = 0,  // Nothing above the noise; hunting for the slot boundary
        Heard = 1,      // An FT8 transmission is in the passband but has not decoded
        Syncing = 2,    // Boundary found, walking the sub-symbol phase
        Locked = 3,     // Tracking the slot
    };

    constexpr FT8RxStatusMessage(
        SyncState sync_state,
        uint8_t decodes)
        : Message{ID::FT8RxStatus},
          state{sync_state},
          decode_count{decodes} {
    }

    SyncState state;
    uint8_t decode_count;
};

/* A Horus Binary frame that passed its CRC. The payload is passed on raw (CRC
 * included); the Horus RX app decodes the v1/v2 struct or the v3 ASN.1 content. */
class HorusPacketMessage : public Message {
   public:
    static constexpr size_t max_size = 128;

    constexpr HorusPacketMessage()
        : Message{ID::HorusPacket} {
    }

    uint8_t data[max_size]{};
    uint8_t size{0};
    uint8_t version{0};         // 1, 2 or 3
    uint8_t bits_corrected{0};  // Golay-corrected bit errors
    int16_t snr_x10{0};         // per-symbol SNR, dB * 10
    int16_t freq_hz{0};         // centre of the four tones, relative to the tuned frequency
};

/* Horus RX link state, sent twice a second. */
class HorusRxStatusMessage : public Message {
   public:
    constexpr HorusRxStatusMessage()
        : Message{ID::HorusRxStatus} {
    }

    int16_t tone_hz[4]{};     // estimated tones relative to the tuned frequency
    int16_t snr_x10{0};       // per-symbol SNR, dB * 10
    int16_t signal_x10{0};    // tone power over the spectrum noise floor, dB * 10
    bool tones_valid{false};  // four tones have been found at least once
};

class WSPRPacketMessage : public Message {
   public:
    constexpr WSPRPacketMessage(
        const char* message_callsign,
        const char* message_grid,
        int8_t message_dbm,
        int8_t message_snr_db,
        uint32_t message_start_br = 0,
        uint32_t message_session_id = 0,
        bool message_early_report = false)
        : Message{ID::WSPRPacket},
          callsign{},
          grid{},
          dbm{message_dbm},
          snr_db{message_snr_db},
          start_br{message_start_br},
          early_report{message_early_report},
          session_id{message_session_id} {
        size_t i = 0;
        for (; i < sizeof(callsign) - 1 && message_callsign[i] != '\0'; i++)
            callsign[i] = message_callsign[i];
        callsign[i] = '\0';
        for (i = 0; i < sizeof(grid) - 1 && message_grid[i] != '\0'; i++)
            grid[i] = message_grid[i];
        grid[i] = '\0';
    }

    char callsign[13];
    char grid[5];
    int8_t dbm;  // Declared transmit power, dBm.
    int8_t snr_db;
    uint32_t start_br;  // Absolute transmission-start block-row.
    bool early_report;
    /* Capture-session generation the packet was decoded in. start_br restarts
     * at 0 in every session, so (session_id, start_br) is the physical TX
     * identity; the session alone is not a station identity. */
    uint32_t session_id;
};

class WSPRRxStatusMessage : public Message {
   public:
    /* FILLING: the ring does not yet hold WSPR_RX_BLOCK_ROWS rows.
     * DECODING: a scan/decode pass is running (NOT a statement that FEC
     * succeeded). RECEIVING: the ring is full and the decode thread is idle.
     * No LOCKED/HEARD/SEARCHING wording: those mixed capture state with a
     * decoder verdict. */
    enum class SyncState : uint8_t {
        Filling = 0,
        Decoding = 1,
        Receiving = 2,
    };

    constexpr WSPRRxStatusMessage(
        SyncState sync_state,
        uint16_t message_ring_rows,
        uint32_t message_session_id = 0,
        uint16_t message_restart_ack = 0xFFFF)
        : Message{ID::WSPRRxStatus},
          state{sync_state},
          ring_rows{message_ring_rows},
          session_id{message_session_id},
          restart_ack{message_restart_ack} {
    }

    SyncState state;
    uint16_t ring_rows;  // absolute stream position % 352 (0..351)
    /* Capture-session generation this status belongs to (0 = first session of
     * the process launch). The producer increments it after an in-place reset. */
    uint32_t session_id;
    /* Request id the reset that produced session_id acknowledged; 0xFFFF when
     * no restart has been acknowledged in this process. Repeated on ordinary
     * statuses so a queue drop of the first ACK cannot wedge the UI. */
    uint16_t restart_ack;
};

class WSPRRestartMessage : public Message {
   public:
    constexpr WSPRRestartMessage(uint16_t message_request_id = 0)
        : Message{ID::WSPRRestart},
          request_id{message_request_id} {
    }

    /* Monotonic M0 request id. The M4 echoes the id it actually serviced in
     * WSPRRxStatusMessage::restart_ack; a status arriving for any other
     * reason is NOT proof that a particular restart completed. */
    uint16_t request_id;
};

class TPMSPacketMessage : public Message {
   public:
    constexpr TPMSPacketMessage(
        const tpms::SignalType signal_type,
        const baseband::Packet& packet)
        : Message{ID::TPMSPacket},
          signal_type{signal_type},
          packet{packet} {
    }

    tpms::SignalType signal_type;
    baseband::Packet packet;
};

class POCSAGPacketMessage : public Message {
   public:
    constexpr POCSAGPacketMessage(
        const pocsag::POCSAGPacket& packet)
        : Message{ID::POCSAGPacket},
          packet{packet} {
    }

    pocsag::POCSAGPacket packet;
};

class POCSAGStatsMessage : public Message {
   public:
    constexpr POCSAGStatsMessage(
        uint32_t current_bits,
        uint8_t current_frames,
        bool has_sync,
        uint16_t baud_rate)
        : Message{ID::POCSAGStats},
          current_bits{current_bits},
          current_frames{current_frames},
          has_sync{has_sync},
          baud_rate{baud_rate} {
    }

    uint32_t current_bits = 0;
    uint8_t current_frames = 0;
    bool has_sync = false;
    uint16_t baud_rate = 0;
};

class ACARSPacketMessage : public Message {
   public:
    constexpr ACARSPacketMessage()
        : Message{ID::ACARSPacket} {}
    uint8_t msg_len = 0;
    char message[250] = {0};  // contains the whole packet
    uint8_t crc[2] = {0};
    uint8_t state = 0;  // for debug
};

class ADSBFrameMessage : public Message {
   public:
    constexpr ADSBFrameMessage(
        const adsb::ADSBFrame& frame,
        const uint32_t amp)
        : Message{ID::ADSBFrame},
          frame{frame},
          amp(amp) {
    }

    adsb::ADSBFrame frame;
    uint32_t amp;
};

class AFSKDataMessage : public Message {
   public:
    constexpr AFSKDataMessage(
        const bool is_data,
        const uint32_t value)
        : Message{ID::AFSKData},
          is_data{is_data},
          value{value} {
    }

    bool is_data;
    uint32_t value;
};

struct ADV_PDU_PAYLOAD_TYPE_0_2_4_6 {
    uint8_t Data[31];
};

struct ADV_PDU_PAYLOAD_TYPE_1_3 {
    uint8_t A1[6];
};

struct ADV_PDU_PAYLOAD_TYPE_5 {
    uint8_t AdvA[6];
    uint8_t AA[4];
    uint32_t CRCInit;
    uint8_t WinSize;
    uint16_t WinOffset;
    uint16_t Interval;
    uint16_t Latency;
    uint16_t Timeout;
    uint8_t ChM[5];
    uint8_t Hop;
    uint8_t SCA;
};

struct BlePacketData {
    int max_dB;
    uint8_t type;
    uint8_t size;
    uint8_t macAddress[6];
    uint8_t data[40];
    uint8_t dataLen;
};

struct FskPacketData {
    int8_t real;
    int8_t imag;
    int max_dB;
    uint8_t data[512];
    uint16_t dataLen;
    uint64_t syncWord;
    float power;
    float frequency_offset_hz;
};

class BLEPacketMessage : public Message {
   public:
    constexpr BLEPacketMessage(
        BlePacketData* packet)
        : Message{ID::BlePacket},
          packet{packet} {
    }

    BlePacketData* packet{nullptr};
};

class FSKRxPacketMessage : public Message {
   public:
    constexpr FSKRxPacketMessage(
        FskPacketData* packet)
        : Message{ID::FSKPacket},
          packet{packet} {
    }

    FskPacketData* packet{nullptr};
};

class CodedSquelchMessage : public Message {
   public:
    constexpr CodedSquelchMessage(
        const uint32_t value)
        : Message{ID::CodedSquelch},
          value{value} {
    }

    uint32_t value;
};

class ShutdownMessage : public Message {
   public:
    constexpr ShutdownMessage()
        : Message{ID::Shutdown} {
    }
};

class ERTPacketMessage : public Message {
   public:
    constexpr ERTPacketMessage(
        const ert::Packet::Type type,
        const baseband::Packet& packet)
        : Message{ID::ERTPacket},
          type{type},
          packet{packet} {
    }

    ert::Packet::Type type;

    baseband::Packet packet;
};

class SondePacketMessage : public Message {
   public:
    constexpr SondePacketMessage(
        const sonde::Packet::Type type,
        const baseband::Packet& packet)
        : Message{ID::SondePacket},
          type{type},
          packet{packet} {
    }

    sonde::Packet::Type type;

    baseband::Packet packet;
};

class TestAppPacketMessage : public Message {
   public:
    constexpr TestAppPacketMessage(
        const baseband::Packet& packet)
        : Message{ID::TestAppPacket},
          packet{packet} {
    }

    baseband::Packet packet;
};

class UpdateSpectrumMessage : public Message {
   public:
    constexpr UpdateSpectrumMessage()
        : Message{ID::UpdateSpectrum} {
    }
};

class NBFMConfigureMessage : public Message {
   public:
    constexpr NBFMConfigureMessage(
        const fir_taps_real<24> decim_0_filter,
        const fir_taps_real<32> decim_1_filter,
        const fir_taps_real<32> channel_filter,
        const size_t channel_decimation,
        const size_t deviation,
        const iir_biquad_config_t audio_hpf_config,
        const iir_biquad_config_t audio_deemph_config,
        const uint8_t squelch_level)
        : Message{ID::NBFMConfigure},
          decim_0_filter(decim_0_filter),
          decim_1_filter(decim_1_filter),
          channel_filter(channel_filter),
          channel_decimation{channel_decimation},
          deviation{deviation},
          audio_hpf_config(audio_hpf_config),
          audio_deemph_config(audio_deemph_config),
          squelch_level(squelch_level) {
    }

    const fir_taps_real<24> decim_0_filter;
    const fir_taps_real<32> decim_1_filter;
    const fir_taps_real<32> channel_filter;
    const size_t channel_decimation;
    const size_t deviation;
    const iir_biquad_config_t audio_hpf_config;
    const iir_biquad_config_t audio_deemph_config;
    const uint8_t squelch_level;
};

class WFMConfigureMessage : public Message {
   public:
    constexpr WFMConfigureMessage(
        const fir_taps_real<24> decim_0_filter,
        const fir_taps_real<16> decim_1_filter,
        const fir_taps_real<64> audio_filter,
        const size_t deviation,
        const iir_biquad_config_t audio_hpf_config,
        const iir_biquad_config_t audio_deemph_config,
        const bool stereo = false)
        : Message{ID::WFMConfigure},
          decim_0_filter(decim_0_filter),
          decim_1_filter(decim_1_filter),
          audio_filter(audio_filter),
          deviation{deviation},
          audio_hpf_config(audio_hpf_config),
          audio_deemph_config(audio_deemph_config),
          stereo{stereo} {
    }

    const fir_taps_real<24> decim_0_filter;
    const fir_taps_real<16> decim_1_filter;
    const fir_taps_real<64> audio_filter;
    const size_t deviation;
    const iir_biquad_config_t audio_hpf_config;
    const iir_biquad_config_t audio_deemph_config;
    const bool stereo;
};

class WFMStereoStatusMessage : public Message {
   public:
    constexpr WFMStereoStatusMessage(
        const bool locked,
        const uint8_t blend_pct)
        : Message{ID::WFMStereoStatus},
          locked{locked},
          blend_pct{blend_pct} {
    }

    const bool locked;
    const uint8_t blend_pct;
};

class WFMRdsResetMessage : public Message {
   public:
    constexpr WFMRdsResetMessage(
        const uint32_t generation)
        : Message{ID::WFMRdsReset},
          generation{generation} {
    }

    const uint32_t generation;
};

class WFMAMConfigureMessage : public Message {
   public:
    constexpr WFMAMConfigureMessage(
        const fir_taps_real<24> decim_0_filter,
        const fir_taps_real<32> decim_1_filter,
        const fir_taps_real<64> audio_filter,
        const size_t deviation,
        const iir_biquad_config_t audio_hpf_config,
        const iir_biquad_config_t audio_deemph_config)
        : Message{ID::WFMAMConfigure},
          decim_0_filter(decim_0_filter),
          decim_1_filter(decim_1_filter),
          audio_filter(audio_filter),
          deviation{deviation},
          audio_hpf_config(audio_hpf_config),
          audio_deemph_config(audio_deemph_config) {
    }

    const fir_taps_real<24> decim_0_filter;
    const fir_taps_real<32> decim_1_filter;
    const fir_taps_real<64> audio_filter;
    const size_t deviation;
    const iir_biquad_config_t audio_hpf_config;
    const iir_biquad_config_t audio_deemph_config;
};

class AMConfigureMessage : public Message {
   public:
    enum class Modulation : int32_t {
        DSB = 0,
        SSB = 1,
        SSB_FM = 2,  // Added new for RX Wefax mode,  to demodulate APT signal ,FM modulated inside audio subcarrier tones, and then up broadcasted in SSB USB .
    };
    enum class Zoom_waterfall : size_t {
        ZOOM_x_1 = 1,
        ZOOM_x_2 = 2,
        ZOOM_x_3 = 4,
        ZOOM_x_4 = 8,
    };

    constexpr AMConfigureMessage(
        const fir_taps_real<24> decim_0_filter,
        const fir_taps_real<32> decim_1_filter,
        const fir_taps_real<32> decim_2_filter,
        const fir_taps_complex<64> channel_filter,
        const Modulation modulation,
        const iir_biquad_config_t audio_hpf_lpf_config,
        const size_t channel_spectrum_decimation_factor,
        const uint8_t squelch_level = 0)

        : Message{ID::AMConfigure},
          decim_0_filter(decim_0_filter),
          decim_1_filter(decim_1_filter),
          decim_2_filter(decim_2_filter),
          channel_filter(channel_filter),
          modulation{modulation},
          audio_hpf_lpf_config(audio_hpf_lpf_config),
          channel_spectrum_decimation_factor(channel_spectrum_decimation_factor),
          squelch_level(squelch_level) {
    }

    const fir_taps_real<24> decim_0_filter;
    const fir_taps_real<32> decim_1_filter;
    const fir_taps_real<32> decim_2_filter;
    const fir_taps_complex<64> channel_filter;
    const Modulation modulation;
    const iir_biquad_config_t audio_hpf_lpf_config;
    const size_t channel_spectrum_decimation_factor;
    const uint8_t squelch_level;  // AM channel-power squelch threshold (0 = off)
};

// TODO: Put this somewhere else, or at least the implementation part.
class StreamBuffer {
    uint8_t* data_;
    size_t used_;
    size_t capacity_;

   public:
    constexpr StreamBuffer(
        void* const data = nullptr,
        const size_t capacity = 0)
        : data_{static_cast<uint8_t*>(data)},
          used_{0},
          capacity_{capacity} {
    }

    size_t write(const void* p, const size_t count) {
        const auto copy_size = std::min(capacity_ - used_, count);
        memcpy(&data_[used_], p, copy_size);
        used_ += copy_size;
        return copy_size;
    }

    size_t read(void* p, const size_t count) {
        const auto copy_size = std::min(used_, count);
        memcpy(p, &data_[capacity_ - used_], copy_size);
        used_ -= copy_size;
        return copy_size;
    }

    bool is_full() const {
        return used_ >= capacity_;
    }

    bool is_empty() const {
        return used_ == 0;
    }

    void* data() const {
        return data_;
    }

    size_t size() const {
        return used_;
    }

    size_t capacity() const {
        return capacity_;
    }

    void set_size(const size_t value) {
        used_ = value;
    }

    void empty() {
        used_ = 0;
    }
};

struct CaptureConfig {
    const size_t write_size;
    const size_t buffer_count;
    uint64_t baseband_bytes_received;
    uint64_t baseband_bytes_dropped;
    FIFO<StreamBuffer*>* fifo_buffers_empty;
    FIFO<StreamBuffer*>* fifo_buffers_full;

    constexpr CaptureConfig(
        const size_t write_size,
        const size_t buffer_count)
        : write_size{write_size},
          buffer_count{buffer_count},
          baseband_bytes_received{0},
          baseband_bytes_dropped{0},
          fifo_buffers_empty{nullptr},
          fifo_buffers_full{nullptr} {
    }

    size_t dropped_percent() const {
        if (baseband_bytes_dropped == 0) {
            return 0;
        } else {
            const size_t percent = baseband_bytes_dropped * 100U / baseband_bytes_received;
            return std::max(1U, percent);
        }
    }
};

class CaptureConfigMessage : public Message {
   public:
    constexpr CaptureConfigMessage(
        CaptureConfig* const config)
        : Message{ID::CaptureConfig},
          config{config} {
    }

    CaptureConfig* const config;
};

struct ReplayConfig {
    const size_t read_size;
    const size_t buffer_count;
    uint64_t baseband_bytes_received;
    FIFO<StreamBuffer*>* fifo_buffers_empty;
    FIFO<StreamBuffer*>* fifo_buffers_full;
    // Opt-in only for native C8 direct IQ Replay. Audio/GPS default unchanged.
    const bool input_is_c8;

    constexpr ReplayConfig(
        const size_t read_size,
        const size_t buffer_count,
        bool input_is_c8 = false)
        : read_size{read_size},
          buffer_count{buffer_count},
          baseband_bytes_received{0},
          fifo_buffers_empty{nullptr},
          fifo_buffers_full{nullptr},
          input_is_c8{input_is_c8} {
    }
};

class ReplayConfigMessage : public Message {
   public:
    constexpr ReplayConfigMessage(
        ReplayConfig* const config)
        : Message{ID::ReplayConfig},
          config{config} {
    }

    ReplayConfig* const config;
};

class TXProgressMessage : public Message {
   public:
    constexpr TXProgressMessage()
        : Message{ID::TXProgress} {
    }

    uint32_t progress = 0;
    bool done = false;
};

class AFSKRxConfigureMessage : public Message {
   public:
    constexpr AFSKRxConfigureMessage(
        const uint32_t baudrate,
        const uint32_t word_length,
        const uint32_t trigger_value,
        const bool trigger_word)
        : Message{ID::AFSKRxConfigure},
          baudrate(baudrate),
          word_length(word_length),
          trigger_value(trigger_value),
          trigger_word(trigger_word) {
    }

    const uint32_t baudrate;
    const uint32_t word_length;
    const uint32_t trigger_value;
    const bool trigger_word;
};

class APRSRxConfigureMessage : public Message {
   public:
    constexpr APRSRxConfigureMessage(
        const uint32_t baudrate)
        : Message{ID::APRSRxConfigure},
          baudrate(baudrate) {
    }

    const uint32_t baudrate;
};

class BTLERxConfigureMessage : public Message {
   public:
    constexpr BTLERxConfigureMessage(
        const uint8_t channel_number)
        : Message{ID::BTLERxConfigure},
          channel_number(channel_number) {
    }
    const uint8_t channel_number;
};

class BTLETxConfigureMessage : public Message {
   public:
    constexpr BTLETxConfigureMessage(
        const uint8_t channel_number,
        char* macAddress,
        char* advertisementData,
        const uint8_t pduType)
        : Message{ID::BTLETxConfigure},
          channel_number(channel_number),
          macAddress(macAddress),
          advertisementData(advertisementData),
          pduType(pduType) {
    }
    const uint8_t channel_number;
    char* macAddress;
    char* advertisementData;
    const uint8_t pduType;
};

class NRFRxConfigureMessage : public Message {
   public:
    constexpr NRFRxConfigureMessage(
        const uint32_t baudrate,
        const uint32_t word_length,
        const uint32_t trigger_value,
        const bool trigger_word)
        : Message{ID::NRFRxConfigure},
          baudrate(baudrate),
          word_length(word_length),
          trigger_value(trigger_value),
          trigger_word(trigger_word) {
    }
    const uint32_t baudrate;
    const uint32_t word_length;
    const uint32_t trigger_value;
    const bool trigger_word;
};

class PitchRSSIConfigureMessage : public Message {
   public:
    constexpr PitchRSSIConfigureMessage(
        const bool enabled,
        const int32_t rssi)
        : Message{ID::PitchRSSIConfigure},
          enabled(enabled),
          rssi(rssi) {
    }

    const bool enabled;
    const int32_t rssi;
};

class TonesConfigureMessage : public Message {
   public:
    constexpr TonesConfigureMessage(
        const uint32_t fm_delta,
        const uint32_t pre_silence,
        const uint16_t tone_count,
        const bool dual_tone,
        const bool audio_out)
        : Message{ID::TonesConfigure},
          fm_delta(fm_delta),
          pre_silence(pre_silence),
          tone_count(tone_count),
          dual_tone(dual_tone),
          audio_out(audio_out) {
    }

    const uint32_t fm_delta;
    const uint32_t pre_silence;
    const uint16_t tone_count;
    const bool dual_tone;
    const bool audio_out;
};

class RDSConfigureMessage : public Message {
   public:
    constexpr RDSConfigureMessage(
        const uint16_t length)
        : Message{ID::RDSConfigure},
          length(length) {
    }

    const uint16_t length = 0;
};

class RetuneMessage : public Message {
   public:
    constexpr RetuneMessage()
        : Message{ID::Retune} {
    }

    int64_t freq = 0;
    uint32_t range = 0;
};

/* Oversample/Interpolation sample rate multipliers. */
enum class OversampleRate : uint8_t {
    /* Use either to indicate there's no oversampling needed. */
    None = 1,
    x1 = None,

    /* Replay-only x2; Capture's historical selection is unchanged. */
    x2 = 2,

    /* Oversample rate of 4 times the sample rate. */
    x4 = 4,

    /* Oversample rate of 8 times the sample rate. */
    x8 = 8,

    /* Oversample rate of 16 times the sample rate. */
    x16 = 16,

    /* Oversample rate of 32 times the sample rate. */
    x32 = 32,

    /* Oversample rate of 64 times the sample rate. */
    x64 = 64,
};

class SampleRateConfigMessage : public Message {
   public:
    constexpr SampleRateConfigMessage(
        uint32_t sample_rate,
        OversampleRate oversample_rate)
        : Message{ID::SampleRateConfig},
          sample_rate(sample_rate),
          oversample_rate(oversample_rate) {
    }

    const uint32_t sample_rate = 0;
    const OversampleRate oversample_rate = OversampleRate::None;
};

class AudioLevelReportMessage : public Message {
   public:
    constexpr AudioLevelReportMessage()
        : Message{ID::AudioLevelReport} {
    }

    uint32_t value = 0;
};

class AudioTXConfigMessage : public Message {
   public:
    constexpr AudioTXConfigMessage(
        const uint32_t divider,
        const float deviation_hz,
        const float audio_gain,
        const uint8_t audio_shift_bits_s16,
        const uint8_t bits_per_sample,
        const uint32_t tone_key_delta,
        const float tone_key_mix_weight,
        const bool am_enabled,
        const bool dsb_enabled,
        const bool usb_enabled,
        const bool lsb_enabled,
        const uint8_t channels = 1)
        : Message{ID::AudioTXConfig},
          divider(divider),
          deviation_hz(deviation_hz),
          audio_gain(audio_gain),
          audio_shift_bits_s16(audio_shift_bits_s16),
          bits_per_sample(bits_per_sample),
          channels(channels),
          tone_key_delta(tone_key_delta),
          tone_key_mix_weight(tone_key_mix_weight),
          am_enabled(am_enabled),
          dsb_enabled(dsb_enabled),
          usb_enabled(usb_enabled),
          lsb_enabled(lsb_enabled) {
    }

    const uint32_t divider;
    const float deviation_hz;
    const float audio_gain;
    const uint8_t audio_shift_bits_s16;
    const uint8_t bits_per_sample;
    const uint8_t channels;
    const uint32_t tone_key_delta;
    const float tone_key_mix_weight;
    const bool am_enabled;
    const bool dsb_enabled;
    const bool usb_enabled;
    const bool lsb_enabled;
};

class SigGenConfigMessage : public Message {
   public:
    constexpr SigGenConfigMessage(
        const uint32_t bw,
        const uint32_t shape,
        const uint32_t duration)
        : Message{ID::SigGenConfig},
          bw(bw),
          shape(shape),
          duration(duration) {
    }

    const uint32_t bw;
    const uint32_t shape;
    const uint32_t duration;
};

class SigGenToneMessage : public Message {
   public:
    constexpr SigGenToneMessage(
        const uint32_t tone_delta)
        : Message{ID::SigGenTone},
          tone_delta(tone_delta) {
    }

    const uint32_t tone_delta;
};

class EPIRBTXDataMessage : public Message {
   public:
    static constexpr uint8_t max_len = 32;
    constexpr EPIRBTXDataMessage()
        : Message{ID::EPIRBTXData} {
    }
    bool mode_406 = true;
    uint8_t data[max_len]{0};
    uint8_t data_len = 0;
    uint32_t pre_count = 0;
    uint32_t post_count = 0;
};

class P25TxConfigureMessage : public Message {
   public:
    constexpr P25TxConfigureMessage()
        : Message{ID::P25TxConfigure} {
    }
    uint16_t frame_length{0};
};

class AFSKTxConfigureMessage : public Message {
   public:
    constexpr AFSKTxConfigureMessage(
        const uint32_t samples_per_bit,
        const uint32_t phase_inc_mark,
        const uint32_t phase_inc_space,
        const uint8_t repeat,
        const uint32_t fm_delta,
        const uint8_t symbol_count)
        : Message{ID::AFSKTxConfigure},
          samples_per_bit(samples_per_bit),
          phase_inc_mark(phase_inc_mark),
          phase_inc_space(phase_inc_space),
          repeat(repeat),
          fm_delta(fm_delta),
          symbol_count(symbol_count) {
    }

    const uint32_t samples_per_bit;
    const uint32_t phase_inc_mark;
    const uint32_t phase_inc_space;
    const uint8_t repeat;
    const uint32_t fm_delta;
    const uint8_t symbol_count;
};

class OOKConfigureMessage : public Message {
   public:
    constexpr OOKConfigureMessage(
        const uint32_t stream_length,
        const uint32_t samples_per_bit,
        const uint8_t repeat,
        const uint32_t pause_symbols,
        const uint8_t de_bruijn_length)
        : Message{ID::OOKConfigure},
          stream_length(stream_length),
          samples_per_bit(samples_per_bit),
          repeat(repeat),
          pause_symbols(pause_symbols),
          de_bruijn_length(de_bruijn_length) {
    }

    const uint32_t stream_length;
    const uint32_t samples_per_bit;
    const uint8_t repeat;
    const uint32_t pause_symbols;
    const uint8_t de_bruijn_length;
};

class SSTVConfigureMessage : public Message {
   public:
    constexpr SSTVConfigureMessage(
        const uint8_t vis_code,
        const uint32_t pixel_duration,
        const uint8_t modulation,
        const uint32_t deviation_hz = 5000)
        : Message{ID::SSTVConfigure},
          vis_code(vis_code),
          pixel_duration(pixel_duration),
          modulation(modulation),
          deviation_hz(deviation_hz) {
    }

    const uint8_t vis_code;
    const uint32_t pixel_duration;
    const uint8_t modulation;  // sstv::sstv_modulation
    const uint32_t deviation_hz;
};

class SSTVRXConfigureMessage : public Message {
   public:
    constexpr SSTVRXConfigureMessage(
        const uint8_t code,
        const uint8_t modulation)
        : Message{ID::SSTVRXConfigure},
          code(code),
          modulation(modulation) {
    }

    const uint8_t code;
    const uint8_t modulation;  // sstv::sstv_modulation
};

class SSTVRXProgressMessage : public Message {
   public:
    constexpr SSTVRXProgressMessage(
        const uint16_t line,
        const uint16_t total_lines)
        : Message{ID::SSTVRXProgress},
          line(line),
          total_lines(total_lines) {
    }

    const uint16_t line;
    const uint16_t total_lines;
};

class SSTVRXPhaseSlantMessage : public Message {
   public:
    constexpr SSTVRXPhaseSlantMessage(
        const int16_t phase,
        const int16_t slant)
        : Message{ID::SSTVRXPhaseSlant},
          phase(phase),
          slant(slant) {
    }

    const int16_t phase;
    const int16_t slant;
};

class SSTVRXCalibrationMessage : public Message {
   public:
    constexpr SSTVRXCalibrationMessage(
        const int16_t suggested_phase,
        const int16_t suggested_slant,
        const uint16_t sync_count)
        : Message{ID::SSTVRXCalibration},
          suggested_phase(suggested_phase),
          suggested_slant(suggested_slant),
          sync_count(sync_count) {
    }

    const int16_t suggested_phase;  // Suggested phase correction in pixels
    const int16_t suggested_slant;  // Suggested slant correction in 0.1% units
    const uint16_t sync_count;      // Number of syncs analyzed
};

class FSKConfigureMessage : public Message {
   public:
    constexpr FSKConfigureMessage(
        const uint32_t stream_length,
        const uint32_t samples_per_bit,
        const uint32_t shift,
        const uint32_t progress_notice)
        : Message{ID::FSKConfigure},
          stream_length(stream_length),
          samples_per_bit(samples_per_bit),
          shift(shift),
          progress_notice(progress_notice) {
    }

    const uint32_t stream_length;
    const uint32_t samples_per_bit;
    const uint32_t shift;
    const uint32_t progress_notice;
};

class FSKRxConfigureMessage : public Message {
   public:
    constexpr FSKRxConfigureMessage(
        const uint8_t samplesPerSymbol,
        const uint32_t syncWord,
        const uint8_t syncWordLength,
        const uint32_t preamble,
        const uint8_t preambleLength,
        const uint16_t numDataBytes)
        : Message{ID::FSKRxConfigure},
          samplesPerSymbol(samplesPerSymbol),
          syncWord(syncWord),
          syncWordLength(syncWordLength),
          preamble(preamble),
          preambleLength(preambleLength),
          numDataBytes(numDataBytes) {
    }

    const uint8_t samplesPerSymbol;
    const uint32_t syncWord;
    const uint8_t syncWordLength;
    const uint32_t preamble;
    const uint8_t preambleLength;
    const uint16_t numDataBytes;
};

class POCSAGConfigureMessage : public Message {
   public:
    constexpr POCSAGConfigureMessage(int8_t baud_config = -1)
        : Message{ID::POCSAGConfigure}, baud_config(baud_config) {
    }
    int8_t baud_config;  //-1 auto, 0=512,1=1200,2=2400
};

class APRSPacketMessage : public Message {
   public:
    constexpr APRSPacketMessage(
        const aprs::APRSPacket& packet)
        : Message{ID::APRSPacket},
          packet{packet} {
    }

    aprs::APRSPacket packet;
};

class ADSBConfigureMessage : public Message {
   public:
    constexpr ADSBConfigureMessage()
        : Message{ID::ADSBConfigure} {
    }
};

class JammerConfigureMessage : public Message {
   public:
    constexpr JammerConfigureMessage(
        const bool run,
        const jammer::JammerType type,
        const uint32_t speed)
        : Message{ID::JammerConfigure},
          run(run),
          type(type),
          speed(speed) {
    }

    const bool run;
    const jammer::JammerType type;
    const uint32_t speed;
};

class DTMFTXConfigMessage : public Message {
   public:
    constexpr DTMFTXConfigMessage(
        const uint32_t bw,
        const uint32_t tone_length,
        const uint32_t pause_length)
        : Message{ID::DTMFTXConfig},
          bw(bw),
          tone_length(tone_length),
          pause_length(pause_length) {
    }

    const uint32_t bw;
    const uint32_t tone_length;
    const uint32_t pause_length;
};

// TODO: use streaming buffer instead
// TODO: rename (not only used for requests)
class RequestSignalMessage : public Message {
   public:
    enum class Signal : char {
        FillRequest = 1,
        RogerBeepRequest = 2,
        RSSIBeepRequest = 3,
        BeepStopRequest = 4,
        Squelched = 5,
    };

    constexpr RequestSignalMessage(
        Signal signal)
        : Message{ID::RequestSignal},
          signal(signal) {
    }

    Signal signal;
};

class FIFODataMessage : public Message {
   public:
    constexpr FIFODataMessage(
        const int8_t* data)
        : Message{ID::FIFOData},
          data(data) {
    }

    const int8_t* data;
};

class CaptureThreadDoneMessage : public Message {
   public:
    constexpr CaptureThreadDoneMessage(
        uint32_t error = 0)
        : Message{ID::CaptureThreadDone},
          error{error} {
    }

    uint32_t error;
};

class ReplayThreadDoneMessage : public Message {
   public:
    constexpr ReplayThreadDoneMessage(
        uint32_t return_code = 0)
        : Message{ID::ReplayThreadDone},
          return_code{return_code} {
    }

    uint32_t return_code;
};

class SpectrumPainterBufferConfigureRequestMessage : public Message {
   public:
    constexpr SpectrumPainterBufferConfigureRequestMessage(
        uint16_t width,
        uint16_t height,
        bool update,
        int32_t bw)
        : Message{ID::SpectrumPainterBufferRequestConfigure},
          width{width},
          height{height},
          update{update},
          bw{bw} {
    }

    uint16_t width;
    uint16_t height;
    bool update;
    int32_t bw;
};

using SpectrumPainterFIFO = FIFO<std::vector<uint8_t>>;
class SpectrumPainterBufferConfigureResponseMessage : public Message {
   public:
    static constexpr size_t fifo_k = 2;

    constexpr SpectrumPainterBufferConfigureResponseMessage(
        SpectrumPainterFIFO* fifo)
        : Message{ID::SpectrumPainterBufferResponseConfigure},
          fifo{fifo} {
    }

    SpectrumPainterFIFO* fifo{nullptr};
};

class SubGhzFPRxConfigureMessage : public Message {
   public:
    constexpr SubGhzFPRxConfigureMessage(uint8_t modulation = 0, uint32_t sampling_rate = 0)
        : Message{ID::SubGhzFPRxConfigure}, modulation{modulation}, sampling_rate{sampling_rate} {
    }
    uint8_t modulation = 0;  // 0 am, 1 fm
    uint32_t sampling_rate = 0;
};

class WeatherDataMessage : public Message {
   public:
    constexpr WeatherDataMessage(
        uint8_t sensorType = 0,
        uint64_t decode_data = 0xFFFFFFFF)
        : Message{ID::WeatherData},
          sensorType{sensorType},
          decode_data{decode_data} {
    }
    uint8_t sensorType = 0;
    uint64_t decode_data = 0;
    uint8_t payload_len = 0;
    uint8_t payload[32]{};  // raw frame for protocols longer than 64 bits (WS_MAX_PAYLOAD)
};

class SubGhzDDataMessage : public Message {
   public:
    constexpr SubGhzDDataMessage(
        uint8_t sensorType = 0,
        uint16_t bits = 0,
        uint64_t data = 0)
        : Message{ID::SubGhzDData},
          sensorType{sensorType},
          bits{bits},
          data{data} {
    }
    uint8_t sensorType = 0;
    uint16_t bits = 0;
    uint64_t data = 0;
};

class GPSPosDataMessage : public Message {
   public:
    constexpr GPSPosDataMessage(
        float lat = 200.0,
        float lon = 200.0,
        int32_t altitude = 0,
        int32_t speed = 0,
        uint8_t satinuse = 0)
        : Message{ID::GPSPosData},
          lat{lat},
          lon{lon},
          altitude{altitude},
          speed{speed},
          satinuse{satinuse} {
    }
    float lat = 200.0;
    float lon = 200.0;
    int32_t altitude = 0;
    int32_t speed = 0;
    uint8_t satinuse = 0;
};

class OrientationDataMessage : public Message {
   public:
    constexpr OrientationDataMessage(
        uint16_t angle = 400,
        int16_t tilt = 400)
        : Message{ID::OrientationData},
          angle{angle},
          tilt{tilt} {
    }
    uint16_t angle = 400;  //>360 -> no orientation set
    int16_t tilt = 400;
};

class EnvironmentDataMessage : public Message {
   public:
    constexpr EnvironmentDataMessage(
        float temperature = 0,
        float humidity = 0,
        float pressure = 0)
        : Message{ID::EnvironmentData},
          temperature{temperature},
          humidity{humidity},
          pressure{pressure} {
    }
    float temperature = 0;  // celsius
    float humidity = 0;     // percent (rh)
    float pressure = 0;     // hpa
};

class LightDataMessage : public Message {
   public:
    constexpr LightDataMessage(

        uint16_t light = 0)
        : Message{ID::LightData},
          light{light} {
    }
    uint16_t light = 0;  // lux
};

class AudioBeepMessage : public Message {
   public:
    constexpr AudioBeepMessage(
        uint32_t freq = 1000,
        uint32_t sample_rate = 24000,
        uint32_t duration_ms = 100)
        : Message{ID::AudioBeep},
          freq{freq},
          sample_rate{sample_rate},
          duration_ms{duration_ms} {
    }
    uint32_t freq = 1000;
    uint32_t sample_rate = 24000;
    uint32_t duration_ms = 100;
};

class PocsagTosendMessage : public Message {
   public:
    constexpr PocsagTosendMessage(
        uint16_t baud = 1200,
        uint8_t type = 2,
        char function = 'A',
        char polarity = 'S', /* 'S' = Standard (CCIR Rec. 584), 'I' = Inverted */
        uint8_t msglen = 0,
        uint8_t msg[31] = {0},
        uint64_t addr = 0)
        : Message{ID::PocsagTosend},
          baud{baud},
          type{type},
          function{function},
          polarity{polarity},
          msglen{msglen},
          addr{addr} {
        memcpy(this->msg, msg, 31);
    }
    uint16_t baud = 1200;
    uint8_t type = 2;
    char function = 'A';
    char polarity = 'S'; /* 'S' = Standard, 'I' = Inverted */
    uint8_t msglen = 0;
    uint8_t msg[31] = {0};
    uint64_t addr = 0;
};

class BatteryStateMessage : public Message {
   public:
    constexpr BatteryStateMessage(
        uint8_t valid_mask,
        uint8_t percent,
        bool on_charger,
        uint16_t voltage,
        bool battMayChanged)
        : Message{ID::BatteryStateData},
          valid_mask{valid_mask},
          percent{percent},
          on_charger{on_charger},
          voltage{voltage},
          battMayChanged{battMayChanged} {
    }
    uint8_t valid_mask = 0;
    uint8_t percent = 0;
    bool on_charger = false;
    uint16_t voltage = 0;  // mV
    bool battMayChanged = false;
};

class ProtoViewDataMessage : public Message {
   public:
    constexpr ProtoViewDataMessage()
        : Message{ID::ProtoViewData} {}
    int32_t times[100] = {0};  // positive: high, negative: low
    uint16_t timeptr = 0;
    const uint16_t maxptr = 99;
};

class FreqChangeCommandMessage : public Message {
   public:
    constexpr FreqChangeCommandMessage(int64_t freq)
        : Message{ID::FreqChangeCommand}, freq{freq} {}
    int64_t freq = 0;
};

class I2CDevListChangedMessage : public Message {
   public:
    constexpr I2CDevListChangedMessage()
        : Message{ID::I2CDevListChanged} {}
};

class WeFaxRxConfigureMessage : public Message {
   public:
    constexpr WeFaxRxConfigureMessage(uint8_t lpm, uint8_t ioc)
        : Message{ID::WeFaxRxConfigure},
          lpm{lpm},
          ioc{ioc} {
    }
    uint8_t lpm = 120;
    uint8_t ioc = 0;
};

class WeFaxRxStatusDataMessage : public Message {
   public:
    constexpr WeFaxRxStatusDataMessage(uint8_t state)
        : Message{ID::WeFaxRxStatusData},
          state{state} {
    }
    uint8_t state = 0;
};

class WeFaxRxImageDataMessage : public Message {
   public:
    constexpr WeFaxRxImageDataMessage()
        : Message{ID::WeFaxRxImageData} {}
    uint8_t image[400]{0};
    uint32_t cnt = 0;
};

class NoaaAptRxConfigureMessage : public Message {
   public:
    constexpr NoaaAptRxConfigureMessage()
        : Message{ID::NoaaAptRxConfigure} {}
};

class NoaaAptRxStatusDataMessage : public Message {
   public:
    constexpr NoaaAptRxStatusDataMessage(uint8_t state)
        : Message{ID::NoaaAptRxStatusData},
          state{state} {
    }
    uint8_t state = 0;
};

class NoaaAptRxImageDataMessage : public Message {
   public:
    constexpr NoaaAptRxImageDataMessage()
        : Message{ID::NoaaAptRxImageData} {}
    uint8_t image[400]{0};
    uint32_t cnt = 0;
};

class FlexPacketMessage : public Message {
   public:
    constexpr FlexPacketMessage(const flex::FlexPacket& packet)
        : Message{ID::FlexPacket},
          packet{packet} {
    }
    flex::FlexPacket packet;
};

class FlexStatsMessage : public Message {
   public:
    constexpr FlexStatsMessage(const flex::FlexStats& stats)
        : Message{ID::FlexStats},
          stats{stats} {
    }
    flex::FlexStats stats;
};

class FlexConfigureMessage : public Message {
   public:
    constexpr FlexConfigureMessage()
        : Message{ID::FlexConfigure} {
    }
};

class FlexDebugMessage : public Message {
   public:
    constexpr FlexDebugMessage(const uint32_t val1, const uint32_t val2, const char* msg)
        : Message{ID::FlexDebug},
          val1{val1},
          val2{val2},
          text{} {
        size_t i = 0;
        while (i < sizeof(text) - 1 && msg[i] != '\0') {
            text[i] = msg[i];
            i++;
        }
        text[i] = '\0';
    }

    uint32_t val1;
    uint32_t val2;
    char text[64];
};

class SubCarDataMessage : public Message {
   public:
    constexpr SubCarDataMessage(
        uint8_t sensorType = 0,
        uint16_t bits = 0,
        uint64_t data = 0,
        uint64_t data2 = 0)
        : Message{ID::SubCarData},
          sensorType{sensorType},
          bits{bits},
          data{data},
          data2{data2} {
    }
    uint8_t sensorType = 0;
    uint16_t bits = 0;
    uint64_t data = 0;
    uint64_t data2 = 0;
};

class MorseRXDataMessage : public Message {
   public:
    constexpr MorseRXDataMessage()
        : Message{ID::MorseRXData} {}
    int32_t state_durations[5] = {0};  // positive: high, negative: low
    uint8_t state_cnt = 0;
    bool clipped = false;
    const uint8_t maxptr = 4;
};

class MorseRXfreqMessage : public Message {
   public:
    constexpr MorseRXfreqMessage()
        : Message{ID::MorseRXfreq} {}
    uint32_t measured_frequency = 0;
};

class MorseRXConfigureMessage : public Message {
   public:
    constexpr MorseRXConfigureMessage(uint8_t mode, bool sidetone_enabled = false, uint16_t sidetone_freq = 800)
        : Message{ID::MorseRXConfig},
          mode{mode},
          sidetone_enabled{sidetone_enabled},
          sidetone_freq{sidetone_freq} {}
    uint8_t mode = 0;
    // Replace the demodulated audio with a clean keyed tone so CW is audible by
    // ear (sidetone/BFO), gated on the decoder's on/off state.
    bool sidetone_enabled = false;
    uint16_t sidetone_freq = 800;
};

class TXDisabledMessage : public Message {
   public:
    constexpr TXDisabledMessage()
        : Message{ID::TXDisabled} {
    }
};

class MorseTXConfigureMessage : public Message {
   public:
    constexpr MorseTXConfigureMessage(uint8_t modulation, uint32_t tone, float fm_delta)
        : Message{ID::MorseTXConfigure},
          modulation{modulation},
          tone{tone},
          fm_delta{fm_delta} {}

    uint8_t modulation = 0;
    uint32_t tone = 0;
    float fm_delta = 0;
};

class MorseTXkeyMessage : public Message {
   public:
    constexpr MorseTXkeyMessage(bool key_down)
        : Message{ID::MorseTXkey},
          key_down{key_down} {}
    bool key_down = false;
};

class StreamTXConfigurationMessage : public Message {
   public:
    constexpr StreamTXConfigurationMessage(uint32_t deviation, uint8_t mode)
        : Message{ID::StreamTXConfiguration},
          deviation{deviation},
          mode{mode} {}

    uint32_t deviation = 60000;  // used in 2fsk
    uint8_t mode = 0;            // am = 0, 2fsk = 1
};

/* Satellite TX: start (or stop) the proc_satellite_tx baseband (M4).
 * The bit stream is in shared_memory.bb_data, MSB first, unless a PRBS flag
 * is set. stream_length_bits = 0 stops the transmission. Anything out of
 * range is refused and the baseband stays silent. */
class SatelliteTxConfigureMessage : public Message {
   public:
    using Mod = satellite_tx::Mod;
    using Shape = satellite_tx::Shape;

    constexpr SatelliteTxConfigureMessage(
        uint32_t symbol_rate,
        uint32_t deviation,
        uint8_t mod,
        uint8_t shape,
        uint8_t flags,
        uint8_t subcarrier_ratio,
        uint32_t stream_length_bits,
        uint32_t progress_notice,
        uint16_t repeat = 1,
        uint8_t error_mode = 0,
        uint8_t error_count = 0,
        uint32_t error_threshold = 0,
        uint32_t error_seed = 0,
        uint32_t protect_bits = 0,
        int32_t doppler_offset_hz = 0,
        int16_t doppler_drift_hz_s = 0,
        uint8_t mode = 0,
        uint16_t pass_s = 0,
        uint16_t repeat_from_bits = 0)
        : Message{ID::SatelliteTxConfigure},
          symbol_rate{symbol_rate},
          deviation{deviation},
          mod{mod},
          shape{shape},
          flags{flags},
          subcarrier_ratio{subcarrier_ratio},
          stream_length_bits{stream_length_bits},
          progress_notice{progress_notice},
          repeat{repeat},
          error_mode{error_mode},
          error_count{error_count},
          error_threshold{error_threshold},
          error_seed{error_seed},
          protect_bits{protect_bits},
          doppler_offset_hz{doppler_offset_hz},
          doppler_drift_hz_s{doppler_drift_hz_s},
          mode{mode},
          pass_s{pass_s},
          repeat_from_bits{repeat_from_bits} {}

    uint32_t symbol_rate;         // Bd; with Manchester the bit rate before bi-phase
    uint32_t deviation;           // Hz for FSK and AFSK, mrad for PM
    uint8_t mod;                  // Mod
    uint8_t shape;                // Shape
    uint8_t flags;                // satellite_tx::flag
    uint8_t subcarrier_ratio;     // must be 0: PCM/PSK/PM (PM subcarrier) was removed for space
    uint32_t stream_length_bits;  // per pass; with PRBS the PRBS bits per pass
    uint32_t progress_notice;     // TXProgress every N source bits, 0 = off
    uint16_t repeat;              // play the stream this many times back to back
    uint8_t error_mode;           // satellite_tx::ErrorMode, channel bit errors for lab tests
    uint8_t error_count;          // Bits: flips, Burst: length (1-64)
    uint32_t error_threshold;     // Ber: flip when the next random number is below
    uint32_t error_seed;
    uint32_t protect_bits;       // source bits at the start of the buffer that never get errors
    int32_t doppler_offset_hz;   // Hz at the start of the burst, 0 = no Doppler
    int16_t doppler_drift_hz_s;  // Hz per second, continues over repeats
    uint8_t mode;                // satellite_tx::TxMode
    uint16_t pass_s;             // continuous: Doppler follows a pass this long, peak = doppler_offset_hz
    uint16_t repeat_from_bits;   // passes after the first start at this bit: a preamble goes out once
};

class RTTYDataMessage : public Message {
   public:
    constexpr RTTYDataMessage(uint16_t baud = 4545, uint16_t shift = 170, int16_t mark_tone = -85, int16_t space_tone = 85, uint8_t stopbits = 3, bool inverted = false)
        : Message{ID::RTTYData},
          baud(baud),
          shift(shift),
          mark_tone(mark_tone),
          space_tone(space_tone),
          inverted(inverted),
          stopbits(stopbits) {
    }
    uint8_t data[490]{0};      // 5bit data, stored on 8 bits.
    uint16_t data_len = 0;     // count of data sent
    uint16_t baud = 4545;      // /100 baud 45.45 = 4545
    uint16_t shift = 170;      // hz
    int16_t mark_tone = 0;     // for tx., hz
    int16_t space_tone = 170;  // hz
    bool inverted = false;     // for tx, if true, mark and space tones are swapped.
    uint8_t stopbits = 3;      // doubled value is stored here, so stop 2 = 1 stop bit, 3 = 1.5, 4 = 2.
    static constexpr uint16_t max_len = 490;
};

class NotificationDataMessage : public Message {
   public:
    constexpr NotificationDataMessage(const char* source_app, const char* title, const char* message, uint8_t icon = 0, uint16_t timeout = 10000)
        : Message{ID::NotificationData},
          icon(icon),
          timeout(timeout) {
        if (source_app) {
            size_t len = std::min(strlen(source_app), (size_t)19);
            memcpy(this->source_app, source_app, len);
            this->source_app[len] = '\0';
        }
        if (title) {
            size_t len = std::min(strlen(title), (size_t)49);
            memcpy(this->title, title, len);
            this->title[len] = '\0';
        }
        if (message) {
            size_t len = std::min(strlen(message), (size_t)299);
            memcpy(this->message, message, len);
            this->message[len] = '\0';
        }
    }
    char source_app[20]{0};  // source application name, null-terminated, max 19 chars + null
    char title[50]{0};       // title, null-terminated, max 49 chars + null
    char message[300]{0};    // message, null-terminated, max 299 chars + null
    uint8_t icon = 0;
    uint16_t timeout = 10000;
};

// Sent M0→M4: a tone detection event (tone ended, or periodic update while active)
class ToneDetectDataMessage : public Message {
   public:
    constexpr ToneDetectDataMessage()
        : Message{ID::ToneDetectData} {}
    uint32_t freq_hz{0};      // Dominant audio frequency in Hz (0 = silence)
    uint32_t duration_ms{0};  // How long the tone lasted in milliseconds
    bool tone_end{false};     // True = tone just ended; False = tone still active (periodic update)
};

// Sent M4→M0: configure the tone detector
class ToneDetectConfigureMessage : public Message {
   public:
    constexpr ToneDetectConfigureMessage(uint8_t squelch = 0, uint32_t ctcss_freq_x10 = 0)
        : Message{ID::ToneDetectConfig},
          squelch_level{squelch},
          ctcss_freq_x10{ctcss_freq_x10} {}
    uint8_t squelch_level{0};
    uint32_t ctcss_freq_x10{0};  // CTCSS frequency × 10 (e.g. 1000 = 100.0 Hz); 0 = None
};

class VorRxConfigureMessage : public Message {
   public:
    constexpr VorRxConfigureMessage(bool enabled = true)
        : Message{ID::VorRxConfigure},
          enabled{enabled} {
    }

    bool enabled{true};
};

class VorRxStatusDataMessage : public Message {
   public:
    constexpr VorRxStatusDataMessage(
        uint16_t phase_deg = 0,
        uint16_t radial_deg = 0,
        uint16_t reference_level = 0,
        uint16_t variable_level = 0,
        uint8_t quality = 0,
        bool valid = false,
        bool to_from = false)
        : Message{ID::VorRxStatusData},
          phase_deg{phase_deg},
          radial_deg{radial_deg},
          reference_level{reference_level},
          variable_level{variable_level},
          quality{quality},
          valid{valid},
          to_from{to_from} {
    }

    uint16_t phase_deg{0};
    uint16_t radial_deg{0};
    uint16_t reference_level{0};
    uint16_t variable_level{0};
    uint8_t quality{0};
    bool valid{false};
    bool to_from{false};
};

class VorTxConfigureMessage : public Message {
   public:
    VorTxConfigureMessage(
        uint16_t radial_deg = 0,
        bool ident_enabled = true,
        const char* ident = "",
        bool enabled = true)
        : Message{ID::VorTxConfigure},
          radial_deg{radial_deg},
          ident_enabled{ident_enabled},
          enabled{enabled} {
        size_t i = 0;
        for (; ident && ident[i] && i < sizeof(ident_text) - 1; ++i)
            ident_text[i] = ident[i];
        ident_text[i] = '\0';
    }

    uint16_t radial_deg{0};
    bool ident_enabled{true};
    bool enabled{true};
    char ident_text[8]{};  // CW identifier, null-terminated (max 7 chars)
};

class FlexTosendMessage : public Message {
   public:
    constexpr FlexTosendMessage(
        uint64_t capcode = 0,
        uint8_t type = 0,
        uint8_t msglen = 0,
        const uint8_t* msg = nullptr)
        : Message{ID::FlexTosend},
          capcode{capcode},
          type{type},
          msglen{msglen} {
        if (msg)
            memcpy(this->msg, msg, 240);
    }
    uint64_t capcode = 0;
    uint8_t type = 0;
    uint8_t msglen = 0;
    uint8_t msg[240] = {0};
};

class HunterConfigMessage : public Message {
   public:
    uint32_t energy_threshold{5000};
    uint32_t hangtime_ms{500};
    bool start{false};
    constexpr HunterConfigMessage()
        : Message{ID::HunterConfig} {}
};

class HunterTriggerMessage : public Message {
   public:
    uint32_t energy{0};
    constexpr HunterTriggerMessage()
        : Message{ID::HunterTrigger} {}
};

class HunterStopMessage : public Message {
   public:
    constexpr HunterStopMessage()
        : Message{ID::HunterStop} {}
};

struct RDSGroupMessage : public Message {
    constexpr RDSGroupMessage(
        uint16_t a,
        uint16_t b,
        uint16_t c,
        uint16_t d,
        bool c_prime,
        bool is_debug,
        uint32_t dbg_1,
        uint32_t dbg_2)
        : Message{ID::RdsData}, block_a{a}, block_b{b}, block_c{c}, block_d{d}, is_c_prime{c_prime}, is_debug{is_debug}, debug_1{dbg_1}, debug_2{dbg_2} {}

    uint16_t block_a;
    uint16_t block_b;
    uint16_t block_c;
    uint16_t block_d;
    bool is_c_prime;

    bool is_debug;
    uint32_t debug_1;
    uint32_t debug_2;
};

// One AVLC frame from VHF Data Link mode 2 (vdl2_rx), FCS checked and taken off.
struct VDL2FrameMessage : public Message {
    static constexpr size_t MAX_LENGTH = 320;

    constexpr VDL2FrameMessage()
        : Message{ID::VDL2Frame} {}

    uint16_t length{0};    // as received; the data holds at most MAX_LENGTH of it
    int16_t offset_hz{0};  // carrier offset seen at the sync
    uint8_t data[MAX_LENGTH]{};
};

// One CC1101 packet for the Sub-GHz chat (subghz_chat), CRC checked.
struct SubGhzChatPacketMessage : public Message {
    static constexpr size_t MAX_LENGTH = 60;
    // receiver noise for the app's encryption, kept up by the image at the start of bb_data
    static constexpr size_t NOISE_POOL_BYTES = 32;

    constexpr SubGhzChatPacketMessage()
        : Message{ID::SubGhzChatPacket} {}

    uint8_t length{0};
    uint8_t data[MAX_LENGTH]{};
};

namespace lrpt {
struct Shared;
}

// Meteor-M LRPT (lrpt_rx), 4 times a second. shared is the M4 buffer the frames and the
// constellation are in; it stays valid until the baseband is shut down.
struct LrptRxStatusMessage : public Message {
    static constexpr uint8_t FLAG_CARRIER = 1;
    static constexpr uint8_t FLAG_CODE = 2;
    static constexpr uint8_t FLAG_SYNC = 4;
    static constexpr uint8_t FLAG_MARKER = 8;

    constexpr LrptRxStatusMessage()
        : Message{ID::LrptRxStatus} {}

    lrpt::Shared* shared{nullptr};
    int32_t offset_hz{0};
    uint32_t frames{0};    // CADUs found
    uint32_t overruns{0};  // dropped, no free slot
    uint32_t late{0};      // 80k: deinterleaved blocks not ready in time, decoded as erasures
    uint32_t lost{0};      // 80k: blocks the M0 had not written yet, lost
    uint16_t ber_permille{0};
    uint8_t flags{0};
    uint8_t mode{0};  // lrpt::Mode running
};

// 80k: an input block is in shared->in, for the M0 to write to the card.
struct LrptRxBlockMessage : public Message {
    constexpr LrptRxBlockMessage(lrpt::Shared* shared)
        : Message{ID::LrptRxBlock}, shared{shared} {}

    lrpt::Shared* shared;
};

// A CADU is in shared->frames[slot]; the M0 clears shared->busy[slot] when done with it.
struct LrptRxFrameMessage : public Message {
    constexpr LrptRxFrameMessage(lrpt::Shared* shared, uint8_t slot)
        : Message{ID::LrptRxFrame}, shared{shared}, slot{slot} {}

    lrpt::Shared* shared;
    uint8_t slot;
};

struct TetraBurstMessage : public Message {
    constexpr TetraBurstMessage(
        const uint8_t* bits,
        bool inv,
        uint8_t err)
        : Message(Message::ID::TetraBsch),
          inverted(inv),
          sync_errors(err),
          payload{} {
        for (size_t i = 0; i < 63; i++)
            payload[i] = bits[i];
    }

    bool inverted;
    uint8_t sync_errors;

    // 500 bit
    std::array<uint8_t, 63> payload;
};

struct TetraDnbMessage : public Message {
    constexpr TetraDnbMessage(
        const uint8_t* bits,
        bool inv,
        uint8_t err,
        bool p_train)
        : Message(Message::ID::TetraDnb),
          inverted(inv),
          train_errors(err),
          is_p_train(p_train),
          payload{} {
        for (size_t i = 0; i < 54; i++)
            payload[i] = bits[i];
    }

    bool inverted;
    uint8_t train_errors;
    bool is_p_train;

    // 432 TCH type-5 bits: 216 bits before the training sequence + 216 bits after.
    std::array<uint8_t, 54> payload;
};
/* Spectrum Analyzer ******************************************************/

/* M0 -> M4, once per plan change. See spec_an_shared.hpp for the protocol. */
class SpecAnConfigMessage : public Message {
   public:
    constexpr SpecAnConfigMessage(
        spec_an::Shared* shared,
        uint32_t sampling_rate,
        uint16_t gen,
        uint8_t fft_log2n,
        uint16_t avg_blocks,
        int16_t bin_first,
        uint16_t bins_per_slice,
        uint16_t slices,
        uint64_t px_per_bin_num,
        uint64_t px_per_bin_den,
        spec_an::Window window,
        spec_an::Detector detector)
        : Message{ID::SpecAnConfig},
          shared{shared},
          sampling_rate{sampling_rate},
          gen{gen},
          fft_log2n{fft_log2n},
          avg_blocks{avg_blocks},
          bin_first{bin_first},
          bins_per_slice{bins_per_slice},
          slices{slices},
          px_per_bin_num{px_per_bin_num},
          px_per_bin_den{px_per_bin_den},
          window{window},
          detector{detector} {
    }

    spec_an::Shared* shared;
    uint32_t sampling_rate;
    uint16_t gen;
    uint8_t fft_log2n;
    uint16_t avg_blocks;     /* FFTs power-averaged per slice */
    int16_t bin_first;       /* natural FFT bin of a slice's first bin, mod N */
    uint16_t bins_per_slice; /* K: slice s covers global bins [s*K, (s+1)*K) */
    uint16_t slices;
    /* Display pixels per FFT bin, as a ratio: fs * (points - 1) / (N * span). */
    uint64_t px_per_bin_num;
    uint64_t px_per_bin_den;
    spec_an::Window window;
    spec_an::Detector detector;
};

/* M4 -> M0: samples for request `seq` are in, the tuner is free. */
class SpecAnCapturedMessage : public Message {
   public:
    constexpr SpecAnCapturedMessage(uint16_t gen, uint32_t seq)
        : Message{ID::SpecAnCaptured},
          gen{gen},
          seq{seq} {
    }

    uint16_t gen;
    uint32_t seq;
};

/* M4 -> M0: display points [px_begin, px_end) of pix[sweep & 1] are final. */
class SpecAnSliceMessage : public Message {
   public:
    constexpr SpecAnSliceMessage(
        uint16_t gen,
        uint16_t slice,
        uint8_t sweep,
        bool last,
        uint16_t px_begin,
        uint16_t px_end)
        : Message{ID::SpecAnSlice},
          gen{gen},
          slice{slice},
          sweep{sweep},
          last{last},
          px_begin{px_begin},
          px_end{px_end} {
    }

    uint16_t gen;
    uint16_t slice;
    uint8_t sweep; /* req_sweep of the capture; pix[sweep & 1] holds the points */
    bool last;
    uint16_t px_begin;
    uint16_t px_end;
};

struct WMBusPacketMessage : public Message {
    constexpr WMBusPacketMessage()
        : Message{ID::WMBusPacketMessageID} {}

    uint16_t length = 0;
    uint8_t data[500] = {0};
};

/* DAB/DAB+ receiver messages. The M4 runs demodulation, FEC and the codec; the
 * M0 runs FIG parsing, the service database and the UI. Only control, FIB and
 * PAD bytes and status cross; PCM stays on the M4. Over the 2 KB queue, FIBs
 * are 12 x 32 bytes per 96 ms frame (~4 kB/s) and PAD a few kB/s. */

/* size_cu 0 means FIC only: acquire and decode the ensemble, no audio. */
struct DabConfigureMessage : public Message {
    constexpr DabConfigureMessage(
        uint16_t start_cu,
        uint16_t size_cu,
        uint8_t protection_level,
        bool protection_option_b,
        bool is_dab_plus,
        uint32_t carrier_hz,
        bool restart = false)
        : Message(Message::ID::DabConfigure),
          start_cu(start_cu),
          size_cu(size_cu),
          protection_level(protection_level),
          protection_option_b(protection_option_b),
          is_dab_plus(is_dab_plus),
          restart(restart),
          carrier_hz(carrier_hz) {
    }

    uint16_t start_cu;
    uint16_t size_cu;
    uint8_t protection_level;
    bool protection_option_b;
    bool is_dab_plus;
    /* Re-acquire from a null hunt: the block was retuned or the lock is lost. */
    bool restart;
    /* Block centre, 0 if unknown. One crystal clocks tuner and sampler, so the
     * measured carrier offset as a fraction of this is the sample clock's. */
    uint32_t carrier_hz;
};

/* A FIB that passed its CRC. */
struct DabFibMessage : public Message {
    constexpr DabFibMessage(const uint8_t* bytes)
        : Message(Message::ID::DabFib),
          payload{} {
        for (size_t i = 0; i < 32; i++)
            payload[i] = bytes[i];
    }

    std::array<uint8_t, 32> payload;
};

/* Lifted out before decoding, so DLS and slideshow survive when the codec
 * tier cannot play the audio. */
struct DabPadMessage : public Message {
    static constexpr size_t max_payload = 128;

    constexpr DabPadMessage(const uint8_t* bytes, uint8_t length)
        : Message(Message::ID::DabPad),
          length(length),
          payload{} {
        for (size_t i = 0; i < length && i < max_payload; i++)
            payload[i] = bytes[i];
    }

    uint8_t length;
    std::array<uint8_t, max_payload> payload;
};

/* Once per 96 ms frame, and once a frame's worth of samples while hunting. */
struct DabStatusMessage : public Message {
    enum class Sync : uint8_t {
        Searching = 0,
        Locked = 2,
    };

    constexpr DabStatusMessage(
        Sync sync,
        uint8_t fib_errors,
        uint16_t constellation_r4,
        uint16_t null_dip_ratio,
        uint16_t msc_state,
        uint8_t units_decoded,
        uint8_t audio_dry)
        : Message(Message::ID::DabStatus),
          sync(sync),
          fib_errors(fib_errors),
          constellation_r4(constellation_r4),
          null_dip_ratio(null_dip_ratio),
          msc_state(msc_state),
          units_decoded(units_decoded),
          audio_dry(audio_dry) {}

    Sync sync;
    uint8_t fib_errors;         // failed FIBs out of the 12 in this frame
    uint16_t constellation_r4;  // FIC DQPSK tightness, thousandths: noise ~20, good 600+
    uint16_t null_dip_ratio;    // reference power over null power, (S+N)/N
    /* Bit 0 a subchannel runs, bit 1 DAB+, bit 2 its audio is a format the
     * decoder cannot play, bits 4-10 its size in CU, bits 11-15 its start /
     * 32: a change means a new station. */
    uint16_t msc_state;
    uint8_t units_decoded;  // audio units decoded since the last report
    uint8_t audio_dry;      // audio DMA transfers concealed since the last report
};

struct GsmRxConfigureMessage : public Message {
    constexpr GsmRxConfigureMessage(
        uint32_t carrier_hz = 935000000u,
        int8_t squelch_dbm = -108,
        uint16_t tune_gen = 0u,
        bool reset_sync = true)
        : Message(Message::ID::GsmRxConfigure),
          carrier_hz(carrier_hz),
          tune_gen(tune_gen),
          squelch_dbm(squelch_dbm),
          reset_sync(reset_sync) {}

    uint32_t carrier_hz;
    uint16_t tune_gen;
    int8_t squelch_dbm;
    bool reset_sync;
};

struct GsmCellMessage : public Message {
    constexpr GsmCellMessage(
        const gsm::CellInfo& info = {},
        uint16_t tune_gen = 0u)
        : Message(Message::ID::GsmCell),
          info(info),
          tune_gen(tune_gen) {}

    gsm::CellInfo info;
    uint16_t tune_gen;
};

struct GsmNeighborMessage : public Message {
    constexpr GsmNeighborMessage(
        const gsm::NeighborList& neighbors = {},
        uint16_t tune_gen = 0u)
        : Message(Message::ID::GsmNeighbor),
          neighbors(neighbors),
          tune_gen(tune_gen) {}

    gsm::NeighborList neighbors;
    uint16_t tune_gen;
};

struct GsmTelemetryMessage : public Message {
    constexpr GsmTelemetryMessage(
        gsm::SyncState sync_state = gsm::SyncState::Searching,
        int8_t rssi_dbm = -120,
        int8_t snr_db = 0,
        int16_t cfo_hz = 0,
        uint8_t bsic = 0,
        uint32_t frame_number = 0,
        uint16_t corr_quality = 0,
        uint16_t tune_gen = 0,
        bool signal_present = false)
        : Message(Message::ID::GsmTelemetry),
          frame_number(frame_number),
          cfo_hz(cfo_hz),
          corr_quality(corr_quality),
          tune_gen(tune_gen),
          sync_state(sync_state),
          rssi_dbm(rssi_dbm),
          snr_db(snr_db),
          bsic(bsic),
          signal_present(signal_present) {}

    uint32_t frame_number;
    int16_t cfo_hz;
    uint16_t corr_quality;
    uint16_t tune_gen;
    gsm::SyncState sync_state;
    int8_t rssi_dbm;
    int8_t snr_db;
    uint8_t bsic;
    bool signal_present;
};

struct LteRxConfigureMessage : public Message {
    constexpr LteRxConfigureMessage(
        uint32_t carrier_hz = 791000000u,
        int8_t squelch_dbm = -108,
        uint16_t tune_gen = 0u,
        bool reset_sync = true)
        : Message(Message::ID::LteRxConfigure),
          carrier_hz(carrier_hz),
          tune_gen(tune_gen),
          squelch_dbm(squelch_dbm),
          reset_sync(reset_sync) {}

    uint32_t carrier_hz;
    uint16_t tune_gen;
    int8_t squelch_dbm;
    bool reset_sync;
};

struct LteCellMessage : public Message {
    constexpr LteCellMessage(
        const lte::CellInfo& info = {},
        uint16_t tune_gen = 0u)
        : Message(Message::ID::LteCell),
          info(info),
          tune_gen(tune_gen) {}

    lte::CellInfo info;
    uint16_t tune_gen;
};

struct LteTelemetryMessage : public Message {
    constexpr LteTelemetryMessage(
        lte::SyncState sync_state = lte::SyncState::Searching,
        int8_t rssi_dbm = -120,
        int16_t rsrp_dbm = -140,
        int8_t rsrq_db = -20,
        int8_t snr_db = 0,
        int16_t cfo_hz = 0,
        uint16_t pci = 0u,
        uint16_t sfn = 0u,
        uint16_t pss_quality = 0u,
        uint16_t tune_gen = 0u,
        bool signal_present = false)
        : Message(Message::ID::LteTelemetry),
          cfo_hz(cfo_hz),
          rsrp_dbm(rsrp_dbm),
          pci(pci),
          sfn(sfn),
          pss_quality(pss_quality),
          tune_gen(tune_gen),
          sync_state(sync_state),
          rssi_dbm(rssi_dbm),
          rsrq_db(rsrq_db),
          snr_db(snr_db),
          signal_present(signal_present) {}

    int16_t cfo_hz;
    int16_t rsrp_dbm;
    uint16_t pci;
    uint16_t sfn;
    uint16_t pss_quality;
    uint16_t tune_gen;
    lte::SyncState sync_state;
    int8_t rssi_dbm;
    int8_t rsrq_db;
    int8_t snr_db;
    bool signal_present;
};

struct IridiumRxConfigureMessage : public Message {
    constexpr IridiumRxConfigureMessage(
        int8_t squelch_dbm = -108,
        uint16_t tune_gen = 0u,
        bool reset_sync = true)
        : Message(Message::ID::IridiumRxConfigure),
          tune_gen(tune_gen),
          squelch_dbm(squelch_dbm),
          reset_sync(reset_sync) {}

    uint16_t tune_gen;
    int8_t squelch_dbm;
    bool reset_sync;
};

struct IridiumIraMessage : public Message {
    constexpr IridiumIraMessage(
        const iridium::IraPacket& pkt = {},
        uint16_t tune_gen = 0u)
        : Message(Message::ID::IridiumIra),
          pkt(pkt),
          tune_gen(tune_gen) {}

    iridium::IraPacket pkt;
    uint16_t tune_gen;
};

struct IridiumTelemetryMessage : public Message {
    constexpr IridiumTelemetryMessage(
        int32_t last_doppler_hz = 0,
        uint16_t bursts_seen = 0u,
        uint16_t ira_decoded = 0u,
        uint16_t tune_gen = 0u,
        int8_t rssi_dbm = -120,
        int8_t peak_rssi_dbm = -120)
        : Message(Message::ID::IridiumTelemetry),
          last_doppler_hz(last_doppler_hz),
          bursts_seen(bursts_seen),
          ira_decoded(ira_decoded),
          tune_gen(tune_gen),
          rssi_dbm(rssi_dbm),
          peak_rssi_dbm(peak_rssi_dbm) {}

    int32_t last_doppler_hz;
    uint16_t bursts_seen;
    uint16_t ira_decoded;
    uint16_t tune_gen;
    int8_t rssi_dbm;
    int8_t peak_rssi_dbm;
};

struct NrRxConfigureMessage : public Message {
    constexpr NrRxConfigureMessage(
        uint32_t carrier_hz = 3501120000u,
        uint8_t scs_khz = 30u,
        int8_t squelch_dbm = -108,
        uint16_t tune_gen = 0u,
        bool reset_sync = true)
        : Message(Message::ID::NrRxConfigure),
          carrier_hz(carrier_hz),
          tune_gen(tune_gen),
          scs_khz(scs_khz),
          squelch_dbm(squelch_dbm),
          reset_sync(reset_sync) {}

    uint32_t carrier_hz;
    uint16_t tune_gen;
    uint8_t scs_khz;
    int8_t squelch_dbm;
    bool reset_sync;
};

struct NrCellMessage : public Message {
    constexpr NrCellMessage(
        const nr::CellInfo& info = {},
        uint16_t tune_gen = 0u)
        : Message(Message::ID::NrCell),
          info(info),
          tune_gen(tune_gen) {}

    nr::CellInfo info;
    uint16_t tune_gen;
};

struct NrTelemetryMessage : public Message {
    constexpr NrTelemetryMessage(
        nr::SyncState sync_state = nr::SyncState::Searching,
        int8_t rssi_dbm = -120,
        int16_t rsrp_dbm = -140,
        int8_t rsrq_db = -20,
        int8_t snr_db = 0,
        int16_t cfo_hz = 0,
        uint16_t pci = 0u,
        uint16_t sfn = 0u,
        uint16_t pss_quality = 0u,
        uint16_t tune_gen = 0u,
        uint8_t ssb_index = 0u,
        bool signal_present = false)
        : Message(Message::ID::NrTelemetry),
          cfo_hz(cfo_hz),
          rsrp_dbm(rsrp_dbm),
          pci(pci),
          sfn(sfn),
          pss_quality(pss_quality),
          tune_gen(tune_gen),
          sync_state(sync_state),
          rssi_dbm(rssi_dbm),
          rsrq_db(rsrq_db),
          snr_db(snr_db),
          ssb_index(ssb_index),
          signal_present(signal_present) {}

    int16_t cfo_hz;
    int16_t rsrp_dbm;
    uint16_t pci;
    uint16_t sfn;
    uint16_t pss_quality;
    uint16_t tune_gen;
    nr::SyncState sync_state;
    int8_t rssi_dbm;
    int8_t rsrq_db;
    int8_t snr_db;
    uint8_t ssb_index;
    bool signal_present;
};

struct UmtsRxConfigureMessage : public Message {
    constexpr UmtsRxConfigureMessage(
        uint32_t carrier_hz = 2112400000u,
        int8_t squelch_dbm = -112,
        uint16_t tune_gen = 0u,
        bool reset_sync = true)
        : Message(Message::ID::UmtsRxConfigure),
          carrier_hz(carrier_hz),
          tune_gen(tune_gen),
          squelch_dbm(squelch_dbm),
          reset_sync(reset_sync) {}

    uint32_t carrier_hz;
    uint16_t tune_gen;
    int8_t squelch_dbm;
    bool reset_sync;
};

struct UmtsCellMessage : public Message {
    constexpr UmtsCellMessage(
        const umts::CellInfo& info = {},
        uint16_t tune_gen = 0u)
        : Message(Message::ID::UmtsCell),
          info(info),
          tune_gen(tune_gen) {}

    umts::CellInfo info;
    uint16_t tune_gen;
};

struct UmtsTelemetryMessage : public Message {
    constexpr UmtsTelemetryMessage(
        umts::SyncState sync_state = umts::SyncState::Searching,
        int8_t rssi_dbm = -120,
        int16_t rscp_dbm = -140,
        int8_t ecio_db = -24,
        int8_t snr_db = 0,
        int16_t cfo_hz = 0,
        uint16_t psc = 0u,
        uint16_t sfn = 0u,
        uint16_t psch_quality = 0u,
        uint16_t tune_gen = 0u,
        bool signal_present = false)
        : Message(Message::ID::UmtsTelemetry),
          cfo_hz(cfo_hz),
          rscp_dbm(rscp_dbm),
          psc(psc),
          sfn(sfn),
          psch_quality(psch_quality),
          tune_gen(tune_gen),
          sync_state(sync_state),
          rssi_dbm(rssi_dbm),
          ecio_db(ecio_db),
          snr_db(snr_db),
          signal_present(signal_present) {}

    int16_t cfo_hz;
    int16_t rscp_dbm;
    uint16_t psc;
    uint16_t sfn;
    uint16_t psch_quality;
    uint16_t tune_gen;
    umts::SyncState sync_state;
    int8_t rssi_dbm;
    int8_t ecio_db;
    int8_t snr_db;
    bool signal_present;
};

struct WifiRxConfigureMessage : public Message {
    constexpr WifiRxConfigureMessage(
        uint16_t tune_gen = 0u,
        uint8_t rx_channel = 1u,
        bool reset_sync = true)
        : Message(Message::ID::WifiRxConfigure),
          tune_gen(tune_gen),
          rx_channel(rx_channel),
          reset_sync(reset_sync) {}

    uint16_t tune_gen;
    uint8_t rx_channel;
    bool reset_sync;
};

struct WifiBeaconMessage : public Message {
    constexpr WifiBeaconMessage(
        const wifi::BeaconPacket& pkt = {},
        uint16_t tune_gen = 0u)
        : Message(Message::ID::WifiBeacon),
          pkt(pkt),
          tune_gen(tune_gen) {}

    wifi::BeaconPacket pkt;
    uint16_t tune_gen;
};

struct AntPlusRxConfigureMessage : public Message {
    constexpr AntPlusRxConfigureMessage(
        uint16_t tune_gen = 0u,
        bool reset_sync = true)
        : Message(Message::ID::AntPlusRxConfigure),
          tune_gen(tune_gen),
          reset_sync(reset_sync) {}

    uint16_t tune_gen;
    bool reset_sync;
};

struct AntPlusPacketMessage : public Message {
    constexpr AntPlusPacketMessage(
        const antplus::Packet& pkt = {},
        uint16_t tune_gen = 0u)
        : Message(Message::ID::AntPlusPacket),
          pkt(pkt),
          tune_gen(tune_gen) {}

    antplus::Packet pkt;
    uint16_t tune_gen;
};

struct WifiTxConfigureMessage : public Message {
    constexpr WifiTxConfigureMessage()
        : Message(Message::ID::WifiTxConfigure) {}

    char ssid[33]{};
    uint8_t bssid[6]{};
    uint8_t ssid_len{0u};
    uint8_t channel{1u};
    wifi::Security security{wifi::Security::Wpa2Psk};
    bool tx_enable{false};
};

struct AntPlusTxConfigureMessage : public Message {
    constexpr AntPlusTxConfigureMessage()
        : Message(Message::ID::AntPlusTxConfigure) {}

    uint16_t device_id{12345u};
    uint16_t mfr_id{1u};
    uint16_t val1{72u};
    uint16_t val2{85u};
    int16_t temp_x10{220};
    uint8_t device_type{antplus::kDevHrm};
    uint8_t battery_pct{85u};
    bool tx_enable{false};
};

struct TvTxConfigureMessage : public Message {
    constexpr TvTxConfigureMessage()
        : Message(Message::ID::TvTxConfigure) {}

    uint8_t standard{0u};
    uint8_t color_mode{1u};
    uint8_t test_bars{1u};
    bool tx_enable{false};
};

struct TvTxLineMessage : public Message {
    constexpr TvTxLineMessage()
        : Message(Message::ID::TvTxLine) {}

    uint8_t row{0u};
    uint8_t has_uv{0u};
};

struct TempestConfigureMessage : public Message {
    constexpr TempestConfigureMessage()
        : Message(Message::ID::TempestConfigure) {}

    uint32_t x_step{0u};
    uint32_t y_line_step{0u};
    uint8_t avg_shift{2u};
    uint8_t x_shift{0u};
    uint8_t y_shift{0u};
    bool invert{false};
    bool clear_fb{false};
    bool reset_scan{false};
};

struct TempestSliceReqMessage : public Message {
    constexpr TempestSliceReqMessage()
        : Message(Message::ID::TempestSliceReq) {}

    uint8_t slice_idx{0u};
};

struct GpsTxSvPayload {
    int32_t m0_sc;
    int32_t omega0_sc;
    int32_t i0_sc;
    uint32_t sf_words[5][10];
    uint8_t prn;
    uint8_t pad[3];
};

struct GpsTxConfigureMessage : public Message {
    constexpr GpsTxConfigureMessage()
        : Message(Message::ID::GpsTxConfigure) {}

    int64_t user_x_mm{0};
    int64_t user_y_mm{0};
    int64_t user_z_mm{0};
    uint8_t num_svs{5u};
    bool tx_enable{false};
};

struct GpsTxSvDataMessage : public Message {
    constexpr GpsTxSvDataMessage()
        : Message(Message::ID::GpsTxSvData) {}

    uint8_t sv_idx{0u};
};

struct GpsTxStatusMessage : public Message {
    constexpr GpsTxStatusMessage()
        : Message(Message::ID::GpsTxStatus) {}

    uint32_t tow_s{0u};
    int16_t doppler_hz[5]{};
    uint8_t active_svs{0u};
    uint8_t sf_num{1u};
};

// Analog FPV video (external app fpv_rx). One id for both directions: each core
// only ever receives the other's kind.

// M0 -> M4
class FpvRxConfigureMessage : public Message {
   public:
    constexpr FpvRxConfigureMessage(uint8_t polarity = 0, uint8_t layout = 0, uint8_t colour = 0)
        : Message{ID::FpvRx}, polarity{polarity}, layout{layout}, colour{colour} {}

    uint8_t polarity;  // 0 = find out, 1 = as received, 2 = turned over
    uint8_t layout;    // which picture: one of FpvRxRows' kinds
    uint8_t colour;    // 1 = send each row's colour along, where the signal has it
};

// Rows of the picture on their way from the M4 to the screen: a ring in the
// M4's memory with one writer (the M4, head) and one reader (the M0, tail).
// A row that finds the ring full is not written, and the screen keeps what it
// showed there.
//   kind 0: the small picture, 240 x 180, for the upright screen.
//   kind 1: the wide picture, 304 x 240, for the screen turned on its side: a
//           row of it is a column of the screen. kind 2 is the same with each
//           row written from its end, for the screen turned the other way.
struct FpvRxRows {
    static constexpr uint32_t small_width = 240;
    static constexpr uint32_t small_height = 180;
    static constexpr uint32_t wide_width = 304;
    static constexpr uint32_t wide_height = 240;
    static constexpr uint32_t colour_bytes = 72;  // 36 cells of U and V: see fpv_colour.hpp
    static constexpr uint32_t row_bytes = wide_width + colour_bytes;
    static constexpr uint32_t slots = 32;  // a power of two
    static constexpr uint8_t kind_picture = 0x03;
    static constexpr uint8_t kind_colour = 0x80;  // the row's colour follows its pixels, at wide_width

    volatile uint32_t head;            // rows written so far
    volatile uint32_t tail;            // rows taken so far
    uint8_t y[slots];                  // where each row goes, 0 = top
    uint8_t kind[slots];               // and of which picture it is (kind_picture), with kind_colour
    uint8_t pixels[slots][row_bytes];  // grey, 0 = black; then the colour
};

// M4 -> M0: rows are waiting. Every few rows it comes bare; once per picture,
// or ten times a second without one, it also carries the figures.
class FpvRxFrameMessage : public Message {
   public:
    constexpr FpvRxFrameMessage(FpvRxRows* rows = nullptr)
        : Message{ID::FpvRx}, rows{rows} {}

    FpvRxRows* rows;
    uint8_t figures{0};       // the fields below are filled in
    uint8_t picture{0};       // a field that was drawn from its first line has just ended
    uint16_t field_lines{0};  // lines in the field: 262/263 NTSC, 312/313 PAL
    uint16_t dropped{0};      // sample buffers the M4 missed since the last figures
    uint8_t standard{0};      // 0 = no field sync, 1 = NTSC, 2 = PAL
    uint8_t inverted{0};      // the signal is being read upside down (sync at the high end)
    uint8_t line_lock{0};     // lines placed by their own sync pulse, percent
    uint8_t load{0};          // M4 time spent decoding, percent
    uint8_t load_peak{0};     // the slowest buffer, percent of the time one buffer has
    uint8_t colour{0};        // how much of the signal's colour is shown, percent (0: none, or switched off)
    int16_t mid{0};           // with a picture: the middle of its swing, sync tip to white, against the tuned
                              // frequency, kHz, sync counted as the low end
    // What is on the channel, measured since the last figures:
    uint32_t power{0};    // mean I^2 + Q^2, times 16
    int32_t fm_cross{0};  // sums over neighbouring samples a, b of Im and Re of conj(a) * b:
    int32_t fm_dot{0};    // their angle is the signal's mean frequency, pi = half the sampling rate
};

#endif /*__MESSAGE_H__*/

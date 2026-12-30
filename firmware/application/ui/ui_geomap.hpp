/*
 * Copyright (C) 2015 Jared Boone, ShareBrained Technology, Inc.
 * Copyright (C) 2017 Furrtek
 * Copyright (C) 2024 Mark Thompson
 * Copyright (C) 2026 Dmytro Onyshko
 * Copyright (C) 2026 Khanfar
 * Copyright (C) 2026 gullradriel, Nilorea Studio Inc.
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

#ifndef __GEOMAP_H__
#define __GEOMAP_H__

#include "ui.hpp"
#include "file.hpp"
#include "ui_navigation.hpp"
#include "bmpfile.hpp"
#include "mathdef.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <inttypes.h>
#include "portapack.hpp"

namespace ui {

#define MAX_MAP_ZOOM_IN 4000
#define MAX_MAP_ZOOM_OUT 15
#define MAP_ZOOM_RESOLUTION_LIMIT 10  // Max zoom-in to show map;

#define INVALID_LAT_LON 200
#define INVALID_ANGLE 400

#define GEOMAP_BANNER_HEIGHT (3 * 16)

#define TILE_SIZE 256

enum GeoMapMode {
    DISPLAY,
    PROMPT
};

struct GeoPoint {
   public:
    float x{0};
    float y{0};
};

struct GeoMarker {
   public:
    float lat{0};
    float lon{0};
    uint16_t angle{0};
    std::string tag{""};
    Color color{Color::blue()};

    GeoMarker& operator=(const GeoMarker& rhs) {
        lat = rhs.lat;
        lon = rhs.lon;
        angle = rhs.angle;
        tag = rhs.tag;
        color = rhs.color;
        return *this;
    }
};

class BMPFileCache {
   public:
    struct Slot {
        BMPFile bmp{};
        int32_t x{};
        int32_t y{};
        int32_t z{};
        uint16_t last_used{};
        bool used{false};
    };

    BMPFileCache(Slot* slots, size_t count)
        : slots_(slots), count_(count) {
    }

    BMPFileCache(const BMPFileCache&) = delete;
    BMPFileCache& operator=(const BMPFileCache&) = delete;

    // Slots own their BMP files and close them on destruction. This borrowed
    // view must not access slots that may already have been destroyed.

    BMPFile* get(const int32_t z, const int32_t x, const int32_t y) {
        // Cache hit.
        for (size_t i = 0; i < count_; ++i) {
            auto& slot = slots_[i];
            if (slot.used && slot.x == x && slot.y == y && slot.z == z) {
                slot.last_used = next_stamp();
                return &slot.bmp;
            }
        }

        // Select free slot first, otherwise LRU slot.
        Slot* target = nullptr;
        uint16_t oldest = 0xFFFFu;
        for (size_t i = 0; i < count_; ++i) {
            auto& slot = slots_[i];
            if (!slot.used) {
                target = &slot;
                break;
            }
            if (!target || slot.last_used < oldest) {
                oldest = slot.last_used;
                target = &slot;
            }
        }

        if (!target) {
            return nullptr;
        }

        if (target->used) {
            target->bmp.close();
            target->used = false;
        }

        // OSM tile path convention: <base>/<z>/<x>/<y>.bmp
        char path_buffer[64];
        snprintf(path_buffer, sizeof(path_buffer), "/OSM/%" PRId32 "/%" PRId32 "/%" PRId32 ".bmp", z, x, y);

        if (!target->bmp.open(path_buffer, true)) {
            target->bmp.close();
            return nullptr;
        }

        target->x = x;
        target->y = y;
        target->z = z;
        target->last_used = next_stamp();
        target->used = true;
        return &target->bmp;
    }

    void clear() {
        for (size_t i = 0; i < count_; ++i) {
            auto& slot = slots_[i];
            if (slot.used) {
                slot.bmp.close();
                slot.used = false;
            }
        }
    }

   private:
    friend class GeoMapBase;

    void bind_storage(Slot* slots, size_t count) {
        slots_ = slots;
        count_ = count;
    }

    uint16_t next_stamp() {
        if (++stamp_ == 0) {
            uint16_t v = 1;
            for (size_t i = 0; i < count_; ++i) {
                auto& slot = slots_[i];
                if (slot.used) {
                    slot.last_used = v++;
                }
            }
            stamp_ = v;
        }
        return stamp_;
    }
    Slot* slots_;
    size_t count_;
    uint16_t stamp_{0};
};

// A degrees/minutes/seconds sub-field whose encoder turns are handed to the owning
// GeoPos instead of being applied locally. GeoPos keeps the coordinate as a signed
// arcsecond value, so panning stays continuous across 0 - including the (-1, 0) band
// along the equator and the Greenwich meridian that a magnitude field cannot cross on
// its own (see issue #3317). The field still displays an unsigned magnitude; the sign
// lives in the hemisphere field next to it.
class GeoPosField : public NumberField {
   public:
    using NumberField::NumberField;

    std::function<void(int32_t)> on_delta{};

    bool on_encoder(const EncoderEvent delta) override {
        if (on_delta) {
            on_delta(delta);
            return true;
        }
        return NumberField::on_encoder(delta);
    }
};

class GeoPos : public View {
   public:
    enum alt_unit {
        FEET = 0,
        METERS,
        COG  // course over ground in degrees (marine targets, issue #2784)
    };
    enum spd_unit {
        NONE = 0,
        MPH,
        KMPH,
        KNOTS,
        SOG,  // speed over ground in knots (marine targets, issue #2784)
        HIDDEN = 255
    };

    std::function<void(int32_t, float, float, int32_t)> on_change{};

    GeoPos(const Point pos, const alt_unit altitude_unit, const spd_unit speed_unit);

    void focus() override;

    void set_read_only(bool v);
    void set_altitude(int32_t altitude);
    void set_speed(int32_t speed);
    void set_lat(float lat);
    void set_lon(float lon);
    int32_t altitude();
    int32_t speed();
    void hide_altandspeed();
    float lat();
    float lon();

    void set_report_change(bool v);

   private:
    // Signed arcsecond view of the DMS fields. The encoder handlers work on these so a
    // turn moves the coordinate along the number line, flipping the hemisphere and
    // reflecting the magnitude when it crosses 0 (issue #3317).
    static constexpr int32_t lat_arcsecond_limit = 90 * 3600;
    static constexpr int32_t lon_arcsecond_limit = 180 * 3600;
    int32_t lat_arcseconds();
    int32_t lon_arcseconds();
    void set_lat_arcseconds(int32_t arcseconds);
    void set_lon_arcseconds(int32_t arcseconds);
    void adjust_lat(int32_t arcsecond_delta);
    void adjust_lon(int32_t arcsecond_delta);
    void report_position();

    bool read_only{false};
    bool report_change{true};
    alt_unit altitude_unit_{};
    spd_unit speed_unit_{};

    Labels labels_position{
        {{1 * 8, 1 * 16}, "Lat:    \xB0  '  \"", Theme::getInstance()->fg_light->foreground},  // 0xB0 is degree ° symbol in our 8x16 font
        {{1 * 8, 2 * 16}, "Lon:    \xB0  '  \"", Theme::getInstance()->fg_light->foreground},
    };
    // Kept separate from the Lat/Lon labels so the altitude row's caption can switch
    // to "CoG:" for marine targets without re-declaring the coordinate labels (#2784).
    Labels label_alt_position{
        {{1 * 8, UI_POS_Y(0)}, "Alt:", Theme::getInstance()->fg_light->foreground},
    };
    Labels label_spd_position{
        {{15 * 8, UI_POS_Y(0)}, "Spd:", Theme::getInstance()->fg_light->foreground},
    };
    NumberField field_altitude{
        {6 * 8, UI_POS_Y(0)},
        5,
        {-1000, 50000},
        250,
        ' '};

    NumberField field_speed{
        {19 * 8, UI_POS_Y(0)},
        4,
        {0, 5000},
        1,
        ' '};
    Text text_alt_unit{
        {12 * 8, UI_POS_Y(0), 2 * 8, 16},
        ""};
    Text text_speed_unit{
        {25 * 8, UI_POS_Y(0), 5 * 8, 16},
        ""};

    // Sign is held by the hemisphere field, not by the degrees field: an
    // int32_t degrees field has no negative zero, so a coordinate in
    // (-1, 0) could not otherwise be represented (see issue #3234).
    OptionsField field_lat_hemisphere{
        {5 * 8, 1 * 16},
        1,
        {{"N", 0},
         {"S", 1}}};
    GeoPosField field_lat_degrees{
        {6 * 8, 1 * 16},
        3,
        {0, 90},
        1,
        ' ',
        false};
    GeoPosField field_lat_minutes{
        {10 * 8, 1 * 16},
        2,
        {0, 59},
        1,
        ' ',
        true};
    GeoPosField field_lat_seconds{
        {13 * 8, 1 * 16},
        2,
        {0, 59},
        1,
        ' ',
        true};
    Text text_lat_decimal{
        {17 * 8, 1 * 16, 13 * 8, 1 * 16},
        ""};

    OptionsField field_lon_hemisphere{
        {5 * 8, 2 * 16},
        1,
        {{"E", 0},
         {"W", 1}}};
    GeoPosField field_lon_degrees{
        {6 * 8, 2 * 16},
        3,
        {0, 180},
        1,
        ' ',
        false};
    GeoPosField field_lon_minutes{
        {10 * 8, 2 * 16},
        2,
        {0, 59},
        1,
        ' ',
        true};
    GeoPosField field_lon_seconds{
        {13 * 8, 2 * 16},
        2,
        {0, 59},
        1,
        ' ',
        true};
    Text text_lon_decimal{
        {17 * 8, 2 * 16, 13 * 8, 1 * 16},
        ""};
};

enum MapMarkerStored {
    MARKER_NOT_STORED,
    MARKER_STORED,
    MARKER_LIST_FULL
};

enum MapType {
    MAP_TYPE_OSM,
    MAP_TYPE_BIN
};

// Rendering and navigation share one implementation, independent of storage size.
class GeoMapBase : public Widget {
   public:
    GeoMapBase(Rect parent_rect, BMPFileCache::Slot* tiles, size_t tile_count, GeoMarker* markers, size_t marker_count);

    std::function<void(float, float, bool)> on_move{};

    GeoMapBase(const GeoMapBase&) = delete;
    GeoMapBase& operator=(const GeoMapBase&) = delete;

    void paint(Painter& painter) override;

    bool on_touch(const TouchEvent event) override;
    bool on_encoder(const EncoderEvent delta) override;
    bool on_key(const KeyEvent key) override;  // arrow keys pan the view (when the map has focus)
    bool on_keyboard(const KeyboardEvent event) override;

    void update_my_position(float lat, float lon, int32_t altitude);
    void update_my_orientation(uint16_t angle, bool refresh = false);

    bool init();
    void set_mode(GeoMapMode mode);
    void set_manual_panning(bool v);
    bool manual_panning();
    void move(const float lon, const float lat);
    void set_tag(std::string new_tag) {
        tag_ = new_tag;
    }
    MapType get_map_type();

    void set_angle(uint16_t new_angle) {
        angle_ = new_angle;
    }

    bool map_file_opened() { return map_opened; }

    void set_hide_center_marker(bool hide) {
        hide_center_marker_ = hide;
    }
    bool hide_center_marker() { return hide_center_marker_; }

    /* Pan the view by a screen-pixel delta (drag the map following the finger). */
    void pan(int dx, int dy);

    static bool is_valid_lat_lon(float lat, float lon) {
        return std::isfinite(lat) && std::isfinite(lon) &&
               lat >= -90.0f && lat <= 90.0f &&
               lon >= -180.0f && lon <= 180.0f;
    }

    /* The followed item's real position. Normally it sits under the centre marker, but
     * while the user free-pans (manual_panning) the centre marker is replaced by the pan
     * crosshair, so this is drawn at its geo position instead - otherwise the followed
     * station/aircraft/sonde would vanish the moment you pan away from centre. */
    void set_tracked_marker(float lat, float lon, uint16_t angle) {
        if (!is_valid_lat_lon(lat, lon))
            return;
        // While free-panning the marker is drawn at its geo position; if it moves or its
        // label changes (e.g. ADS-B sets the callsign via update_tag() first), the map
        // under its old pixels must be repainted or it leaves a trail (paint() only clears
        // the background when redraw_map is set).
        if (manual_panning_ && has_tracked_marker_ &&
            (tracked_marker_.lat != lat || tracked_marker_.lon != lon ||
             tracked_marker_.angle != angle || tracked_marker_.tag != tag_))
            redraw_map = true;
        tracked_marker_.lat = lat;
        tracked_marker_.lon = lon;
        tracked_marker_.angle = angle;
        tracked_marker_.tag = tag_;
        tracked_marker_.color = Color::red();
        has_tracked_marker_ = true;
    }

    void clear_markers();
    MapMarkerStored store_marker(GeoMarker& marker);

    /* Reads the given .bin map instead of /ADSB/world_map.bin. Call before init(). An
     * app that picks its own map wants that map, so this also turns the OSM tiles off. */
    void set_map_file(const std::filesystem::path& path);

    /* Screen position of a coordinate, relative to the widget's top-left corner. May be
     * outside the widget when the coordinate is off the visible part of the map. */
    ui::Point geo_to_pixel(float lat, float lon);

    /* Redraws the whole map on the next paint, for callers that draw over it. */
    void refresh();

    /* Zoom level as used by on_encoder(): 1 is one map pixel per screen pixel, n > 1
     * magnifies n times and -n shows n map pixels per screen pixel (0 and -1 are not
     * used). set_zoom() takes any value on that scale. */
    int16_t zoom() const { return map_zoom; }
    void set_zoom(int16_t zoom);

    float center_lat() const { return lat_; }
    float center_lon() const { return lon_; }

   protected:
    explicit GeoMapBase(Rect parent_rect);
    // Called once by GeoMap after its embedded arrays have been constructed.
    void bind_storage(BMPFileCache::Slot* tiles, size_t tile_count, GeoMarker* markers, size_t marker_count);

   private:
    void update_zoom();
    void read_map_line(int32_t seek_x, int32_t seek_y, ui::Dim width);
    void draw_scale(Painter& painter);
    ui::Point item_rect_pixel(GeoMarker& item);
    GeoPoint lat_lon_to_map_pixel(float lat, float lon);
    void draw_marker_item(Painter& painter, GeoMarker& item, const Color color, const Color fontColor = Color::white(), const Color backColor = Color::black());
    void draw_marker(Painter& painter, const ui::Point itemPoint, const uint16_t itemAngle, const std::string& itemTag, const Color color = Color::red(), const Color fontColor = Color::white(), const Color backColor = Color::black());
    void draw_markers(Painter& painter);
    void draw_mypos(Painter& painter);
    void draw_bearing(const Point origin, const uint16_t angle, uint32_t size, const Color color);
    void draw_map_grid(ui::Rect r);
    void draw_switcher(Painter& painter);
    void map_read_line_bin(ui::Color* buffer, uint16_t pixels);
    // open street map related
    uint8_t find_osm_file_tile();
    void set_osm_max_zoom(bool changeboth = false);
    bool draw_osm_file(int zoom, int tile_x, int tile_y, int relative_x, int relative_y);
    int lon2tile(double lon, int zoom);
    int lat2tile(double lat, int zoom);
    double lon_to_pixel_x_tile(double lon, int zoom);
    double lat_to_pixel_y_tile(double lat, int zoom);
    double tile_pixel_x_to_lon(int x, int zoom);
    double tile_pixel_y_to_lat(int y, int zoom);

    std::vector<ui::Color> map_line_buffer{};

    uint8_t map_osm_zoom{5};
    uint8_t map_osm_real_zoom{5};
    double viewport_top_left_px = 0;
    double viewport_top_left_py = 0;

    bool manual_panning_{false};
    bool hide_center_marker_{false};
    GeoMapMode mode_{};
    File map_file{};
    std::filesystem::path map_file_path{};
    BMPFileCache bmp_cache;
    bool map_opened{};
    bool map_visible{};
    uint16_t map_width{}, map_height{};
    int32_t map_center_x{}, map_center_y{};
    int16_t map_zoom{1};

    float lon_ratio{}, lat_ratio{};
    double map_bottom{};
    double map_world_lon{};
    double map_offset{};
    float x_pos{}, y_pos{};
    float prev_x_pos{32767.0f}, prev_y_pos{32767.0f};
    float lat_{};
    float lon_{};
    float zoom_pixel_offset{0.0f};
    float pixels_per_km{};
    uint16_t angle_{};
    std::string tag_{};

    // The followed item, drawn at its geo position while free-panning (see set_tracked_marker).
    GeoMarker tracked_marker_{};
    bool has_tracked_marker_{false};

    // the portapack's position data ( for example injected from serial )
    GeoMarker my_pos{INVALID_LAT_LON, INVALID_LAT_LON, INVALID_ANGLE, ""};  // lat, lon, angle, tag
    int32_t my_altitude{0};

    int markerListLen{0};
    GeoMarker* markerList;
    size_t marker_capacity_;
    bool redraw_map{true};
    bool use_osm{false};
    bool has_osm{false};
};

// Existing clients keep embedded storage with their original capacities.
class GeoMap : public GeoMapBase {
   public:
    static constexpr size_t TileCacheSlots = 9;
    static constexpr int NumMarkerListElements = 30;

    explicit GeoMap(Rect parent_rect);

   private:
    std::array<BMPFileCache::Slot, TileCacheSlots> tiles_{};
    std::array<GeoMarker, NumMarkerListElements> markers_{};
};

class GeoMapView : public View {
   public:
    GeoMapView(
        NavigationView& nav,
        const std::string& tag,
        int32_t altitude,
        GeoPos::alt_unit altitude_unit,
        GeoPos::spd_unit speed_unit,
        float lat,
        float lon,
        uint16_t angle,
        const std::function<void(void)> on_close = nullptr);
    GeoMapView(NavigationView& nav,
               int32_t altitude,
               GeoPos::alt_unit altitude_unit,
               GeoPos::spd_unit speed_unit,
               float lat,
               float lon,
               const std::function<void(int32_t, float, float, int32_t)> on_done);
    ~GeoMapView();

    GeoMapView(const GeoMapView&) = delete;
    GeoMapView(GeoMapView&&) = delete;
    GeoMapView& operator=(const GeoMapView&) = delete;
    GeoMapView& operator=(GeoMapView&&) = delete;

    void focus() override;

    void update_position(float lat, float lon, uint16_t angle, int32_t altitude, int32_t speed = 0);
    void update_my_position(float lat, float lon, int32_t altitude);
    void update_my_orientation(uint16_t angle, bool refresh = false);

    MapType get_map_type();

    std::string title() const override { return "Map view"; };

    void clear_markers();
    MapMarkerStored store_marker(GeoMarker& marker);

    void update_tag(const std::string tag);

   private:
    NavigationView& nav_;

    void setup();

    const std::function<void(int32_t, float, float, int32_t)> on_done{};
    GeoMapMode mode_{};
    int32_t altitude_{};
    int32_t speed_{};
    GeoPos::alt_unit altitude_unit_{};
    GeoPos::spd_unit speed_unit_{};
    float lat_{};
    float lon_{};
    uint16_t angle_{};
    std::function<void(void)> on_close_{nullptr};

    GeoPos geopos{
        {0, 0},
        altitude_unit_,
        speed_unit_};

    GeoMap geomap{
        {0, GEOMAP_BANNER_HEIGHT, screen_width, screen_height - 16 - GEOMAP_BANNER_HEIGHT}};

    Button button_ok{
        {screen_width - 15 * 8, 0, 15 * 8, 1 * 16},
        "OK"};
};

} /* namespace ui */

#endif

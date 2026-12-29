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

#include "ui_geomap.hpp"
#include "portapack.hpp"
#include <algorithm>
#include <cstring>
#include <stdio.h>
#include <string_view>
using namespace portapack;
#include "string_format.hpp"
#include "complex.hpp"
#include "ui_font_fixed_5x8.hpp"
#include "file_path.hpp"

namespace ui {
GeoPos::GeoPos(
    const Point pos,
    const alt_unit altitude_unit,
    const spd_unit speed_unit)
    : altitude_unit_(altitude_unit), speed_unit_(speed_unit) {
    set_parent_rect({pos, {screen_width, UI_POS_HEIGHT(3)}});

    add_children({&labels_position,
                  &label_alt_position,
                  &label_spd_position,
                  &field_altitude,
                  &field_speed,
                  &text_alt_unit,
                  &text_speed_unit,
                  &field_lat_hemisphere,
                  &field_lat_degrees,
                  &field_lat_minutes,
                  &field_lat_seconds,
                  &text_lat_decimal,
                  &field_lon_hemisphere,
                  &field_lon_degrees,
                  &field_lon_minutes,
                  &field_lon_seconds,
                  &text_lon_decimal});

    // Defaults
    set_altitude(0);
    set_speed(0);
    set_lat(0);
    set_lon(0);

    const auto changed_fn = [this](int32_t) {
        report_position();
    };

    const auto changed_hemisphere_fn = [this](size_t, OptionsField::value_t) {
        report_position();
    };

    field_altitude.on_change = changed_fn;
    field_speed.on_change = changed_fn;
    field_lat_hemisphere.on_change = changed_hemisphere_fn;
    field_lon_hemisphere.on_change = changed_hemisphere_fn;
    field_lat_degrees.on_change = changed_fn;
    field_lat_minutes.on_change = changed_fn;
    field_lat_seconds.on_change = changed_fn;
    field_lon_degrees.on_change = changed_fn;
    field_lon_minutes.on_change = changed_fn;
    field_lon_seconds.on_change = changed_fn;

    // Route each DMS field's encoder through the signed arcsecond model so a turn moves
    // the coordinate along the number line and crosses 0 correctly (issue #3317). One
    // second is the base unit; minutes and degrees step by 60 and 3600 of it.
    field_lat_degrees.on_delta = [this](int32_t d) { adjust_lat(d * 3600); };
    field_lat_minutes.on_delta = [this](int32_t d) { adjust_lat(d * 60); };
    field_lat_seconds.on_delta = [this](int32_t d) { adjust_lat(d); };
    field_lon_degrees.on_delta = [this](int32_t d) { adjust_lon(d * 3600); };
    field_lon_minutes.on_delta = [this](int32_t d) { adjust_lon(d * 60); };
    field_lon_seconds.on_delta = [this](int32_t d) { adjust_lon(d); };

    // The altitude field doubles as course over ground for marine targets: the label
    // and unit follow the unit kind, so callers just pass COG/SOG (issue #2784).
    switch (altitude_unit_) {
        case COG:
            text_alt_unit.set("\xB0");  // 0xB0 is degree ° in the 8x16 font (as used by the Lat/Lon labels)
            label_alt_position.change_label(0, "CoG:");
            break;
        case METERS:
            text_alt_unit.set("m");
            break;
        default:  // FEET
            text_alt_unit.set("ft");
            break;
    }

    if (speed_unit_ == KMPH) text_speed_unit.set("kmph");
    if (speed_unit_ == MPH) text_speed_unit.set("mph");
    if (speed_unit_ == KNOTS) text_speed_unit.set("knots");
    if (speed_unit_ == SOG) {
        text_speed_unit.set("knots");
        label_spd_position.change_label(0, "SoG:");
    }
    if (speed_unit_ == HIDDEN) {
        text_speed_unit.hidden(true);
        label_spd_position.hidden(true);
        field_speed.hidden(true);
    }
}

void GeoPos::set_read_only(bool v) {
    // only setting altitude to read-only (allow manual panning via lat/lon fields)
    field_altitude.set_focusable(!v);
    field_speed.set_focusable(!v);
}

// Stupid hack to avoid an event loop
void GeoPos::set_report_change(bool v) {
    report_change = v;
}

void GeoPos::focus() {
    if (field_altitude.focusable())
        field_altitude.focus();
    else
        field_lat_degrees.focus();
}

void GeoPos::hide_altandspeed() {
    // Color altitude grey to indicate it's not updated in manual panning mode
    field_altitude.set_style(Theme::getInstance()->fg_medium);
    field_speed.set_style(Theme::getInstance()->fg_medium);
}

void GeoPos::set_altitude(int32_t altitude) {
    field_altitude.set_value(altitude, true, false);
}
void GeoPos::set_speed(int32_t speed) {
    field_speed.set_value(speed, true, false);
}

void GeoPos::set_lat(float lat) {
    if (!std::isfinite(lat) || lat < -90.0f || lat > 90.0f)
        return;
    bool south = lat < 0;
    float magnitude = south ? -lat : lat;
    field_lat_hemisphere.set_by_value(south ? 1 : 0);
    field_lat_degrees.set_value((int32_t)magnitude);
    field_lat_minutes.set_value((uint32_t)(magnitude * 60) % 60);
    field_lat_seconds.set_value((uint32_t)(magnitude * 3600) % 60);
}

void GeoPos::set_lon(float lon) {
    if (!std::isfinite(lon) || lon < -180.0f || lon > 180.0f)
        return;
    bool west = lon < 0;
    float magnitude = west ? -lon : lon;
    field_lon_hemisphere.set_by_value(west ? 1 : 0);
    field_lon_degrees.set_value((int32_t)magnitude);
    field_lon_minutes.set_value((uint32_t)(magnitude * 60) % 60);
    field_lon_seconds.set_value((uint32_t)(magnitude * 3600) % 60);
}

float GeoPos::lat() {
    float magnitude = field_lat_degrees.value() + (field_lat_minutes.value() / 60.0) + (field_lat_seconds.value() / 3600.0);
    return (field_lat_hemisphere.selected_index_value() != 0) ? -magnitude : magnitude;
};

float GeoPos::lon() {
    float magnitude = field_lon_degrees.value() + (field_lon_minutes.value() / 60.0) + (field_lon_seconds.value() / 3600.0);
    return (field_lon_hemisphere.selected_index_value() != 0) ? -magnitude : magnitude;
};

int32_t GeoPos::lat_arcseconds() {
    int32_t magnitude = field_lat_degrees.value() * 3600 + field_lat_minutes.value() * 60 + field_lat_seconds.value();
    return (field_lat_hemisphere.selected_index_value() != 0) ? -magnitude : magnitude;
}

int32_t GeoPos::lon_arcseconds() {
    int32_t magnitude = field_lon_degrees.value() * 3600 + field_lon_minutes.value() * 60 + field_lon_seconds.value();
    return (field_lon_hemisphere.selected_index_value() != 0) ? -magnitude : magnitude;
}

void GeoPos::set_lat_arcseconds(int32_t arcseconds) {
    if (arcseconds > lat_arcsecond_limit) arcseconds = lat_arcsecond_limit;
    if (arcseconds < -lat_arcsecond_limit) arcseconds = -lat_arcsecond_limit;
    bool south = arcseconds < 0;
    int32_t magnitude = south ? -arcseconds : arcseconds;
    field_lat_hemisphere.set_by_value(south ? 1 : 0);
    field_lat_degrees.set_value(magnitude / 3600);
    field_lat_minutes.set_value((magnitude / 60) % 60);
    field_lat_seconds.set_value(magnitude % 60);
}

void GeoPos::set_lon_arcseconds(int32_t arcseconds) {
    if (arcseconds > lon_arcsecond_limit) arcseconds = lon_arcsecond_limit;
    if (arcseconds < -lon_arcsecond_limit) arcseconds = -lon_arcsecond_limit;
    bool west = arcseconds < 0;
    int32_t magnitude = west ? -arcseconds : arcseconds;
    field_lon_hemisphere.set_by_value(west ? 1 : 0);
    field_lon_degrees.set_value(magnitude / 3600);
    field_lon_minutes.set_value((magnitude / 60) % 60);
    field_lon_seconds.set_value(magnitude % 60);
}

// Rewrite the fields from a single signed value so a hemisphere flip and the magnitude
// reflection happen together. report_change is held off while the four fields settle,
// then the final position is reported once.
void GeoPos::adjust_lat(int32_t arcsecond_delta) {
    const int32_t old_arcseconds = lat_arcseconds();
    bool previous = report_change;
    report_change = false;
    set_lat_arcseconds(old_arcseconds + arcsecond_delta);
    report_change = previous;
    if (lat_arcseconds() != old_arcseconds)
        report_position();
}

void GeoPos::adjust_lon(int32_t arcsecond_delta) {
    const int32_t old_arcseconds = lon_arcseconds();
    bool previous = report_change;
    report_change = false;
    set_lon_arcseconds(old_arcseconds + arcsecond_delta);
    report_change = previous;
    if (lon_arcseconds() != old_arcseconds)
        report_position();
}

void GeoPos::report_position() {
    // Convert degrees/minutes/seconds fields to decimal (floating point) lat/lon degree
    float lat_value = lat();
    float lon_value = lon();

    text_lat_decimal.set(to_string_decimal(lat_value, 5));
    text_lon_decimal.set(to_string_decimal(lon_value, 5));

    if (on_change && report_change)
        on_change(altitude(), lat_value, lon_value, speed());
}

int32_t GeoPos::altitude() {
    return field_altitude.value();
};

int32_t GeoPos::speed() {
    return field_speed.value();
};

GeoMap::GeoMap(Rect parent_rect)
    : GeoMapBase{parent_rect} {
    bind_storage(tiles_.data(), tiles_.size(), markers_.data(), markers_.size());
}

GeoMapBase::GeoMapBase(Rect parent_rect)
    : GeoMapBase{parent_rect, nullptr, 0, nullptr, 0} {
}

void GeoMapBase::bind_storage(BMPFileCache::Slot* tiles, size_t tile_count, GeoMarker* markers, size_t marker_count) {
    bmp_cache.bind_storage(tiles, tile_count);
    markerList = markers;
    marker_capacity_ = marker_count;
}

GeoMapBase::GeoMapBase(
    Rect parent_rect,
    BMPFileCache::Slot* tiles,
    size_t tile_count,
    GeoMarker* markers,
    size_t marker_count)
    : Widget{parent_rect}, bmp_cache{tiles, tile_count}, markerListLen(0), markerList{markers}, marker_capacity_{marker_count} {
    has_osm = use_osm = find_osm_file_tile();
}

bool GeoMapBase::on_encoder(const EncoderEvent delta) {
    // Valid map_zoom values are -2 to -MAX_MAP_ZOOM_OUT, and +1 to +MAX_MAP_ZOOM_IN (values of 0 and -1 are not permitted)
    if (delta > 0) {
        if (map_zoom < MAX_MAP_ZOOM_IN) {
            if (map_zoom == -2) {
                map_zoom = 1;
            } else {
                // zoom in faster after exceeding the map resolution limit
                map_zoom += (map_zoom >= MAP_ZOOM_RESOLUTION_LIMIT) ? map_zoom : 1;
            }
        }
        map_osm_zoom++;
        if (has_osm) set_osm_max_zoom(true);
    } else if (delta < 0) {
        if (map_zoom > -MAX_MAP_ZOOM_OUT) {
            if (map_zoom == 1) {
                map_zoom = -2;
            } else {
                if (map_zoom > MAP_ZOOM_RESOLUTION_LIMIT)
                    map_zoom /= 2;
                else
                    map_zoom--;
            }
        }
        if (map_osm_zoom > 0) map_osm_zoom--;
        if (has_osm) set_osm_max_zoom(true);
    } else {
        return false;
    }

    update_zoom();
    return true;
}

void GeoMapBase::set_zoom(int16_t zoom) {
    if (zoom == 0 || zoom == -1)
        zoom = 1;
    if (zoom > MAX_MAP_ZOOM_IN)
        zoom = MAX_MAP_ZOOM_IN;
    if (zoom < -MAX_MAP_ZOOM_OUT)
        zoom = -MAX_MAP_ZOOM_OUT;
    map_zoom = zoom;
    update_zoom();
}

void GeoMapBase::update_zoom() {
    map_visible = map_opened && (map_zoom <= MAP_ZOOM_RESOLUTION_LIMIT);
    if (use_osm) {
        map_visible = true;
        zoom_pixel_offset = 0;
    } else {
        zoom_pixel_offset = (map_visible && (map_zoom > 1)) ? (float)map_zoom / 2 : 0.0f;
    }

    // Trigger map redraw
    refresh();
}

void GeoMapBase::refresh() {
    redraw_map = true;
    set_dirty();
}

void GeoMapBase::pan(int dx, int dy) {
    float lat, lon;
    if (use_osm) {
        lon = tile_pixel_x_to_lon(lon_to_pixel_x_tile(lon_, map_osm_real_zoom) - dx, map_osm_real_zoom);
        lat = tile_pixel_y_to_lat(lat_to_pixel_y_tile(lat_, map_osm_real_zoom) - dy, map_osm_real_zoom);
    } else {
        // Screen pixels to map file pixels at the current zoom.
        float scale = 1.0f;
        if (map_zoom > 1)
            scale = 1.0f / map_zoom;
        else if (map_zoom < 0)
            scale = -map_zoom;
        const GeoPoint p = lat_lon_to_map_pixel(lat_, lon_);
        const float x = p.x - dx * scale;
        const float y = p.y - dy * scale;
        // Inverse of lat_lon_to_map_pixel().
        lon = x * 360.0f / map_width - 180.0f;
        lat = asin(tanh((map_height - y + map_offset) / map_world_lon)) * 180.0 / pi;
    }
    // OSM tiles run 0..2^zoom-1, and exactly +180 deg maps to tile 2^zoom, which move()
    // cannot find; keep that bound just inside the dateline.
    const float lon_max = use_osm ? 179.9999f : 180.0f;
    if (lon > lon_max) lon = lon_max;
    if (lon < -180.0f) lon = -180.0f;
    if (lat > 85.0f) lat = 85.0f;
    if (lat < -85.0f) lat = -85.0f;
    move(lon, lat);
    // Tell the owner where the centre went, as a touch in PROMPT mode does, so e.g.
    // GeoMapView's coordinate fields follow and Wardrive reloads its markers for the
    // new viewport.
    if (on_move)
        on_move(lon, lat, true);
    redraw_map = true;
    set_dirty();
}

/* Arrow keys pan the viewport (opposite sign to a touch drag, which grabs the map).
 * PROMPT mode (the coordinate picker) leaves the arrows to the focus manager so they
 * still move between its fields; panning there would trap focus on the map. */
bool GeoMapBase::on_key(const KeyEvent key) {
    if (mode_ == PROMPT)
        return false;
    constexpr int step = 40;  // screen pixels per press
    int dx = 0, dy = 0;
    switch (key) {
        case KeyEvent::Right:
            dx = -step;
            break;
        case KeyEvent::Left:
            dx = step;
            break;
        case KeyEvent::Up:
            dy = step;
            break;
        case KeyEvent::Down:
            dy = -step;
            break;
        default:
            return false;
    }
    // Free-look: stop following the centred marker, otherwise the tracked target
    // stays pinned to the screen centre and appears to pan along with the map.
    set_manual_panning(true);
    pan(dx, dy);
    return true;
}

void GeoMapBase::map_read_line_bin(ui::Color* buffer, uint16_t pixels) {
    const auto r = screen_rect();
    ui::Dim width = r.width();
    if (map_zoom == 1) {
        map_file.read(buffer, pixels << 1);
    } else if (map_zoom > 1) {
        // Calculate how many source pixels we actually need from the file
        uint16_t src_pixels_needed = (pixels + map_zoom - 1) / map_zoom;
        if (src_pixels_needed == 0) src_pixels_needed = 1;
        // Position the source data at the very END of the buffer.
        // This allows us to overwrite the buffer from left-to-right safely.
        uint16_t src_offset = pixels - src_pixels_needed;
        // Read directly into the tail of the target buffer. Zero extra RAM needed.
        map_file.read(&buffer[src_offset], src_pixels_needed << 1);
        // Process forwards. Because `dst` grows by 1 and the source index grows by 1/map_zoom,
        // `dst` will never catch up to overwrite a source pixel before we are done with it.
        for (uint16_t dst = 0; dst < pixels; ++dst) {
            uint16_t i0 = dst / map_zoom;
            uint16_t i1 = i0 + 1;
            // Clamp the right-hand pixel to avoid reading out of bounds on the last iteration
            if (i1 >= src_pixels_needed) {
                i1 = src_pixels_needed - 1;
            }
            // 'frac' represents the integer distance from the left pixel (0 to map_zoom - 1)
            uint16_t frac = dst % map_zoom;
            // Fetch colors from the tail of our buffer
            ui::Color c0 = buffer[src_offset + i0];
            ui::Color c1 = buffer[src_offset + i1];
            if (frac == 0) {
                // Exact pixel match, bypass the math entirely for a speed boost
                buffer[dst] = c0;
            } else {
                uint32_t inv_frac = map_zoom - frac;
                uint8_t r = ((uint32_t)c0.r() * inv_frac + (uint32_t)c1.r() * frac) / map_zoom;
                uint8_t g = ((uint32_t)c0.g() * inv_frac + (uint32_t)c1.g() * frac) / map_zoom;
                uint8_t b = ((uint32_t)c0.b() * inv_frac + (uint32_t)c1.b() * frac) / map_zoom;
                buffer[dst] = ui::Color(r, g, b);
            }
        }
    } else {
        const int skip = -map_zoom;
        const int MAX_BUFFER_ELEMENTS = 256;
        // Fixed-size local array avoids VLA crashes.
        ui::Color zoom_out_buffer[MAX_BUFFER_ELEMENTS];
        const int total_elements_needed = pixels * skip;
        // Use the default size, but strictly cap it at 256 to protect the stack
        const int chunk_size = total_elements_needed < MAX_BUFFER_ELEMENTS ? total_elements_needed : MAX_BUFFER_ELEMENTS;
        int target_i = 0;
        int current_file_offset = 0;
        // Sequentially read through the required portion of the file in chunks
        while (target_i < width && current_file_offset < total_elements_needed) {
            // Calculate how many pixels we can read in this specific pass
            int read_size = chunk_size < (total_elements_needed - current_file_offset) ? chunk_size : (total_elements_needed - current_file_offset);
            // Read the chunk (<< 1 converts pixel count to byte count)
            map_file.read(zoom_out_buffer, read_size << 1);
            // Determine where the first valid "zoomed" pixel is located inside this specific chunk
            int first_valid_index = 0;
            int offset_modulo = current_file_offset % skip;
            if (offset_modulo != 0) {
                first_valid_index = skip - offset_modulo;
            }
            // Extract only the pixels we need, skipping the rest
            for (int j = first_valid_index; j < read_size; j += skip) {
                if (target_i < width) {
                    buffer[target_i] = zoom_out_buffer[j];
                    target_i++;
                }
            }
            current_file_offset += read_size;
        }
    }
}

// Fills map_line_buffer with one screen line whose first pixel is map pixel
// (seek_x, seek_y). The view can reach past the map, when zoomed out further than
// the map is wide or when centered near its edge, so the part of the line that falls
// outside the map is drawn black rather than read from the wrong place in the file.
void GeoMapBase::read_map_line(int32_t seek_x, int32_t seek_y, ui::Dim width) {
    ui::Color* buffer = map_line_buffer.data();
    int32_t first = 0;  // screen columns [first, last) come from inside the map
    int32_t last = 0;
    int32_t first_src = 0;

    if (seek_y >= 0 && seek_y < map_height) {
        if (map_zoom < 0) {
            const int32_t skip = -map_zoom;
            if (seek_x < 0)
                first = (-seek_x + skip - 1) / skip;
            last = (map_width - seek_x + skip - 1) / skip;
            first_src = first * skip;
        } else if (map_zoom > 1) {
            // Start on a whole map pixel so the interpolation stays aligned.
            if (seek_x < 0)
                first = -seek_x * map_zoom;
            last = (map_width - seek_x) * map_zoom;
            first_src = first / map_zoom;
        } else {
            if (seek_x < 0)
                first = -seek_x;
            last = map_width - seek_x;
            first_src = first;
        }
        if (last > width)
            last = width;
    }

    if (last <= first) {
        std::fill(buffer, buffer + width, Color::black());
        return;
    }
    std::fill(buffer, buffer + first, Color::black());
    std::fill(buffer + last, buffer + width, Color::black());
    map_file.seek(4 + ((seek_x + first_src + (map_width * seek_y)) << 1));
    map_read_line_bin(buffer + first, last - first);
}

void GeoMapBase::draw_markers(Painter& painter) {
    for (int i = 0; i < markerListLen; ++i) {
        draw_marker_item(painter, markerList[i], markerList[i].color, markerList[i].color, Color::magenta());
    }
}

void GeoMapBase::draw_marker_item(Painter& painter, GeoMarker& item, const Color color, const Color fontColor, const Color backColor) {
    const auto r = screen_rect();
    const ui::Point itemPoint = item_rect_pixel(item);
    if ((itemPoint.x() >= 0) && (itemPoint.x() < r.width()) &&
        (itemPoint.y() > 10) && (itemPoint.y() < r.height()))  // Dont draw within symbol size of top
    {
        draw_marker(painter, {itemPoint.x() + r.left(), itemPoint.y() + r.top()}, item.angle, item.tag, color, fontColor, backColor);
    }
}

// Calculate screen position of item, adjusted for zoom factor.
ui::Point GeoMapBase::item_rect_pixel(GeoMarker& item) {
    return geo_to_pixel(item.lat, item.lon);
}

ui::Point GeoMapBase::geo_to_pixel(float lat, float lon) {
    if (!is_valid_lat_lon(lat, lon)) {
        return {INT16_MIN, INT16_MIN};
    }
    if (!use_osm) {
        const auto r = screen_rect();
        const auto geomap_rect_half_width = r.width() / 2;
        const auto geomap_rect_half_height = r.height() / 2;
        GeoPoint mapPoint = lat_lon_to_map_pixel(lat, lon);
        float x = mapPoint.x - x_pos;
        float y = mapPoint.y - y_pos;
        if (map_zoom > 1) {
            x = x * map_zoom + zoom_pixel_offset;
            y = y * map_zoom + zoom_pixel_offset;
        } else if (map_zoom < 0) {
            x = x / (-map_zoom);
            y = y / (-map_zoom);
        }
        x += geomap_rect_half_width;
        y += geomap_rect_half_height;
        // Saturate to the int16 coordinate range: a far off-screen point (e.g. a station
        // near the poles at high zoom) can exceed it and wrap to the wrong side before
        // clip_line() gets to discard it.
        if (x > 32767.0f)
            x = 32767.0f;
        else if (x < -32768.0f)
            x = -32768.0f;
        if (y > 32767.0f)
            y = 32767.0f;
        else if (y < -32768.0f)
            y = -32768.0f;
        return {(int16_t)x, (int16_t)y};
    }
    // osm calculation
    double y = lat_to_pixel_y_tile(lat, map_osm_real_zoom) - viewport_top_left_py;
    double x = lon_to_pixel_x_tile(lon, map_osm_real_zoom) - viewport_top_left_px;
    if (x > 32767.0)
        x = 32767.0;
    else if (x < -32768.0)
        x = -32768.0;
    if (y > 32767.0)
        y = 32767.0;
    else if (y < -32768.0)
        y = -32768.0;
    return {(int16_t)x, (int16_t)y};
}

/**
 * @brief Converts longitude to a map tile's X-coordinate.
 * @param lon The longitude in degrees.
 * @param zoom The zoom level.
 * @return The X-coordinate of the tile.
 */
static double zoom_scale(int zoom) {
    return (zoom >= 0 && zoom < 31) ? static_cast<double>(1UL << zoom) : 1.0;
}

int GeoMapBase::lon2tile(double lon, int zoom) {
    if (lon > 179.9999) lon = 179.9999;
    if (lon < -180.0) lon = -180.0;
    return (int)floor((lon + 180.0) / 360.0 * zoom_scale(zoom));
}

/**
 * @brief Converts latitude to a map tile's Y-coordinate.
 * @param lat The latitude in degrees.
 * @param zoom The zoom level.
 * @return The Y-coordinate of the tile.
 */
int GeoMapBase::lat2tile(double lat, int zoom) {
    if (lat > 85.05) lat = 85.05;
    if (lat < -85.05) lat = -85.05;
    // Convert latitude from degrees to radians for trigonometric functions
    double lat_rad = lat * M_PI / 180.0;
    // Perform the Mercator projection calculation
    return (int)floor((1.0 - log(tan(lat_rad) + 1.0 / cos(lat_rad)) / M_PI) / 2.0 * zoom_scale(zoom));
}

void GeoMapBase::set_osm_max_zoom(bool changeboth) {
    if (map_osm_zoom > 20) map_osm_zoom = 20;
    for (uint8_t i = map_osm_zoom; i > 0; i--) {
        int tile_x = lon2tile(lon_, i);
        int tile_y = lat2tile(lat_, i);
        char path_buffer[64];
        snprintf(path_buffer, sizeof(path_buffer), "/OSM/%d/%d/%d.bmp", i, tile_x, tile_y);
        std::filesystem::path file_path(path_buffer);
        if (file_exists(file_path)) {
            map_osm_real_zoom = i;
            if (changeboth) map_osm_zoom = i;
            return;
        }
    }
    if (changeboth) map_osm_zoom = 0;  // should not happen
    map_osm_real_zoom = 0;             // should not happen
}

// checks if the tile file presents or not. to determine if we got osm or not
uint8_t GeoMapBase::find_osm_file_tile() {
    std::string filename = "/OSM/0/0/0.bmp";
    std::filesystem::path file_path(filename);
    if (file_exists(file_path)) return 1;
    return 0;  // not found
}

// Converts latitude/longitude to pixel coordinates in binary map file.
// (Note that when map_zoom==1, one pixel in map file corresponds to 1 pixel on screen)
GeoPoint GeoMapBase::lat_lon_to_map_pixel(float lat, float lon) {
    if (lat > 85.05f) lat = 85.05f;
    if (lat < -85.05f) lat = -85.05f;
    if (lon > 180.0f) lon = 180.0f;
    if (lon < -180.0f) lon = -180.0f;
    // Using WGS 84/Pseudo-Mercator projection
    float x = (map_width * (lon + 180) / 360);

    // Latitude calculation based on https://stackoverflow.com/a/10401734/2278659
    double lat_rad = sin(lat * pi / 180);
    float y = (map_height - ((map_world_lon / 2 * log((1 + lat_rad) / (1 - lat_rad))) - map_offset));

    return {x, y};
}

// Draw grid in place of map (when zoom-in level is too high).
void GeoMapBase::draw_map_grid(ui::Rect r) {
    // Grid spacing is just based on zoom at the moment, and centered on screen.
    // TODO: Maybe align with latitude/longitude seconds instead?
    int grid_spacing = map_zoom * 2;
    int x = (r.width() / 2) % grid_spacing;
    int y = (r.height() / 2) % grid_spacing;

    if (map_zoom <= MAP_ZOOM_RESOLUTION_LIMIT)
        return;

    display.fill_rectangle({{0, r.top()}, {r.width(), r.height()}}, Theme::getInstance()->bg_darkest->background);

    for (uint16_t line = y; line < r.height(); line += grid_spacing) {
        display.fill_rectangle({{0, r.top() + line}, {r.width(), 1}}, Theme::getInstance()->bg_darker->background);
    }
    for (uint16_t column = x; column < r.width(); column += grid_spacing) {
        display.fill_rectangle({{column, r.top()}, {1, r.height()}}, Theme::getInstance()->bg_darker->background);
    }
}

double GeoMapBase::tile_pixel_x_to_lon(int x, int zoom) {
    double map_width = zoom_scale(zoom) * TILE_SIZE;
    return (x / map_width * 360.0) - 180.0;
}

double GeoMapBase::tile_pixel_y_to_lat(int y, int zoom) {
    double map_height = zoom_scale(zoom) * TILE_SIZE;
    double n = M_PI * (1.0 - 2.0 * y / map_height);
    return atan(sinh(n)) * 180.0 / M_PI;
}

double GeoMapBase::lon_to_pixel_x_tile(double lon, int zoom) {
    if (lon > 180.0) lon = 180.0;
    if (lon < -180.0) lon = -180.0;
    return ((lon + 180.0) / 360.0) * zoom_scale(zoom) * TILE_SIZE;
}

double GeoMapBase::lat_to_pixel_y_tile(double lat, int zoom) {
    if (lat > 85.05) lat = 85.05;
    if (lat < -85.05) lat = -85.05;
    double lat_rad = lat * M_PI / 180.0;
    double sin_lat = sin(lat_rad);
    return ((1.0 - log((1.0 + sin_lat) / (1.0 - sin_lat)) / (2.0 * M_PI)) / 2.0) * zoom_scale(zoom) * TILE_SIZE;
}

bool GeoMapBase::draw_osm_file(int zoom, int tile_x, int tile_y, int relative_x, int relative_y) {
    const auto r = screen_rect();
    // Early exit if the tile is completely outside the viewport
    if (relative_x >= r.width() || relative_y >= r.height() ||
        relative_x + TILE_SIZE <= 0 || relative_y + TILE_SIZE <= 0) {
        return true;
    }

    BMPFile* bmp = bmp_cache.get(zoom, tile_x, tile_y);
    // 1. Define the source and destination areas, starting with the full tile.
    int src_x = 0;
    int src_y = 0;
    int dest_x = relative_x;
    int dest_y = relative_y;
    int clip_w = TILE_SIZE;
    int clip_h = TILE_SIZE;
    // 2. Clip left edge
    if (dest_x < 0) {
        src_x = -dest_x;
        clip_w += dest_x;
        dest_x = 0;
    }
    // 3. Clip top edge
    if (dest_y < 0) {
        src_y = -dest_y;
        clip_h += dest_y;
        dest_y = 0;
    }
    // 4. Clip right edge
    if (dest_x + clip_w > r.width()) {
        clip_w = r.width() - dest_x;
    }
    // 5. Clip bottom edge
    if (dest_y + clip_h > r.height()) {
        clip_h = r.height() - dest_y;
    }
    // 6. If clipping resulted in no visible area, we're done.
    if (clip_w <= 0 || clip_h <= 0) {
        return true;
    }

    if (!bmp || !bmp->is_loaded()) {
        // Draw an error rectangle using the calculated clipped dimensions
        ui::Rect error_rect{{dest_x + r.left(), dest_y + r.top()}, {clip_w, clip_h}};
        display.fill_rectangle(error_rect, Theme::getInstance()->bg_darkest->background);
        return false;
    }

    map_line_buffer.resize(clip_w);

    if (bmp->is_bottomup()) {
        for (int y = clip_h - 1; y >= 0; --y) {
            int source_row = src_y + y;
            int dest_row = dest_y + y;
            bmp->seek(src_x, source_row);
            bmp->read_next_px_cnt(map_line_buffer.data(), clip_w, false);
            display.draw_pixels({dest_x + r.left(), dest_row + r.top(), clip_w, 1}, map_line_buffer);
        }
    } else {
        for (int y = 0; y < clip_h; ++y) {
            int source_row = src_y + y;
            int dest_row = dest_y + y;
            bmp->seek(src_x, source_row);
            bmp->read_next_px_cnt(map_line_buffer.data(), clip_w, false);
            display.draw_pixels({dest_x + r.left(), dest_row + r.top(), clip_w, 1}, map_line_buffer);
        }
    }
    return true;
}

void GeoMapBase::paint(Painter& painter) {
    const auto r = screen_rect();
    int32_t zoom_seek_x, zoom_seek_y;

    if (!use_osm) {
        map_line_buffer.resize(r.width());

        // Ony redraw map if it moved by at least 1 pixel or the markers list was updated
        if (map_zoom <= 1) {
            // Zooming out, or no zoom
            const int min_diff = abs(map_zoom);
            if ((int)abs(x_pos - prev_x_pos) >= min_diff)
                redraw_map = true;
            else if ((int)abs(y_pos - prev_y_pos) >= min_diff)
                redraw_map = true;
        } else {
            // Zooming in; magnify position differences (utilizing zoom_pixel_offset)
            if ((int)(abs(x_pos - prev_x_pos) * map_zoom) >= 1)
                redraw_map = true;
            else if ((int)(abs(y_pos - prev_y_pos) * map_zoom) >= 1)
                redraw_map = true;
        }
    } else {
        // using osm; needs to be stricter with the redraws, it'll be checked on move
    }

    if (redraw_map) {
        redraw_map = false;
        if (map_visible) {
            if (!use_osm) {
                prev_x_pos = x_pos;  // Note x_pos/y_pos pixel position in map file now correspond to screen rect CENTER pixel
                prev_y_pos = y_pos;
                // Adjust starting corner position of map per zoom setting;
                // When zooming in the map should technically by shifted left & up by another map_zoom/2 pixels but
                // the map_read_line_bin() function doesn't handle that yet so we're adjusting markers instead (see zoom_pixel_offset).
                if (map_zoom > 1) {
                    zoom_seek_x = x_pos - (float)r.width() / (2 * map_zoom);
                    zoom_seek_y = y_pos - (float)r.height() / (2 * map_zoom);
                } else {
                    zoom_seek_x = x_pos - (r.width() * abs(map_zoom)) / 2;
                    zoom_seek_y = y_pos - (r.height() * abs(map_zoom)) / 2;
                }
                // Read from map file and display to zoomed scale
                int duplicate_lines = (map_zoom < 0) ? 1 : map_zoom;
                for (uint16_t line = 0; line < (r.height() / duplicate_lines); line++) {
                    int32_t seek_line = zoom_seek_y + ((map_zoom >= 0) ? line : line * (-map_zoom));
                    read_map_line(zoom_seek_x, seek_line, r.width());
                    for (uint16_t j = 0; j < duplicate_lines; j++) {
                        display.draw_pixels({0, r.top() + (line * duplicate_lines) + j, r.width(), 1}, map_line_buffer);
                    }
                }

            } else {
                // display osm tiles
                //  Convert center GPS to a global pixel coordinate
                double global_center_px = lon_to_pixel_x_tile(lon_, map_osm_real_zoom);
                double global_center_py = lat_to_pixel_y_tile(lat_, map_osm_real_zoom);

                // Find the top-left corner of the screen (viewport) in global pixel coordinates
                viewport_top_left_px = global_center_px - (r.width() / 2.0);
                viewport_top_left_py = global_center_py - (r.height() / 2.0);

                // Find the tile ID that contains the top-left corner of the viewport
                int start_tile_x = floor(viewport_top_left_px / TILE_SIZE);
                int start_tile_y = floor(viewport_top_left_py / TILE_SIZE);

                // Calculate the crucial render offset.
                // This determines how much the first tile is shifted to align the map correctly.
                // This value will almost always be negative or zero.
                double render_offset_x = -(viewport_top_left_px - (start_tile_x * TILE_SIZE));
                double render_offset_y = -(viewport_top_left_py - (start_tile_y * TILE_SIZE));

                // Determine how many tiles we need to draw to fill the screen
                int tiles_needed_x = (r.width() / TILE_SIZE) + 2;
                int tiles_needed_y = (r.height() / TILE_SIZE) + 2;

                for (int y = 0; y < tiles_needed_y; ++y) {
                    for (int x = 0; x < tiles_needed_x; ++x) {
                        int current_tile_x = start_tile_x + x;
                        int current_tile_y = start_tile_y + y;

                        // Calculate the final on-screen drawing position for this tile.
                        // For the first tile (x=0, y=0), this will be the negative offset.
                        int draw_pos_x = round(render_offset_x + x * TILE_SIZE);
                        int draw_pos_y = round(render_offset_y + y * TILE_SIZE);
                        if (!draw_osm_file(map_osm_real_zoom, current_tile_x, current_tile_y, draw_pos_x, draw_pos_y)) {
                            // already blanked it.
                        }
                    }
                }
            }

        } else {
            // No map data or excessive zoom; just draw a grid
            draw_map_grid(r);
        }
        // Draw crosshairs in center in manual panning mode
        if (manual_panning_) {
            display.fill_rectangle({r.center() - Point(16, 1) + Point(zoom_pixel_offset, zoom_pixel_offset), {32, 2}}, Color::red());
            display.fill_rectangle({r.center() - Point(1, 16) + Point(zoom_pixel_offset, zoom_pixel_offset), {2, 32}}, Color::red());
        }

        // Draw the other markers
        draw_markers(painter);
        if (!use_osm) draw_scale(painter);
        draw_mypos(painter);
        if (has_osm) draw_switcher(painter);
        set_clean();
    }

    // Draw the followed item: centred while it is being tracked, or at its real geo
    // position while free-panning (otherwise it would vanish behind the pan crosshair).
    if (!manual_panning_ && !hide_center_marker_) {
        draw_marker(painter, r.center() + Point(zoom_pixel_offset, zoom_pixel_offset), angle_, tag_, Color::red(), Color::white(), Color::black());
    } else if (manual_panning_ && has_tracked_marker_) {
        draw_marker_item(painter, tracked_marker_, Color::red(), Color::white(), Color::black());
    }
}

void GeoMapBase::draw_switcher(Painter& painter) {
    painter.fill_rectangle({screen_rect().left(), screen_rect().top(), 3 * 20, 20}, Theme::getInstance()->bg_darker->background);
    std::string_view txt = (use_osm) ? "B I N" : "O S M";
    painter.draw_string({screen_rect().left() + 5, screen_rect().top() + 2}, *Theme::getInstance()->fg_light, txt);
}

bool GeoMapBase::on_keyboard(KeyboardEvent key) {
    if (key == '+' || key == ' ') return on_encoder(1);
    if (key == '-') return on_encoder(-1);

    return false;
}

bool GeoMapBase::on_touch(const TouchEvent event) {
    if (has_osm && event.type == TouchEvent::Type::Start && event.point.x() < screen_rect().left() + 3 * 20 && event.point.y() < screen_rect().top() + 20) {
        use_osm = !use_osm;
        move(lon_, lat_);  // to re calculate the center for each map type
        if (use_osm) set_osm_max_zoom();
        redraw_map = true;
        set_dirty();
        return false;  // false, because with true this hits 2 times
    }

    if ((event.type == TouchEvent::Type::Start) && (mode_ == PROMPT)) {
        Point p;
        set_highlighted(true);
        if (on_move) {
            if (!use_osm) {
                p = event.point - screen_rect().center();
                on_move(p.x() / 2.0 * lon_ratio, p.y() / 2.0 * lat_ratio, false);
            } else {
                p = event.point - screen_rect().location();
                on_move(tile_pixel_x_to_lon(p.x() + viewport_top_left_px, map_osm_real_zoom), tile_pixel_y_to_lat(p.y() + viewport_top_left_py, map_osm_real_zoom), true);
            }
            return true;
        }
    }
    return false;
}

void GeoMapBase::move(const float lon, const float lat) {
    if (!is_valid_lat_lon(lat, lon))
        return;
    const auto r = screen_rect();
    bool is_changed = (lon_ != lon || lat_ != lat);
    lon_ = lon;
    lat_ = lat;
    if (!use_osm) {
        // Calculate x_pos/y_pos in map file corresponding to CENTER pixel of screen rect
        // (Note there is a 1:1 correspondence between map file pixels and screen pixels when map_zoom=1)
        GeoPoint mapPoint = lat_lon_to_map_pixel(lat_, lon_);
        // No cap at the map edge: read_map_line() draws whatever falls outside the map
        // black, so the requested point really ends up in the centre (a cap in screen
        // pixels was wrong at any zoom other than 1, and left pan() a dead zone).
        x_pos = mapPoint.x;
        y_pos = mapPoint.y;

        // Scale calculation
        float clamped_lat = (lat > 85.05f) ? 85.05f : ((lat < -85.05f) ? -85.05f : lat);
        float km_per_deg_lon = cos(clamped_lat * pi / 180) * 111.321;  // 111.321 km/deg longitude at equator, and 0 km at poles
        pixels_per_km = (map_width / 360.0f) / km_per_deg_lon;
    } else {
        if (is_changed) {
            set_osm_max_zoom();
            double global_center_px = lon_to_pixel_x_tile(lon_, map_osm_real_zoom);
            double global_center_py = lat_to_pixel_y_tile(lat_, map_osm_real_zoom);
            // Redraw if viewport moved by at least 1 pixel (includes zoom level changes)
            if (abs(global_center_px - (r.width() / 2.0) - viewport_top_left_px) >= 1.0 ||
                abs(global_center_py - (r.height() / 2.0) - viewport_top_left_py) >= 1.0) {
                redraw_map = true;
            }
        }
    }
}

void GeoMapBase::set_map_file(const std::filesystem::path& path) {
    map_file_path = path;
    has_osm = use_osm = false;
}

bool GeoMapBase::init() {
    auto result = map_file.open(map_file_path.empty() ? adsb_dir / u"world_map.bin" : map_file_path);
    map_opened = !result.is_valid();

    if (map_opened) {
        map_file.read(&map_width, 2);
        map_file.read(&map_height, 2);
    } else {
        map_width = 32768;
        map_height = 32768;
    }

    map_visible = map_opened || has_osm;
    map_center_x = map_width >> 1;
    map_center_y = map_height >> 1;

    lon_ratio = 180.0 / map_center_x;
    lat_ratio = -90.0 / map_center_y;

    map_bottom = sin(-85.05 * pi / 180);  // Map bitmap only goes from about -85 to 85 lat
    map_world_lon = map_width / (2 * pi);
    map_offset = (map_world_lon / 2 * log((1 + map_bottom) / (1 - map_bottom)));
    return map_opened;
}

void GeoMapBase::set_mode(GeoMapMode mode) {
    mode_ = mode;
}

void GeoMapBase::set_manual_panning(bool v) {
    // Entering free-look with no tracked marker yet (e.g. a static entry the app has not
    // sent a position update for): seed it from the current centre so the followed item
    // stays visible once the centre marker is suppressed. Maps that deliberately have no
    // centre marker (hide_center_marker_) keep none.
    if (v && !manual_panning_ && !has_tracked_marker_ && !hide_center_marker_)
        set_tracked_marker(lat_, lon_, angle_);
    manual_panning_ = v;
}

bool GeoMapBase::manual_panning() {
    return manual_panning_;
}

void GeoMapBase::draw_scale(Painter& painter) {
    const auto r = screen_rect();
    uint32_t m = 800000;
    uint32_t scale_width = (map_zoom > 0) ? m * map_zoom * pixels_per_km : m * pixels_per_km / (-map_zoom);
    ui::Color scale_color = (map_visible) ? Color::black() : Color::white();
    std::string km_string;

    while (scale_width > (uint32_t)r.width() * (1000 / 2)) {
        scale_width /= 2;
        m /= 2;
    }
    scale_width /= 1000;
    if (m < 1000) {
        km_string = to_string_dec_uint(m) + "m";
    } else {
        m += 50;  // (add rounding factor for div by 100 below)
        uint32_t km = m / 1000;
        m -= km * 1000;
        if (m == 0) {
            km_string = to_string_dec_uint(km) + " km";
        } else {
            km_string = to_string_dec_uint(km) + "." + to_string_dec_uint(m / 100, 1) + "km";
        }
    }

    display.fill_rectangle({{r.right() - 5 - (uint16_t)scale_width, r.bottom() - 4}, {(uint16_t)scale_width, 2}}, scale_color);
    display.fill_rectangle({{r.right() - 5, r.bottom() - 8}, {2, 6}}, scale_color);
    display.fill_rectangle({{r.right() - 5 - (uint16_t)scale_width, r.bottom() - 8}, {2, 6}}, scale_color);

    painter.draw_string({(uint16_t)(r.right() - 25 - scale_width - km_string.length() * 5 / 2), r.bottom() - 10}, ui::font::fixed_5x8, Color::black(), Color::white(), km_string);
}

void GeoMapBase::draw_bearing(const Point origin, const uint16_t angle, uint32_t size, const Color color) {
    Point arrow_a, arrow_b, arrow_c;

    for (size_t thickness = 0; thickness < 3; thickness++) {
        arrow_a = fast_polar_to_point((int)angle, size) + origin;
        arrow_b = fast_polar_to_point((int)(angle + 180 - 35), size) + origin;
        arrow_c = fast_polar_to_point((int)(angle + 180 + 35), size) + origin;

        display.draw_line(arrow_a, arrow_b, color);
        display.draw_line(arrow_b, arrow_c, color);
        display.draw_line(arrow_c, arrow_a, color);

        size--;
    }

    display.draw_pixel(origin, color);  // 1 pixel indicating center pivot point of bearing symbol
}

void GeoMapBase::draw_marker(Painter& painter, const ui::Point itemPoint, const uint16_t itemAngle, const std::string& itemTag, const Color color, const Color fontColor, const Color backColor) {
    const auto r = screen_rect();

    int tagOffset = 10;
    if (mode_ == PROMPT) {
        // Cross
        display.fill_rectangle({itemPoint - Point(16, 1), {32, 2}}, color);
        display.fill_rectangle({itemPoint - Point(1, 16), {2, 32}}, color);
        tagOffset = 16;
    } else if (itemAngle < 360) {
        // if the item has a valid angle draw bearing (the item's own angle, not the
        // map's followed one, so e.g. an AIS target without heading gets a cross)
        draw_bearing(itemPoint, itemAngle, 10, color);
        tagOffset = 10;
    } else {
        // draw a small cross
        display.fill_rectangle({itemPoint - Point(8, 1), {16, 2}}, color);
        display.fill_rectangle({itemPoint - Point(1, 8), {2, 16}}, color);
        tagOffset = 8;
    }
    // center tag above point
    if ((itemPoint.y() - r.top() >= 32) && (itemTag.find_first_not_of(' ') != itemTag.npos)) {  // only draw tag if doesn't overlap top & not just spaces
        painter.draw_string(itemPoint - Point(((int)itemTag.length() * 8 / 2), 14 + tagOffset),
                            style().font, fontColor, backColor, itemTag);
    }
}

void GeoMapBase::draw_mypos(Painter& painter) {
    if (is_valid_lat_lon(my_pos.lat, my_pos.lon))
        draw_marker_item(painter, my_pos, Color::yellow());
}

void GeoMapBase::clear_markers() {
    markerListLen = 0;
}

MapMarkerStored GeoMapBase::store_marker(GeoMarker& marker) {
    if (!is_valid_lat_lon(marker.lat, marker.lon))
        return MARKER_NOT_STORED;
    const auto r = screen_rect();
    MapMarkerStored ret;
    // Check if it could be on screen
    // (Shows more distant planes when zoomed out)
    bool can_see_on_map = true;
    if (!use_osm) {
        GeoPoint mapPoint = lat_lon_to_map_pixel(marker.lat, marker.lon);
        int x_dist = abs((int)mapPoint.x - (int)x_pos);
        int y_dist = abs((int)mapPoint.y - (int)y_pos);
        int zoom_out = (map_zoom < 0) ? -map_zoom : 1;
        if ((x_dist >= (zoom_out * r.width() / 2)) || (y_dist >= (zoom_out * r.height() / 2))) {
            can_see_on_map = false;
        }
    } else {
        // osm is so zoomable, we try to store all possible. maybe need to refine it a bit more later
    }

    if (!can_see_on_map) {
        ret = MARKER_NOT_STORED;
    } else if (static_cast<size_t>(markerListLen) < marker_capacity_) {
        markerList[markerListLen] = marker;
        markerListLen++;
        redraw_map = true;
        ret = MARKER_STORED;
    } else {
        ret = MARKER_LIST_FULL;
    }
    return ret;
}

void GeoMapBase::update_my_position(float lat, float lon, int32_t altitude) {
    if (!is_valid_lat_lon(lat, lon))
        return;
    bool is_changed = (my_pos.lat != lat) || (my_pos.lon != lon);
    my_pos.lat = lat;
    my_pos.lon = lon;
    my_altitude = altitude;
    redraw_map |= is_changed;
    set_dirty();
}

void GeoMapBase::update_my_orientation(uint16_t angle, bool refresh) {
    bool is_changed = (my_pos.angle != angle);
    my_pos.angle = angle;
    if (refresh && is_changed) {
        redraw_map = true;
        set_dirty();
    }
}

MapType GeoMapBase::get_map_type() {
    return use_osm ? MAP_TYPE_OSM : MAP_TYPE_BIN;
}

void GeoMapView::focus() {
    geopos.focus();
    if (!geomap.map_file_opened())
        nav_.display_modal("No map", "No world_map.bin file in\n/" + adsb_dir.string() + "/ directory", ABORT);
}

void GeoMapView::update_my_position(float lat, float lon, int32_t altitude) {
    geomap.update_my_position(lat, lon, altitude);
}
void GeoMapView::update_my_orientation(uint16_t angle, bool refresh) {
    geomap.update_my_orientation(angle, refresh);
}

void GeoMapView::update_position(float lat, float lon, uint16_t angle, int32_t altitude, int32_t speed) {
    if (!GeoMapBase::is_valid_lat_lon(lat, lon))
        return;
    // Keep the followed item drawable at its real position even while free-panning.
    geomap.set_tracked_marker(lat, lon, angle);
    if (geomap.manual_panning()) {
        geomap.set_dirty();
        return;
    }
    bool is_changed = lat_ != lat || lon_ != lon || altitude_ != altitude || speed_ != speed || angle_ != angle;
    lat_ = lat;
    lon_ = lon;
    altitude_ = altitude;
    speed_ = speed;

    // Stupid hack to avoid an event loop
    geopos.set_report_change(false);
    geopos.set_lat(lat_);
    geopos.set_lon(lon_);
    geopos.set_altitude(altitude_);
    geopos.set_speed(speed_);
    geopos.set_report_change(true);

    geomap.set_angle(angle);
    if (is_changed) {
        geomap.move(lon_, lat_);
        geomap.set_dirty();
    }
}

void GeoMapView::update_tag(const std::string tag) {
    geomap.set_tag(tag);
}

void GeoMapView::setup() {
    add_child(&geomap);

    geopos.set_altitude(altitude_);
    geopos.set_lat(lat_);
    geopos.set_lon(lon_);

    geopos.on_change = [this](int32_t altitude, float lat, float lon, int32_t speed) {
        bool is_changed = (altitude_ != altitude) || (lat_ != lat) || (lon_ != lon) || (speed_ != speed);
        altitude_ = altitude;
        lat_ = lat;
        lon_ = lon;
        speed_ = speed;
        geopos.hide_altandspeed();
        geomap.set_manual_panning(true);
        if (is_changed) geomap.move(lon_, lat_);
        geomap.set_dirty();
    };

    geomap.on_move = [this](float move_x, float move_y, bool absolute) {
        if (!std::isfinite(move_x) || !std::isfinite(move_y))
            return;
        float next_lon = absolute ? move_x : (lon_ + move_x);
        float next_lat = absolute ? move_y : (lat_ + move_y);
        if (next_lon > 180.0f) next_lon = 180.0f;
        if (next_lon < -180.0f) next_lon = -180.0f;
        if (next_lat > 90.0f) next_lat = 90.0f;
        if (next_lat < -90.0f) next_lat = -90.0f;
        lon_ = next_lon;
        lat_ = next_lat;

        // Stupid hack to avoid an event loop
        geopos.set_report_change(false);
        geopos.set_lon(lon_);
        geopos.set_lat(lat_);
        geopos.set_report_change(true);

        geomap.move(lon_, lat_);
        geomap.set_dirty();
    };
}

GeoMapView::~GeoMapView() {
    if (on_close_)
        on_close_();
}

// Display mode
GeoMapView::GeoMapView(
    NavigationView& nav,
    const std::string& tag,
    int32_t altitude,
    GeoPos::alt_unit altitude_unit,
    GeoPos::spd_unit speed_unit,
    float lat,
    float lon,
    uint16_t angle,
    const std::function<void(void)> on_close)
    : nav_(nav),
      altitude_(altitude),
      altitude_unit_(altitude_unit),
      speed_unit_(speed_unit),
      lat_(GeoMapBase::is_valid_lat_lon(lat, lon) ? lat : 0.0f),
      lon_(GeoMapBase::is_valid_lat_lon(lat, lon) ? lon : 0.0f),
      angle_(angle),
      on_close_(on_close) {
    mode_ = DISPLAY;

    add_child(&geopos);

    geomap.init();

    setup();

    geomap.set_mode(mode_);
    geomap.set_tag(tag);
    geomap.set_angle(angle);
    geomap.move(lon_, lat_);
    geomap.set_focusable(true);

    geopos.set_read_only(true);
}

// Prompt mode
GeoMapView::GeoMapView(
    NavigationView& nav,
    int32_t altitude,
    GeoPos::alt_unit altitude_unit,
    GeoPos::spd_unit speed_unit,
    float lat,
    float lon,
    const std::function<void(int32_t, float, float, int32_t)> on_done)
    : nav_(nav),
      altitude_(altitude),
      altitude_unit_(altitude_unit),
      speed_unit_(speed_unit),
      lat_(GeoMapBase::is_valid_lat_lon(lat, lon) ? lat : 0.0f),
      lon_(GeoMapBase::is_valid_lat_lon(lat, lon) ? lon : 0.0f) {
    mode_ = PROMPT;

    add_child(&geopos);

    geomap.init();

    setup();
    add_child(&button_ok);

    geomap.set_mode(mode_);
    geomap.move(lon_, lat_);
    geomap.set_focusable(true);

    button_ok.on_select = [this, on_done, &nav](Button&) {
        if (on_done)
            on_done(altitude_, lat_, lon_, speed_);
        nav.pop();
    };
}

void GeoMapView::clear_markers() {
    geomap.clear_markers();
}

MapMarkerStored GeoMapView::store_marker(GeoMarker& marker) {
    return geomap.store_marker(marker);
}

MapType GeoMapView::get_map_type() {
    return geomap.get_map_type();
}

} /* namespace ui */

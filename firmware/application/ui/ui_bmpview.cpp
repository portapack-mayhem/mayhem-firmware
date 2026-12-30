#include "ui_bmpview.hpp"
#include "portapack.hpp"

bool BMPViewer::load_bmp(const std::filesystem::path& file) {
    if (!bmp.open(file, true)) return false;
    auto rect = screen_rect();
    const uint32_t d_height = rect.height();
    const uint32_t d_width = rect.width();
    const uint32_t b_width = bmp.get_width();
    const uint32_t b_height = bmp.get_real_height();
    if (d_width == 0 || d_height == 0 || b_width == 0 || b_height == 0) {
        bmp.close();
        return false;
    }

    // Nearest integer zoom level (used as step base when zooming manually from fit mode).
    if (b_width > d_width || b_height > d_height) {
        uint32_t z_w = (b_width + d_width - 1) / d_width;
        uint32_t z_h = (b_height + d_height - 1) / d_height;
        uint32_t z = (z_h > z_w) ? z_h : z_w;
        if (z > 127) z = 127;
        zoom_fit = (z <= 1) ? 1 : -static_cast<int8_t>(z);
    } else {
        uint32_t z_w = d_width / b_width;
        uint32_t z_h = d_height / b_height;
        uint32_t z = (z_h < z_w) ? z_h : z_w;
        if (z < 1) z = 1;
        if (z > static_cast<uint32_t>(max_zoom)) z = max_zoom;
        zoom_fit = static_cast<int8_t>(z);
    }
    min_zoom = (zoom_fit < -124) ? -127 : (zoom_fit - 3);
    if (min_zoom > -2) min_zoom = -2;

    reset_pos();
    return true;
}

bool BMPViewer::move_pos(int32_t delta_x, int32_t delta_y) {
    if (!bmp.is_loaded() || zoom == 0) return false;

    auto rect = screen_rect();
    const uint32_t d_height = rect.height();
    const uint32_t d_width = rect.width();
    const auto ocx = cx;
    const auto ocy = cy;

    // Top-left protection.
    if (delta_x < 0 && cx <= static_cast<uint32_t>(-delta_x)) {
        cx = 0;
    } else {
        cx += delta_x;
    }

    if (delta_y < 0 && cy <= static_cast<uint32_t>(-delta_y)) {
        cy = 0;
    } else {
        cy += delta_y;
    }

    // Right-bottom protection.
    const uint32_t vis_w = (zoom < 0) ? (d_width * static_cast<uint32_t>(-zoom)) : (d_width / static_cast<uint32_t>(zoom));
    const uint32_t vis_h = (zoom < 0) ? (d_height * static_cast<uint32_t>(-zoom)) : (d_height / static_cast<uint32_t>(zoom));
    if (cy + vis_h > bmp.get_real_height()) {
        cy = (bmp.get_real_height() < vis_h) ? 0 : (bmp.get_real_height() - vis_h);
    }
    if (cx + vis_w > bmp.get_width()) {
        cx = (bmp.get_width() < vis_w) ? 0 : (bmp.get_width() - vis_w);
    }

    const bool ret = !(cx == ocx && ocy == cy);
    if (ret) set_dirty();
    return ret;
}

void BMPViewer::set_zoom(int8_t new_zoom) {
    if (!bmp.is_loaded()) return;
    if (new_zoom == 0) {
        reset_pos();
        return;
    }
    if (new_zoom > max_zoom) new_zoom = max_zoom;
    if (new_zoom < min_zoom) new_zoom = min_zoom;
    if (new_zoom == -1) new_zoom = 1;
    zoom = new_zoom;
    auto rect = screen_rect();
    const uint32_t d_height = rect.height();
    const uint32_t d_width = rect.width();
    if (zoom < 0) {
        mvx = (d_width / 3) * static_cast<uint32_t>(-zoom);
        mvy = (d_height / 3) * static_cast<uint32_t>(-zoom);
    } else {
        mvx = d_width / static_cast<uint32_t>(zoom) / 3;
        mvy = d_height / static_cast<uint32_t>(zoom) / 3;
    }
    if (mvx == 0) mvx = 1;
    if (mvy == 0) mvy = 1;
    move_pos(0, 0);
    set_dirty();
}

// Reads a line from the bmp's bx, by coordinate to line[0..cnt-1] according to manual integer zoom.
void BMPViewer::get_line(ui::Color* line, uint32_t bx, uint32_t by, uint32_t cnt) {
    if (!bmp.is_loaded() || cnt == 0) return;

    const uint32_t b_width = bmp.get_width();
    const uint32_t b_height = bmp.get_real_height();
    if (by >= b_height || bx >= b_width) {
        for (uint32_t x = 0; x < cnt; x++) line[x] = Color::black();
        return;
    }

    const uint32_t rem_w = b_width - bx;
    if (zoom == 1) {
        const uint32_t avail = (cnt < rem_w) ? cnt : rem_w;
        if (bmp.seek(bx, by) && bmp.read_next_px_cnt(line, avail, false)) {
            for (uint32_t x = avail; x < cnt; x++) line[x] = Color::black();
        } else {
            for (uint32_t x = 0; x < cnt; x++) line[x] = Color::black();
        }
    } else if (zoom > 1) {
        const uint32_t z = static_cast<uint32_t>(zoom);
        const uint32_t needed = (cnt + z - 1) / z;
        const uint32_t src_cnt = (needed < rem_w) ? needed : rem_w;
        if (bmp.seek(bx, by) && bmp.read_next_px_cnt(line, src_cnt, false)) {
            // Expand in-place backwards without per-pixel division (M0 has no HW div).
            for (int32_t sx = static_cast<int32_t>(needed) - 1; sx >= 0; --sx) {
                const ui::Color c = (static_cast<uint32_t>(sx) < src_cnt) ? line[sx] : Color::black();
                const uint32_t x_start = static_cast<uint32_t>(sx) * z;
                uint32_t x_end = x_start + z;
                if (x_end > cnt) x_end = cnt;
                for (uint32_t x = x_start; x < x_end; ++x) line[x] = c;
            }
        } else {
            for (uint32_t x = 0; x < cnt; x++) line[x] = Color::black();
        }
    } else {
        const uint32_t step = static_cast<uint32_t>(-zoom);
        const uint32_t max_avail = (rem_w + step - 1) / step;
        const uint32_t avail = (cnt < max_avail) ? cnt : max_avail;
        if (bmp.seek(bx, by) && bmp.read_row_scaled(line, avail, avail * step)) {
            for (uint32_t x = avail; x < cnt; x++) line[x] = Color::black();
        } else {
            for (uint32_t x = 0; x < cnt; x++) line[x] = Color::black();
        }
    }
}

void BMPViewer::paint(Painter& painter) {
    if (!bmp.is_loaded()) {
        painter.draw_string({48, 24}, *ui::Theme::getInstance()->bg_darkest, "Can't load BMP");
        return;
    }

    auto rect = screen_rect();
    const uint32_t d_height = rect.height();
    const uint32_t d_width = rect.width();
    const uint32_t b_width = bmp.get_width();
    const uint32_t b_height = bmp.get_real_height();
    if (d_width == 0 || d_height == 0 || b_width == 0 || b_height == 0) return;

    ui::Color* line = new ui::Color[d_width];
    if (!line) return;

    const bool bottomup = bmp.is_bottomup();

    if (zoom == 0) {
        // Aspect-preserving fit, centered in viewport with black bars.
        uint32_t fit_w, fit_h;
        if (static_cast<uint64_t>(b_width) * d_height >= static_cast<uint64_t>(d_width) * b_height) {
            fit_w = d_width;
            fit_h = static_cast<uint32_t>((static_cast<uint64_t>(b_height) * d_width + b_width / 2) / b_width);
            if (fit_h < 1) fit_h = 1;
            if (fit_h > d_height) fit_h = d_height;
        } else {
            fit_h = d_height;
            fit_w = static_cast<uint32_t>((static_cast<uint64_t>(b_width) * d_height + b_height / 2) / b_height);
            if (fit_w < 1) fit_w = 1;
            if (fit_w > d_width) fit_w = d_width;
        }

        const uint32_t off_x = (d_width - fit_w) / 2;
        const uint32_t off_y = (d_height - fit_h) / 2;

        if (off_y > 0) {
            portapack::display.fill_rectangle(
                {rect.left(), rect.top(), static_cast<Dim>(d_width), static_cast<Dim>(off_y)},
                Color::black());
        }
        const uint32_t bottom_y = off_y + fit_h;
        if (bottom_y < d_height) {
            portapack::display.fill_rectangle(
                {rect.left(), static_cast<Coord>(rect.top() + bottom_y), static_cast<Dim>(d_width), static_cast<Dim>(d_height - bottom_y)},
                Color::black());
        }
        if (off_x > 0) {
            portapack::display.fill_rectangle(
                {rect.left(), static_cast<Coord>(rect.top() + off_y), static_cast<Dim>(off_x), static_cast<Dim>(fit_h)},
                Color::black());
        }
        const uint32_t right_x = off_x + fit_w;
        if (right_x < d_width) {
            portapack::display.fill_rectangle(
                {static_cast<Coord>(rect.left() + right_x), static_cast<Coord>(rect.top() + off_y), static_cast<Dim>(d_width - right_x), static_cast<Dim>(fit_h)},
                Color::black());
        }

        // Follow the BMP's on-disk row order so FatFs reads sequentially forward.
        uint32_t last_by = UINT32_MAX;
        const int32_t dy_start = bottomup ? static_cast<int32_t>(fit_h - 1) : 0;
        const int32_t dy_end = bottomup ? -1 : static_cast<int32_t>(fit_h);
        const int32_t dy_step = bottomup ? -1 : 1;

        for (int32_t dy = dy_start; dy != dy_end; dy += dy_step) {
            const uint32_t by = static_cast<uint32_t>((static_cast<uint64_t>(dy) * b_height) / fit_h);
            if (by != last_by) {
                bool ok = false;
                if (bmp.seek(0, by)) {
                    if (fit_w == b_width) {
                        ok = bmp.read_next_px_cnt(line, fit_w, false);
                    } else if (fit_w > b_width) {
                        ok = bmp.read_next_px_cnt(line, b_width, false);
                        if (ok) {
                            // Expand b_width -> fit_w in-place backwards without per-pixel division.
                            uint32_t sx = b_width - 1;
                            uint32_t rem = fit_w - b_width;
                            for (int32_t dx = static_cast<int32_t>(fit_w) - 1; dx >= 0; --dx) {
                                line[dx] = line[sx];
                                if (rem >= b_width) {
                                    rem -= b_width;
                                } else {
                                    rem += fit_w - b_width;
                                    if (sx > 0) --sx;
                                }
                            }
                        }
                    } else {
                        ok = bmp.read_row_scaled(line, fit_w, b_width);
                    }
                }
                if (!ok) {
                    for (uint32_t x = 0; x < fit_w; ++x) line[x] = Color::black();
                }
                last_by = by;
            }
            portapack::display.draw_pixels(
                {static_cast<Coord>(rect.left() + off_x), static_cast<Coord>(rect.top() + off_y + dy), static_cast<Dim>(fit_w), 1},
                line,
                fit_w);
        }

        delete[] line;
        return;
    }

    // Manual integer zoom mode.
    uint32_t last_by = UINT32_MAX;
    const int32_t y_start = bottomup ? static_cast<int32_t>(d_height - 1) : 0;
    const int32_t y_end = bottomup ? -1 : static_cast<int32_t>(d_height);
    const int32_t y_step = bottomup ? -1 : 1;

    for (int32_t y = y_start; y != y_end; y += y_step) {
        const uint32_t by = cy + ((zoom < 0) ? (static_cast<uint32_t>(y) * static_cast<uint32_t>(-zoom))
                                             : (static_cast<uint32_t>(y) / static_cast<uint32_t>(zoom)));
        if (by != last_by) get_line(line, cx, by, d_width);
        last_by = by;
        portapack::display.draw_pixels({rect.left(), static_cast<Coord>(rect.top() + y), static_cast<Dim>(d_width), 1}, line, d_width);
    }
    delete[] line;
}

int8_t BMPViewer::get_zoom() {
    return zoom;
}

BMPViewer::BMPViewer(Rect parent_rect)
    : Widget{parent_rect} {
    set_focusable(true);
}

BMPViewer::BMPViewer(Rect parent_rect, const std::filesystem::path& file)
    : Widget{parent_rect} {
    set_focusable(true);
    load_bmp(file);
}

void BMPViewer::on_focus() {
    set_highlighted(true);
}

void BMPViewer::on_blur() {
    set_dirty();
}

void BMPViewer::reset_pos() {
    if (!bmp.is_loaded()) return;
    cx = 0;
    cy = 0;
    zoom = 0;
    set_dirty();
}

bool BMPViewer::on_key(const KeyEvent key) {
    if (!bmp.is_loaded()) return false;
    if (key == KeyEvent::Up) {
        return move_pos(0, -static_cast<int32_t>(mvy));
    }
    if (key == KeyEvent::Down) {
        return move_pos(0, static_cast<int32_t>(mvy));
    }
    if (key == KeyEvent::Left) {
        return move_pos(-static_cast<int32_t>(mvx), 0);
    }
    if (key == KeyEvent::Right) {
        return move_pos(static_cast<int32_t>(mvx), 0);
    }
    if (key == KeyEvent::Select) {
        if (!enter_pass) {
            reset_pos();
            return true;
        }
    }
    return false;
}

bool BMPViewer::on_encoder(EncoderEvent delta) {
    if (!bmp.is_loaded()) return false;
    if (delta > 0) {
        if (zoom == 0) {
            set_zoom((zoom_fit == -2) ? 1 : (zoom_fit + 1));
        } else {
            set_zoom(zoom + delta);
        }
        return true;
    }
    if (delta < 0) {
        if (zoom == 0) {
            set_zoom((zoom_fit == 1) ? -2 : (zoom_fit - 1));
        } else if (zoom == 1) {
            set_zoom(-2);
        } else {
            set_zoom(zoom + delta);
        }
        return true;
    }
    return false;
}

// sets if the enter key should be passed to parent or handled. true = pass it, false = handle as reset pos+zoom
void BMPViewer::set_enter_pass(bool pass) {
    enter_pass = pass;
}

bool BMPViewer::get_enter_pass() {
    return enter_pass;
}

bool BMPViewer::on_keyboard(const KeyboardEvent event) {
    if (!bmp.is_loaded()) return false;
    if (event == '+') {
        if (zoom == 0) {
            set_zoom((zoom_fit == -2) ? 1 : (zoom_fit + 1));
        } else {
            set_zoom(zoom + 1);
        }
        return true;
    }
    if (event == '-') {
        if (zoom == 0) {
            set_zoom((zoom_fit == 1) ? -2 : (zoom_fit - 1));
        } else if (zoom == 1) {
            set_zoom(-2);
        } else {
            set_zoom(zoom - 1);
        }
        return true;
    }
    return false;
}

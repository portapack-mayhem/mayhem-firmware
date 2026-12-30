/*
 * Copyright (C) 2024 HTotoo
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

#include "bmpfile.hpp"

bool BMPFile::is_loaded() {
    return is_opened;
}

// fix height info
uint32_t BMPFile::get_real_height() {
    if (!is_opened) return 0;
    return bmp_header.height >= 0 ? (uint32_t)bmp_header.height : (uint32_t)(-1 * bmp_header.height);
}

// get bmp width
uint32_t BMPFile::get_width() {
    if (!is_opened) return 0;
    return bmp_header.width;
}

// get if the rows are bottom up (for most bmp), or up to bottom (negative height, we use it for write)
bool BMPFile::is_bottomup() {
    return (bmp_header.height >= 0);
}

BMPFile::~BMPFile() {
    close();
}

// closes file
void BMPFile::close() {
    is_opened = false;
    bmpimage.close();
}

// creates a new bmp file. hardcoded to 3 byte (24-bit) colour depth
bool BMPFile::create(const std::filesystem::path& file, uint32_t x, uint32_t y) {
    is_opened = false;
    is_read_only = true;
    bmpimage.close();  // if already open, close before open a new
    if (file_exists(file)) {
        delete_file(file);  // overwrite
    }
    auto result = bmpimage.open(file, false, true);
    if (!result.value().ok()) return false;
    file_pos = 0;
    pending_bytes = 0;
    byte_per_row = (x * 3 % 4 == 0) ? x * 3 : (x * 3 + (4 - ((x * 3) % 4)));  // with padding
    bmpimage.seek(file_pos);
    bmp_header.signature = 0x4D42;
    bmp_header.planes = 1;
    bmp_header.compression = 0;
    bmp_header.bpp = 24;  // 3 byte depth
    bmp_header.width = x;
    bmp_header.height = 0;  // for now, will expand
    bmp_header.image_data = 0x36;
    bmp_header.BIH_size = 0x28;
    bmp_header.h_res = 100;
    bmp_header.v_res = 100;
    byte_per_px = 3;
    type = 1;
    bmp_header.size = sizeof(bmp_header) + get_real_height() * byte_per_row;  // with padding! --will update later with expand
    bmp_header.data_size = bmp_header.size - sizeof(bmp_header_t);
    bmp_header.colors_count = 0;
    bmp_header.icolors_count = 0;

    bmpimage.write(&bmp_header, sizeof(bmp_header_t));
    file_pos = bmp_header.image_data;
    is_opened = true;
    is_read_only = false;
    if (!expand_y(y)) return false;  // will fill with 0, and update header data
    seek(0, 0);
    return true;
}

// opens the file and parses header data. return true on success
bool BMPFile::open(const std::filesystem::path& file, bool readonly) {
    is_opened = false;
    is_read_only = true;
    bmpimage.close();

    auto result = bmpimage.open(file, readonly, false);
    if (!result.value().ok()) return false;
    file_pos = 0;
    bmpimage.seek(file_pos);
    bmpimage.read(&bmp_header, sizeof(bmp_header_t));
    if (!((bmp_header.signature == 0x4D42) &&
          (bmp_header.planes == 1) &&
          (bmp_header.compression == 0 || bmp_header.compression == 3))) {
        bmpimage.close();
        return false;
    }

    switch (bmp_header.bpp) {
        case 8:
            type = 4;
            byte_per_px = 1;
            // bmpimage.seek(sizeof(bmp_header_t));
            // bmpimage.read(color_palette, 1024);
            bmpimage.close();
            return false;  // niy
            break;

        case 16:
            byte_per_px = 2;
            type = 5;
            if (bmp_header.compression == 3) {
                bmpimage.close();
                return false;
            }  // niy

            break;
        case 24:
            type = 1;
            byte_per_px = 3;
            break;
        case 32:
            type = 2;
            byte_per_px = 4;
            break;
        default:
            // not supported
            bmpimage.close();
            return false;
    }
    byte_per_row = (bmp_header.width * byte_per_px + 3) & ~3;
    file_pos = bmp_header.image_data;
    is_opened = true;
    is_read_only = readonly;
    currx = 0;
    curry = 0;
    return true;
}

// jumps to next pixel. false on the end
bool BMPFile::advance_curr_px(uint32_t num = 1) {
    if (curry >= get_real_height()) return false;
    uint32_t rowsToAdvance = (currx + num) / bmp_header.width;
    uint32_t nx = (currx + num) % bmp_header.width;
    uint32_t ny = curry + rowsToAdvance;
    if (ny >= get_real_height()) {
        return false;
    }
    seek(nx, ny);
    return true;
}

// reads next px, then advance the pos (and seek). return false on error
bool BMPFile::read_next_px(ui::Color& px, bool seek = true) {
    if (!is_opened) return false;
    uint8_t buffer[4];
    auto res = bmpimage.read(buffer, byte_per_px);
    if (res.is_error()) return false;
    switch (type) {
        case 5: {
            // ARGB1555
            uint16_t val = buffer[0] | (buffer[1] << 8);
            // Extract components
            //*a = (val >> 15) & 0x01;            // 1-bit alpha
            uint8_t r = (val >> 10) & 0x1F;  // 5-bit red
            uint8_t g = (val >> 5) & 0x1F;   // 5-bit green
            uint8_t b = (val) & 0x1F;        // 5-bit blue
            // expand
            r = (r << 3) | (r >> 2);
            g = (g << 3) | (g >> 2);
            b = (b << 3) | (b >> 2);
            px = ui::Color(r, g, b);
            break;
        }
        case 2:  // 32
            px = ui::Color(buffer[2], buffer[1], buffer[0]);
            break;

        case 4: {  // 8-bit
            // uint8_t index = buffer[0];
            //  px = ui::Color(color_palette[index][2], color_palette[index][1], color_palette[index][0]);  // Palette is BGR
            // px = ui::Color(buffer[0]);  // niy, since needs a lot of ram for the palette
            break;
        }
        case 1:  // 24
        default:
            px = ui::Color(buffer[2], buffer[1], buffer[0]);
            break;
    }
    if (seek) advance_curr_px();
    return true;
}

static inline ui::Color decode_bmp_px(uint8_t type, const uint8_t* p) __attribute__((always_inline));
static inline ui::Color decode_bmp_px(uint8_t type, const uint8_t* p) {
    switch (type) {
        case 5: {
            // ARGB1555
            uint16_t val = static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
            uint8_t r = (val >> 10) & 0x1F;
            uint8_t g = (val >> 5) & 0x1F;
            uint8_t b = val & 0x1F;
            r = (r << 3) | (r >> 2);
            g = (g << 3) | (g >> 2);
            b = (b << 3) | (b >> 2);
            return ui::Color(r, g, b);
        }
        case 2:  // 32-bit BGRA
        case 1:  // 24-bit BGR
        default:
            return ui::Color(p[2], p[1], p[0]);
    }
}

bool BMPFile::read_next_px_cnt(ui::Color* px, uint32_t count, bool seek) {
    if (!is_opened) return false;
    if (count == 0) return true;

    // Fixed 4-byte-aligned stack buffer >= 512 B so FatFs reads whole SD sectors
    // directly via aligned SDIO DMA without bouncing through fp->buf.
    alignas(4) uint8_t buffer[516];
    const size_t max_chunk = (byte_per_px == 3) ? 516U : 512U;
    size_t bytesneeded = byte_per_px * count;

        while (bytesneeded > 0) {
            const size_t currusedbytes = (bytesneeded > max_chunk) ? max_chunk : bytesneeded;
            auto res = bmpimage.read(buffer, currusedbytes);
            if (res.is_error()) return false;

                        switch (type) {
                            case 5:
                                for (size_t i = 0; i < currusedbytes; i += 2, px++) {
                                    *px = decode_bmp_px(5, &buffer[i]);
                                }
                                break;
                            case 2:
                                for (size_t i = 0; i < currusedbytes; i += 4, px++) {
                                    *px = ui::Color(buffer[i + 2], buffer[i + 1], buffer[i]);
                                    }
                                        break;
                                    case 4:
                                        px += currusedbytes;
                                        break;
                                    case 1:
                                    default:
                                        for (size_t i = 0; i < currusedbytes; i += 3, px++) {
                                            *px = ui::Color(buffer[i + 2], buffer[i + 1], buffer[i]);
                                }
                                break;
                        }
                        bytesneeded -= currusedbytes;
                    }
                        if (seek) advance_curr_px(count);
                        return true;
                }

                bool BMPFile::read_row_strided(ui::Color * px, uint32_t count, uint32_t step_px) {
                    if (!is_opened) return false;
                    if (count == 0) return true;
                    if (step_px <= 1) return read_next_px_cnt(px, count, false);

                    const uint32_t step_bytes = step_px * byte_per_px;
                    if (step_bytes > 256) {
                        const size_t base_pos = file_pos;
                        for (uint32_t i = 0; i < count; ++i) {
                            if (i > 0) bmpimage.seek(base_pos + i * step_bytes);
                            if (!read_next_px(px[i], false)) return false;
                        }
                        return true;
                    }

                    alignas(4) uint8_t buffer[512];
                    uint8_t partial[4];
                    uint8_t partial_len = 0;
                    uint32_t skip = 0;
                    size_t remaining = static_cast<size_t>(count - 1) * step_bytes + byte_per_px;
                    uint32_t out_idx = 0;

                    while (remaining > 0 && out_idx < count) {
                        const size_t to_read = (remaining > sizeof(buffer)) ? sizeof(buffer) : remaining;
                        auto res = bmpimage.read(buffer, to_read);
                        if (res.is_error() || res.value() == 0) return false;
                        const size_t got = res.value();
                        remaining -= got;

                        size_t pos = 0;
                        while (pos < got && out_idx < count) {
                            if (partial_len > 0) {
                                while (partial_len < byte_per_px && pos < got) {
                                    partial[partial_len++] = buffer[pos++];
                                }
                                if (partial_len == byte_per_px) {
                                    px[out_idx++] = decode_bmp_px(type, partial);
                                    partial_len = 0;
                                    skip = step_bytes - byte_per_px;
                                }
                            } else if (skip > 0) {
                                const size_t s = (got - pos < skip) ? (got - pos) : skip;
                                pos += s;
                                skip -= s;
                            } else if (got - pos >= byte_per_px) {
                                px[out_idx++] = decode_bmp_px(type, &buffer[pos]);
                                pos += byte_per_px;
                                skip = step_bytes - byte_per_px;
                            } else {
                                while (pos < got) {
                                    partial[partial_len++] = buffer[pos++];
                                }
                            }
                        }
                    }
                    return out_idx == count;
                }

                // if you set this, then the expanded part (or the newly created) will be filled with this color. but the expansion or the creation will be slower.
                void BMPFile::set_bg_color(ui::Color background) {
                    bg = background;
                    use_bg = true;
                }

                // delete bg color. default. creation or expansion will be fast, but the file will contain random garbage. no problem if you write all pixels later.
                void BMPFile::delete_bg_color() {
                    use_bg = false;
                }

                // writes a color data to the current position, and advances 1 px. true on success, false on error
                bool BMPFile::write_next_px(ui::Color & px) {
                    if (!is_opened || is_read_only) return false;
                    uint8_t buffer[4];
                    switch (type) {
                        case 5:
                        case 0:  // R5G6B5
                        case 3:  // A1R5G5B5
                            if (!type) {
                                buffer[0] = (px.r() << 3) | (px.g() >> 3);
                                buffer[1] = (px.g() << 5) | px.b();
                            } else {
                                buffer[0] = (1 << 7) | (px.r() << 2) | (px.g() >> 3);
                                buffer[1] = (px.g() << 5) | px.b();
                            }
                            break;
                        case 1:  // 24
                        default:
                            buffer[2] = px.r();
                            buffer[1] = px.g();
                            buffer[0] = px.b();
                            break;
                        case 2:  // 32
                            buffer[2] = px.r();
                            buffer[1] = px.g();
                            buffer[0] = px.b();
                            buffer[3] = 255;
                            break;
                        case 4:  // 8-bit
                            return false;
                    }
                    auto res = bmpimage.write(buffer, byte_per_px);
                    if (res.is_error()) return false;
                    advance_curr_px();
                    return true;
                }

                // writes raw row data (BGR, rows padded to 4 bytes) after the last row; see commit_rows()
                bool BMPFile::append_rows(const uint8_t* data, size_t bytes) {
                    if (!is_opened || is_read_only) return false;
                    const auto res = bmpimage.write(data, bytes);
                    // a full card writes less, without an error
                    if (res.is_error() || res.value() != bytes) return false;
                    pending_bytes += bytes;
                    return true;
                }

                // counts the whole rows appended since the last commit in the header, then back to the end
                bool BMPFile::commit_rows() {
                    if (!is_opened || is_read_only) return false;
                    const uint32_t rows = pending_bytes / byte_per_row;
                    if (!rows) return true;
                    const uint32_t delta = rows * byte_per_row;
                    // the rows stay pending until their header is in the file, so that a later commit tries again
                    auto header = bmp_header;
                    header.size += delta;
                    header.data_size += delta;
                    header.height = -1 * (int32_t)(get_real_height() + rows);
                    bool ok = !bmpimage.seek(0).is_error();
                    if (ok) {
                        const auto res = bmpimage.write(&header, sizeof(header));
                        ok = !res.is_error() && res.value() == sizeof(header);
                    }
                    // back to the end of the rows in any case, for the next append
                    if (bmpimage.seek(bmp_header.size + pending_bytes).is_error() || !ok) return false;
                    bmp_header = header;
                    pending_bytes -= delta;
                    return true;
                }

                // positions in the file to the given pixel. 0 based indexing
                bool BMPFile::seek(uint32_t x, uint32_t y) {
                    if (!is_opened) return false;
                    if (x >= bmp_header.width) return false;
                    if (y >= get_real_height()) return false;
                    if (!BMPFile::is_bottomup()) {
                        file_pos = bmp_header.image_data;  // nav to start pos.
                        file_pos += y * byte_per_row;
                        file_pos += x * byte_per_px;
                        bmpimage.seek(file_pos);
                        currx = x;
                        curry = y;
                    } else {
                        file_pos = bmp_header.image_data;  // nav to start pos.
                        file_pos += (get_real_height() - y - 1) * byte_per_row;
                        file_pos += x * byte_per_px;
                        bmpimage.seek(file_pos);
                        currx = x;
                        curry = y;
                    }
                    return true;
                }

                // expands the image with a delta (y). also seek's t it's begining. in bottumup format, it should be used carefully!
                bool BMPFile::expand_y_delta(uint32_t delta_y) {
                    return expand_y(get_real_height() + delta_y);
                }

                // expands the image to a new y size. also seek's t it's begining. in bottumup format, it should be used carefully!
                bool BMPFile::expand_y(uint32_t new_y) {
                    if (!is_opened) return false;  // not yet opened
                    uint32_t old_height = get_real_height();
                    if (new_y < old_height) return true;  // already bigger
                    if (is_read_only) return false;       // can't expand
                    uint32_t delta = (new_y - old_height) * byte_per_row;
                    bmp_header.size += delta;
                    bmp_header.data_size += delta;
                    bmp_header.height = -1 * new_y;  //-1*, so no bottom-up structure needed. easier to expand.
                    bmpimage.seek(0);
                    bmpimage.write(&bmp_header, sizeof(bmp_header));  // overwrite header
                    bmpimage.seek(bmp_header.size);                   // seek to new end to expand
                    // fill with bg color if needed
                    if (use_bg) {
                        seek(0, old_height);  // to the new begin
                        size_t newpxcount = ((new_y - old_height) * bmp_header.width);
                        for (size_t i = 0; i < newpxcount; ++i)
                            write_next_px(bg);
                    }

                    if (is_bottomup()) {
                        seek(0, new_y - old_height);  // seek to the new chunk begin
                    } else {
                        seek(0, curry + 1);  // seek to the begin of the new chunk
                    }
                    return true;
                }

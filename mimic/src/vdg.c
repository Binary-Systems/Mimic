/* vdg.c — MC6847 family renderer. Character glyphs come from the ROM cache. */

#include "vdg.h"

#include <stdio.h>
#include <string.h>

static uint8_t font[96][12];
static int font_ok;
static int font_t1;

static const uint32_t pal[] = {
    0x30d200, 0xc1e500, 0x4c3ab4, 0x9a3236,
    0xbfc8ad, 0x41af71, 0xc84ef0, 0xd47f00,
    0x263016, 0x30d200, 0x263016, 0xbfc8ad,
    0x007c00, 0x30d200, 0x6b2700, 0xffb700
};

static int load_file(const char *path, uint8_t *buf, int cap, int *n_out)
{
    FILE *f = fopen(path, "rb");
    int n;
    if (!f) return -1;
    n = (int)fread(buf, 1, (size_t)cap, f);
    fclose(f);
    *n_out = n;
    return 0;
}

static void unpack_6847(const uint8_t *raw)
{
    int ch, r, p;
    memset(font, 0, sizeof font);
    for (ch = 0; ch < 96; ch++) {
        int c = ch % 64;
        int byte_col = c >> 3;
        int bit_shift = 7 - (c & 7);
        int base_index = 28 * 8 + byte_col;
        for (r = 0; r < 7; r++, base_index += 8) {
            uint8_t glyph = 0;
            int byte_index = base_index;
            for (p = 0; p < 5; p++, byte_index -= 56) {
                int pixel = (raw[byte_index] >> bit_shift) & 1;
                glyph |= (uint8_t)(pixel << (5 - p));
            }
            /* MAME places the 5-wide glyph in bits 5..1. Shift so bit 7
             * is the left pixel, matching the 6847T1 8-wide rows. */
            font[ch][3 + r] = (uint8_t)(glyph << 2);
        }
    }
}

int vdg_load_font(const char *path, int kind)
{
    uint8_t raw[1152];
    int n = 0;
    font_ok = 0;
    font_t1 = 0;
    memset(font, 0, sizeof font);
    if (!path || load_file(path, raw, (int)sizeof raw, &n) < 0) return -1;
    if (kind == VDG_FONT_6847T1) {
        int i, j;
        if (n != 1152) return -1;
        for (i = 0; i < 96; i++)
            for (j = 0; j < 12; j++)
                font[i][j] = raw[i * 12 + j];
        font_t1 = 1;
    } else {
        if (n != 280) return -1;
        unpack_6847(raw);
    }
    font_ok = 1;
    return 0;
}

int vdg_font_ready(void) { return font_ok; }

void vdg_glyph(int ch, uint8_t rows[12])
{
    int idx = 0;
    if (!rows) return;
    memset(rows, 0, 12);
    if (!font_ok) return;
    if (ch >= 'a' && ch <= 'z' && font_t1)
        idx = (ch - 'a' + 1) + 64;
    else if (ch >= 0x40 && ch <= 0x5F)
        idx = ch - 0x40;
    else if (ch >= 0x20 && ch <= 0x3F)
        idx = ch;
    else if (ch >= 0x60 && ch <= 0x7F && font_t1)
        idx = (ch - 0x40);
    if (idx < 0) idx = 0;
    if (idx > 95) idx = 95;
    memcpy(rows, font[idx], 12);
}

static void putpx(uint32_t *rgb, int stride, int x, int y, uint32_t c)
{
    if (x < 0 || y < 0 || x >= VDG_W || y >= VDG_H) return;
    rgb[y * stride + x] = c;
}

static uint8_t vdg_byte(const uint8_t *mem, uint16_t base, int off)
{
    return mem[(uint16_t)(base + off)];
}

static void draw_glyph(uint32_t *rgb, int stride, int cx, int cy,
                       const uint8_t rows[12], uint32_t fg, uint32_t bg)
{
    int r, p;
    for (r = 0; r < 12; r++) {
        uint8_t bits = rows[r];
        for (p = 0; p < 8; p++) {
            int on = (bits >> (7 - p)) & 1;
            putpx(rgb, stride, VDG_BORDER_X + cx * 8 + p,
                  VDG_BORDER_Y + cy * 12 + r, on ? fg : bg);
        }
    }
}

static void draw_sg4(uint32_t *rgb, int stride, int cx, int cy, uint8_t code)
{
    uint32_t fg = pal[(code >> 4) & 7];
    uint32_t bg = pal[8];
    int y, x;
    for (y = 0; y < 12; y++) {
        int top = y < 6;
        for (x = 0; x < 8; x++) {
            int left = x < 4;
            int bit = top ? (left ? 3 : 2) : (left ? 1 : 0);
            int on = (code >> bit) & 1;
            putpx(rgb, stride, VDG_BORDER_X + cx * 8 + x,
                  VDG_BORDER_Y + cy * 12 + y, on ? fg : bg);
        }
    }
}

static void draw_sg6(uint32_t *rgb, int stride, int cx, int cy, uint8_t code, int css)
{
    uint32_t fg = pal[((css ? 4 : 0) + ((code >> 6) & 3))];
    uint32_t bg = pal[8];
    int y, x;
    for (y = 0; y < 12; y++) {
        int slice = y / 4;
        for (x = 0; x < 8; x++) {
            int left = x < 4;
            int bit = (2 - slice) * 2 + (left ? 1 : 0);
            int on = (code >> bit) & 1;
            putpx(rgb, stride, VDG_BORDER_X + cx * 8 + x,
                  VDG_BORDER_Y + cy * 12 + y, on ? fg : bg);
        }
    }
}

static int gfx_bpr(int gm)
{
    static const int bpr[8] = { 16, 16, 32, 16, 32, 16, 32, 32 };
    return bpr[gm & 7];
}

static int gfx_rows(int gm)
{
    static const int rows[8] = { 64, 64, 64, 96, 96, 192, 192, 192 };
    return rows[gm & 7];
}

static void draw_graphics(const uint8_t *mem, uint16_t base, int gm, int css,
                          uint32_t *rgb, int stride)
{
    int bpr = gfx_bpr(gm);
    int rows = gfx_rows(gm);
    int y, x;
    int two = gm & 1;
    for (y = 0; y < VDG_ACTIVE_H; y++) {
        int src_y = y * rows / VDG_ACTIVE_H;
        for (x = 0; x < VDG_ACTIVE_W; x++) {
            uint32_t c;
            if (two) {
                int px = x * (bpr * 8) / VDG_ACTIVE_W;
                uint8_t b = vdg_byte(mem, base, src_y * bpr + (px >> 3));
                int on = (b >> (7 - (px & 7))) & 1;
                if (css) c = pal[on ? 11 : 10];
                else c = pal[on ? 9 : 8];
            } else {
                int px = x * (bpr * 4) / VDG_ACTIVE_W;
                uint8_t b = vdg_byte(mem, base, src_y * bpr + (px >> 2));
                int pair = (b >> (6 - 2 * (px & 3))) & 3;
                c = pal[(css ? 4 : 0) + pair];
            }
            putpx(rgb, stride, VDG_BORDER_X + x, VDG_BORDER_Y + y, c);
        }
    }
}

void vdg_render(const uint8_t *mem, uint16_t base, uint8_t pia_b,
                int inv_bit6_high, int t1_lower,
                uint32_t *rgb, int stride)
{
    int ag = (pia_b >> 7) & 1;
    int gm = (pia_b >> 4) & 7;
    int css = (pia_b >> 3) & 1;
    uint32_t border = ag ? pal[css ? 4 : 0] : pal[8];
    int x, y, r, c;

    if (!rgb || stride < VDG_W) return;
    for (y = 0; y < VDG_H; y++)
        for (x = 0; x < VDG_W; x++)
            rgb[y * stride + x] = border;
    if (!mem) return;

    if (ag) {
        draw_graphics(mem, base, gm, css, rgb, stride);
        return;
    }

    for (r = 0; r < 16; r++) {
        for (c = 0; c < 32; c++) {
            uint8_t code = vdg_byte(mem, base, r * 32 + c);
            if (code & 0x80) {
                if (!font_t1 && (gm & 1)) draw_sg6(rgb, stride, c, r, code, css);
                else draw_sg4(rgb, stride, c, r, code);
            } else {
                uint8_t rows[12];
                int inv = inv_bit6_high ? ((code & 0x40) != 0) : ((code & 0x40) == 0);
                int ch = code & 0x3F;
                uint32_t fg = pal[css ? 15 : 13];
                uint32_t bg = pal[css ? 14 : 12];
                if (font_t1 && t1_lower && (gm & 1) && !inv && ch < 32)
                    ch += 64;
                if (ch > 95) ch = 95;
                memcpy(rows, font[ch], 12);
                if (!font_ok) memset(rows, 0, 12);
                if (inv) {
                    uint32_t tmp = fg;
                    fg = bg;
                    bg = tmp;
                }
                draw_glyph(rgb, stride, c, r, rows, fg, bg);
            }
        }
    }
}

/* glass.c — EXORterm glass decode, selection, and key queue. */

#include "glass.h"
#include "vdg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int opened;
static int close_req;
static uint8_t cells[GLASS_ROWS][GLASS_COLS];
static uint8_t invert[GLASS_ROWS][GLASS_COLS];
static int cursor_col = -1;
static int cursor_row = -1;
static int invert_video;
static int cols_now = GLASS_COLS;
static int rows_now = GLASS_ROWS;
static int vdg_on;
static int vdg_w = VDG_W;
static int vdg_h = VDG_H;
static int vdg_cw = 8;
static int vdg_ch = 12;
static uint32_t vdg_rgb[GLASS_VDG_MAX_H * GLASS_VDG_MAX_W];

int glass_cols(void) { return cols_now; }
int glass_rows(void) { return rows_now; }

void glass_set_size(int cols, int rows)
{
    if (cols < 1) cols = 1;
    if (rows < 1) rows = 1;
    if (cols > GLASS_COLS) cols = GLASS_COLS;
    if (rows > GLASS_ROWS) rows = GLASS_ROWS;
    cols_now = cols;
    rows_now = rows;
}

static unsigned char keyq[4096];
static int key_r, key_w, key_n;

static int sel_on, sel_dragging, sel_moved, sel_kind;
static int a_col, a_row, f_col, f_row;

static int clampi(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int reading_before(int ac, int ar, int fc, int fr)
{
    return ar < fr || (ar == fr && ac <= fc);
}

static int char_class(uint8_t ch)
{
    if (ch == ' ') return 0;
    if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') ||
        (ch >= 'a' && ch <= 'z') || ch == '_' || ch == '-' || ch == '.' ||
        ch == '/' || ch == '~' || ch == '@' || ch == ':' || ch == '+')
        return 1;
    return (int)ch + 2;
}

static int sel_span_of(const uint8_t grid[GLASS_ROWS][GLASS_COLS],
                       int ac, int ar, int fc, int fr, int kind,
                       int *c0, int *r0, int *c1, int *r1)
{
    int left, right, fl, frt;
    ac = clampi(ac, 0, cols_now - 1);
    fc = clampi(fc, 0, cols_now - 1);
    ar = clampi(ar, 0, rows_now - 1);
    fr = clampi(fr, 0, rows_now - 1);
    if (kind == GLASS_SEL_LINE) {
        if (reading_before(ac, ar, fc, fr)) {
            *c0 = 0; *r0 = ar; *c1 = cols_now - 1; *r1 = fr;
        } else {
            *c0 = 0; *r0 = fr; *c1 = cols_now - 1; *r1 = ar;
        }
        return 1;
    }
    if (kind == GLASS_SEL_WORD) {
        int kind_a = char_class(grid[ar][ac]);
        int kind_f = char_class(grid[fr][fc]);
        left = ac;
        while (left > 0 && char_class(grid[ar][left - 1]) == kind_a) left--;
        right = ac;
        while (right + 1 < cols_now && char_class(grid[ar][right + 1]) == kind_a) right++;
        fl = fc;
        while (fl > 0 && char_class(grid[fr][fl - 1]) == kind_f) fl--;
        frt = fc;
        while (frt + 1 < cols_now && char_class(grid[fr][frt + 1]) == kind_f) frt++;
        if (reading_before(ac, ar, fc, fr)) {
            *c0 = left; *r0 = ar; *c1 = frt; *r1 = fr;
        } else {
            *c0 = fl; *r0 = fr; *c1 = right; *r1 = ar;
        }
        return 1;
    }
    if (reading_before(ac, ar, fc, fr)) {
        *c0 = ac; *r0 = ar; *c1 = fc; *r1 = fr;
    } else {
        *c0 = fc; *r0 = fr; *c1 = ac; *r1 = ar;
    }
    return 1;
}

void glass_decode_exorterm(const uint8_t *vram,
                           uint8_t out[GLASS_ROWS][GLASS_COLS],
                           uint8_t inv[GLASS_ROWS][GLASS_COLS])
{
    int r, c;
    for (r = 0; r < GLASS_ROWS; r++) {
        int non_display = 0;
        for (c = 0; c < GLASS_COLS; c++) {
            uint8_t code = vram[r * GLASS_COLS + c];
            uint8_t ch;
            int rev = 0;
            if (code & 0x80) {
                non_display = (code & 0x08) ? 1 : 0;
                ch = ' ';
            } else if (non_display) {
                ch = ' ';
            } else {
                ch = (uint8_t)(code & 0x7F);
                if (ch < 0x20) ch = ' ';
            }
            out[r][c] = ch;
            if (inv) inv[r][c] = (uint8_t)rev;
        }
    }
}

void glass_decode_vdg(const uint8_t *vram, int cols, int rows,
                      uint8_t out[GLASS_ROWS][GLASS_COLS],
                      uint8_t inv[GLASS_ROWS][GLASS_COLS],
                      int t1_lower)
{
    int r, c;
    if (cols > GLASS_COLS) cols = GLASS_COLS;
    if (rows > GLASS_ROWS) rows = GLASS_ROWS;
    for (r = 0; r < GLASS_ROWS; r++) {
        for (c = 0; c < GLASS_COLS; c++) {
            uint8_t ch = ' ';
            uint8_t rev = 0;
            if (r < rows && c < cols && vram) {
                uint8_t code = vram[r * cols + c];
                ch = (uint8_t)(code & 0x3F);
                if (ch < 0x20) ch = (uint8_t)(ch + 0x40);
                rev = (code & 0x40) ? 0 : 1;
                if (t1_lower && !(code & 0x80) && (code & 0x40) &&
                    (code & 0x3F) >= 1 && (code & 0x3F) <= 26)
                    ch = (uint8_t)('a' + (code & 0x3F) - 1);
                if (code & 0x80) {
                    /* Semigraphics 4: empty $80 is blank; other patterns
                     * including the Color BASIC cursor are a block. */
                    ch = (code & 0x0F) ? '#' : ' ';
                    rev = 0;
                }
            }
            out[r][c] = ch;
            if (inv) inv[r][c] = rev;
        }
    }
}

void glass_decode_apf(const uint8_t *vram, int cols, int rows,
                      uint8_t out[GLASS_ROWS][GLASS_COLS],
                      uint8_t inv[GLASS_ROWS][GLASS_COLS])
{
    int r, c;
    if (cols > GLASS_COLS) cols = GLASS_COLS;
    if (rows > GLASS_ROWS) rows = GLASS_ROWS;
    for (r = 0; r < GLASS_ROWS; r++) {
        for (c = 0; c < GLASS_COLS; c++) {
            uint8_t ch = ' ';
            uint8_t rev = 0;
            if (r < rows && c < cols && vram) {
                uint8_t code = vram[r * cols + c];
                if (code & 0x80) {
                    /* $80 is the BIOS blank. Other bit-7 cells are
                     * MC6847 semigraphics blocks. */
                    ch = (code & 0x0F) ? '#' : ' ';
                } else {
                    ch = (uint8_t)(code & 0x3F);
                    if (ch < 0x20) ch = (uint8_t)(ch + 0x40);
                    rev = (code & 0x40) ? 1 : 0;
                }
            }
            out[r][c] = ch;
            if (inv) inv[r][c] = rev;
        }
    }
}

int glass_selection_text(const uint8_t grid[GLASS_ROWS][GLASS_COLS],
                         int ac, int ar, int fc, int fr, int kind,
                         char *out, int cap)
{
    int c0, r0, c1, r1, r, n = 0;
    if (!out || cap < 2) return 0;
    sel_span_of(grid, ac, ar, fc, fr, kind, &c0, &r0, &c1, &r1);
    for (r = r0; r <= r1; r++) {
        int start = (r == r0) ? c0 : 0;
        int end = (r == r1) ? c1 : cols_now - 1;
        int c, line0 = n;
        for (c = start; c <= end && n < cap - 1; c++)
            out[n++] = (char)grid[r][c];
        while (n > line0 && out[n - 1] == ' ') n--;
        if (r != r1 && n < cap - 1) out[n++] = '\n';
    }
    if (kind == GLASS_SEL_LINE && n < cap - 1) out[n++] = '\n';
    out[n] = 0;
    return n;
}

int glass_screen_text(const uint8_t grid[GLASS_ROWS][GLASS_COLS], char *out, int cap)
{
    return glass_selection_text(grid, 0, 0, cols_now - 1, rows_now - 1,
                                GLASS_SEL_CELLS, out, cap);
}

void glass_set_vdg(int on) { vdg_on = on ? 1 : 0; }
int glass_is_vdg(void) { return vdg_on; }
int glass_vdg_width(void) { return vdg_w; }
int glass_vdg_height(void) { return vdg_h; }
int glass_vdg_cell_w(void) { return vdg_cw; }
int glass_vdg_cell_h(void) { return vdg_ch; }

void glass_set_vdg_geom(int w, int h, int cell_w, int cell_h)
{
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w > GLASS_VDG_MAX_W) w = GLASS_VDG_MAX_W;
    if (h > GLASS_VDG_MAX_H) h = GLASS_VDG_MAX_H;
    if (cell_w < 1) cell_w = 8;
    if (cell_h < 1) cell_h = 12;
    vdg_w = w;
    vdg_h = h;
    vdg_cw = cell_w;
    vdg_ch = cell_h;
}

void glass_present_vdg(const uint32_t *rgb, int stride,
                       const uint8_t src[GLASS_ROWS][GLASS_COLS],
                       const uint8_t inv[GLASS_ROWS][GLASS_COLS])
{
    int y;
    if (!opened || !rgb) return;
    if (stride < vdg_w) stride = vdg_w;
    for (y = 0; y < vdg_h; y++)
        memcpy(vdg_rgb + y * vdg_w, rgb + y * stride, (size_t)vdg_w * sizeof(uint32_t));
    memcpy(cells, src, sizeof cells);
    if (inv) memcpy(invert, inv, sizeof invert);
    else memset(invert, 0, sizeof invert);
    cursor_col = -1;
    cursor_row = -1;
    invert_video = 0;
    glass_plat_redraw();
}

void glass_vdg_frame(uint32_t *rgb, int stride)
{
    int y;
    if (!rgb) return;
    if (stride < vdg_w) stride = vdg_w;
    for (y = 0; y < vdg_h; y++)
        memcpy(rgb + y * stride, vdg_rgb + y * vdg_w, (size_t)vdg_w * sizeof(uint32_t));
}

int glass_want(void)
{
    const char *env = getenv("MIMIC_GLASS");
    if (env && strcmp(env, "0") == 0) return 0;
    if (!glass_plat_available()) return 0;
    if (env && strcmp(env, "1") == 0) return 1;
    return isatty(STDIN_FILENO) || isatty(STDOUT_FILENO);
}

int glass_open(const char *title)
{
    if (opened) return 0;
    memset(cells, ' ', sizeof cells);
    memset(invert, 0, sizeof invert);
    memset(vdg_rgb, 0, sizeof vdg_rgb);
    key_r = key_w = key_n = 0;
    sel_on = sel_dragging = sel_moved = 0;
    close_req = 0;
    if (glass_plat_open(title ? title : "EXORterm")) return -1;
    opened = 1;
    return 0;
}

void glass_close(void)
{
    if (!opened) return;
    glass_plat_close();
    opened = 0;
}

int glass_is_open(void) { return opened; }

void glass_pump(void)
{
    if (!opened) return;
    glass_plat_pump();
}

void glass_present(const uint8_t src[GLASS_ROWS][GLASS_COLS],
                   const uint8_t inv[GLASS_ROWS][GLASS_COLS],
                   int cx, int cy, int inv_video)
{
    if (!opened) return;
    memcpy(cells, src, sizeof cells);
    if (inv) memcpy(invert, inv, sizeof invert);
    else memset(invert, 0, sizeof invert);
    cursor_col = cx;
    cursor_row = cy;
    invert_video = inv_video ? 1 : 0;
    glass_plat_redraw();
}

int glass_key(void)
{
    int ch;
    if (key_n <= 0) return -1;
    ch = keyq[key_r];
    key_r = (key_r + 1) % (int)sizeof keyq;
    key_n--;
    return ch;
}

void glass_frame(uint8_t out[GLASS_ROWS][GLASS_COLS],
                 uint8_t inv[GLASS_ROWS][GLASS_COLS],
                 int *cx, int *cy, int *inv_video)
{
    memcpy(out, cells, sizeof cells);
    memcpy(inv, invert, sizeof invert);
    if (cx) *cx = cursor_col;
    if (cy) *cy = cursor_row;
    if (inv_video) *inv_video = invert_video;
}

void glass_push_key(int ch)
{
    if (ch < 0) return;
    if (ch == '\n') ch = '\r';
    if (key_n >= (int)sizeof keyq) return;
    keyq[key_w] = (unsigned char)(ch & 0xFF);
    key_w = (key_w + 1) % (int)sizeof keyq;
    key_n++;
}

void glass_paste_text(const char *text)
{
    if (!text) return;
    while (*text) {
        unsigned char ch = (unsigned char)*text++;
        if (ch == '\n') ch = '\r';
        glass_push_key(ch);
    }
}

void glass_sel_begin(int col, int row, int clicks, int shift)
{
    col = clampi(col, 0, cols_now - 1);
    row = clampi(row, 0, rows_now - 1);
    if (shift && sel_on) {
        f_col = col;
        f_row = row;
        sel_kind = GLASS_SEL_CELLS;
        sel_moved = 1;
        sel_dragging = 1;
        return;
    }
    a_col = f_col = col;
    a_row = f_row = row;
    if (clicks >= 3) sel_kind = GLASS_SEL_LINE;
    else if (clicks == 2) sel_kind = GLASS_SEL_WORD;
    else sel_kind = GLASS_SEL_CELLS;
    sel_on = clicks >= 2;
    sel_moved = 0;
    sel_dragging = 1;
}

void glass_sel_drag(int col, int row)
{
    if (!sel_dragging) return;
    f_col = clampi(col, 0, cols_now - 1);
    f_row = clampi(row, 0, rows_now - 1);
    sel_moved = 1;
    sel_on = 1;
}

void glass_sel_end(void)
{
    if (!sel_dragging) return;
    sel_dragging = 0;
    if (sel_kind == GLASS_SEL_CELLS && !sel_moved) {
        sel_on = 0;
        return;
    }
    sel_on = 1;
    glass_copy(0);
}

int glass_sel_live(void) { return sel_on; }

int glass_sel_span(int *c0, int *r0, int *c1, int *r1)
{
    if (!sel_on) return 0;
    return sel_span_of(cells, a_col, a_row, f_col, f_row, sel_kind, c0, r0, c1, r1);
}

void glass_copy(int whole_if_empty)
{
    char text[GLASS_ROWS * (GLASS_COLS + 1) + 2];
    int n;
    if (sel_on) {
        n = glass_selection_text(cells, a_col, a_row, f_col, f_row, sel_kind,
                                 text, (int)sizeof text);
        if (n > 0) glass_plat_clipboard_set(text);
        return;
    }
    if (!whole_if_empty) return;
    n = glass_screen_text(cells, text, (int)sizeof text);
    if (n > 0) glass_plat_clipboard_set(text);
}

void glass_cut(void)
{
    /* The glass has no caret to delete. Cut copies the same screen text. */
    glass_copy(1);
}

void glass_paste_clipboard(void)
{
    char *text = glass_plat_clipboard_get();
    if (!text) return;
    glass_paste_text(text);
    free(text);
}

void glass_request_close(void) { close_req = 1; }

int glass_close_requested(void) { return close_req; }

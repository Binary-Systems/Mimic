/* glass.h — machine glass. Linked only into full mimicVM.
 * Buffers stay 80x24. Runtime size is 80x24 for EXORterm, 32x16
 * for CoCo 1/2, Dragon, and APF, and up to 80x24 for CoCo 3. */

#define GLASS_VDG_MAX_W 672
#define GLASS_VDG_MAX_H 256

#ifndef MIMIC_GLASS_H
#define MIMIC_GLASS_H

#include <stdint.h>

#define GLASS_COLS 80
#define GLASS_ROWS 24

enum {
    GLASS_SEL_CELLS = 0,
    GLASS_SEL_WORD = 1,
    GLASS_SEL_LINE = 2
};

/* Decode EXORterm VRAM starting at $E080. Bit 7 marks a Field Attribute
 * Code. $E8 hides that cell and the rest of the line. */
void glass_decode_exorterm(const uint8_t *vram,
                           uint8_t cells[GLASS_ROWS][GLASS_COLS],
                           uint8_t invert[GLASS_ROWS][GLASS_COLS]);

/* MC6847 alphanumeric decode. cols/rows are the visible text size.
 * Bit 7 cells are semigraphics; a solid cursor block is '#'.
 * t1_lower: 6847T1 GM0 lowercase, so $41-$5A decode as a-z. */
void glass_decode_vdg(const uint8_t *vram, int cols, int rows,
                      uint8_t cells[GLASS_ROWS][GLASS_COLS],
                      uint8_t invert[GLASS_ROWS][GLASS_COLS],
                      int t1_lower);

/* APF text decode. Bit 6 set is inverse. $80 is blank. Other bit-7
 * cells are MC6847 semigraphics blocks. */
void glass_decode_apf(const uint8_t *vram, int cols, int rows,
                      uint8_t cells[GLASS_ROWS][GLASS_COLS],
                      uint8_t invert[GLASS_ROWS][GLASS_COLS]);

void glass_set_vdg(int on);
int glass_is_vdg(void);
int glass_vdg_width(void);
int glass_vdg_height(void);
int glass_vdg_cell_w(void);
int glass_vdg_cell_h(void);
void glass_set_vdg_geom(int w, int h, int cell_w, int cell_h);
void glass_present_vdg(const uint32_t *rgb, int stride,
                       const uint8_t cells[GLASS_ROWS][GLASS_COLS],
                       const uint8_t invert[GLASS_ROWS][GLASS_COLS]);
void glass_vdg_frame(uint32_t *rgb, int stride);

int glass_cols(void);
int glass_rows(void);
void glass_set_size(int cols, int rows);

/* GIGI-style selection text. Trailing spaces on each line are dropped.
 * A line selection ends with a newline. Returns the byte count. */
int glass_selection_text(const uint8_t cells[GLASS_ROWS][GLASS_COLS],
                         int a_col, int a_row, int f_col, int f_row, int kind,
                         char *out, int cap);

int glass_screen_text(const uint8_t cells[GLASS_ROWS][GLASS_COLS],
                      char *out, int cap);

int glass_want(void);
int glass_open(const char *title);
void glass_close(void);
int glass_is_open(void);
void glass_pump(void);
void glass_present(const uint8_t cells[GLASS_ROWS][GLASS_COLS],
                   const uint8_t invert[GLASS_ROWS][GLASS_COLS],
                   int cursor_col, int cursor_row, int invert_video);
/* Next queued key or paste byte, or -1. */
int glass_key(void);

/* Shared with the platform window. */
void glass_frame(uint8_t cells[GLASS_ROWS][GLASS_COLS],
                 uint8_t invert[GLASS_ROWS][GLASS_COLS],
                 int *cursor_col, int *cursor_row, int *invert_video);
void glass_push_key(int ch);
void glass_paste_text(const char *text);
void glass_sel_begin(int col, int row, int clicks, int shift);
void glass_sel_drag(int col, int row);
void glass_sel_end(void);
int glass_sel_live(void);
int glass_sel_span(int *c0, int *r0, int *c1, int *r1);
void glass_copy(int whole_if_empty);
void glass_cut(void);
void glass_paste_clipboard(void);
void glass_request_close(void);
int glass_close_requested(void);

int glass_plat_available(void);
int glass_plat_open(const char *title);
void glass_plat_close(void);
void glass_plat_pump(void);
void glass_plat_redraw(void);
void glass_plat_clipboard_set(const char *text);
char *glass_plat_clipboard_get(void);

#endif

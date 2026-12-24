/* vdg.h — Motorola MC6847 / MC6847T1 / S68047 renderer for full mimicVM. */

#ifndef MIMIC_VDG_H
#define MIMIC_VDG_H

#include <stdint.h>

#define VDG_ACTIVE_W 256
#define VDG_ACTIVE_H 192
#define VDG_BORDER_X 16
#define VDG_BORDER_Y 12
#define VDG_W (VDG_ACTIVE_W + VDG_BORDER_X * 2)
#define VDG_H (VDG_ACTIVE_H + VDG_BORDER_Y * 2)

enum {
    VDG_FONT_6847 = 0,
    VDG_FONT_6847T1 = 1,
    VDG_FONT_S68047 = 2
};

/* Load a character generator dump. 6847 and S68047 are 280-byte packed
 * 5x7 fonts. 6847T1 is a 1152-byte 8x12 font with lowercase. */
int vdg_load_font(const char *path, int kind);
int vdg_font_ready(void);
/* 8x12 glyph rows. ch is a CoCo 3 / ASCII code; lowercase uses the 6847T1 set. */
void vdg_glyph(int ch, uint8_t rows[12]);

/* pia_b is PIA1/APF port B: bit 7 A/G, 6-4 GM2-GM0, 3 CSS.
 * inv_bit6_high: APF ties INV to D6; CoCo and Dragon invert when D6 is clear.
 * t1_lower: 6847T1 lowercase when GM0 is set. */
void vdg_render(const uint8_t *mem, uint16_t base, uint8_t pia_b,
                int inv_bit6_high, int t1_lower,
                uint32_t *rgb, int stride);

#endif

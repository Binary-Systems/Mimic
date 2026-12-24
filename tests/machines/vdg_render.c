/* Load the MC6847 character ROM and check glyph plus SG4 cursor pixels. */

#include "vdg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail(const char *msg)
{
    fprintf(stderr, "vdg_render: %s\n", msg);
    return 1;
}

int main(void)
{
    const char *home = getenv("HOME");
    char path[512];
    uint8_t mem[65536];
    uint32_t rgb[VDG_H * VDG_W];
    uint32_t green, red, black;
    int x, y, lit = 0;

    if (!home) return fail("HOME");
    snprintf(path, sizeof path, "%s/.mimic/roms/vdg/mc6847_charset.bin", home);
    if (vdg_load_font(path, VDG_FONT_6847) < 0)
        return fail("mc6847_charset.bin");
    snprintf(path, sizeof path, "%s/.mimic/roms/vdg/mc6847t1_charset_needredump.bin", home);
    if (vdg_load_font(path, VDG_FONT_6847T1) < 0)
        return fail("mc6847t1 character ROM");
    snprintf(path, sizeof path, "%s/.mimic/roms/vdg/s68047_charset_needredump.bin", home);
    if (vdg_load_font(path, VDG_FONT_S68047) < 0)
        return fail("s68047 character ROM");
    snprintf(path, sizeof path, "%s/.mimic/roms/vdg/mc6847t1_charset_needredump.bin", home);
    if (vdg_load_font(path, VDG_FONT_6847T1) < 0)
        return fail("mc6847t1 character ROM");
    memset(mem, 0x60, sizeof mem);
    mem[0x0400] = 0x01; /* 'A' */
    mem[0x0401] = 0xBF; /* solid SG4 cursor, orange */
    vdg_render(mem, 0x0400, 0x00, 0, 0, rgb, VDG_W);
    black = rgb[0];
    green = 0x30d200;
    red = 0x9a3236;
    for (y = 0; y < 12; y++)
        for (x = 0; x < 8; x++)
            if (rgb[(VDG_BORDER_Y + y) * VDG_W + VDG_BORDER_X + x] == green)
                lit++;
    if (lit < 4) return fail("A glyph from character ROM");
    if (rgb[(VDG_BORDER_Y + 2) * VDG_W + VDG_BORDER_X + 10] != red)
        return fail("SG4 cursor color");
    mem[0x0401] = 0x8F; /* same block, green */
    vdg_render(mem, 0x0400, 0x00, 0, 0, rgb, VDG_W);
    if (rgb[(VDG_BORDER_Y + 2) * VDG_W + VDG_BORDER_X + 10] != green)
        return fail("SG4 cursor recolor");
    if (black == green) return fail("border");
    printf("vdg_render ok\n");
    return 0;
}

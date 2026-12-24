/* Headless VDG decode and runtime glass size for CoCo, Dragon, and APF. */

#include "brand.h"
#include "glass.h"

#include <stdio.h>
#include <string.h>

static int fail(const char *msg)
{
    fprintf(stderr, "glass_vdg: %s\n", msg);
    return 1;
}

int main(void)
{
    uint8_t vram[32 * 16];
    uint8_t cells[GLASS_ROWS][GLASS_COLS];
    uint8_t invert[GLASS_ROWS][GLASS_COLS];
    char text[32 * 17 + 4];
    int n;

    memset(vram, 0x60, sizeof vram);
    memcpy(vram, "\x03\x0F\x0C\x0F\x12\x20\x02\x01\x13\x09\x03", 11); /* COLOR BASIC */
    vram[11] = 0x01; /* inverse A: bit 6 clear */
    glass_set_size(32, 16);
    if (glass_cols() != 32 || glass_rows() != 16)
        return fail("runtime size");
    glass_decode_vdg(vram, 32, 16, cells, invert, 0);
    if (memcmp(cells[0], "COLOR BASIC", 11) != 0)
        return fail("COLOR BASIC decode");
    if (cells[0][11] != 'A' || invert[0][11] != 1)
        return fail("inverse A");
    vram[12] = 0x41; /* 6847T1 lowercase a */
    glass_decode_vdg(vram, 32, 16, cells, invert, 1);
    if (cells[0][12] != 'a')
        return fail("6847T1 lowercase");
    vram[12] = 0xBF; /* SG4 solid block, Color BASIC cursor */
    glass_decode_vdg(vram, 32, 16, cells, invert, 0);
    if (cells[0][12] != '#')
        return fail("SG4 cursor");
    n = glass_selection_text(cells, 0, 0, 4, 0, GLASS_SEL_WORD, text, (int)sizeof text);
    if (n <= 0 || strcmp(text, "COLOR") != 0)
        return fail("word selection");
    n = glass_selection_text(cells, 0, 0, 10, 0, GLASS_SEL_LINE, text, (int)sizeof text);
    if (strcmp(text, "COLOR BASICA#\n") != 0)
        return fail("line selection");
    n = glass_selection_text(cells, 0, 0, 4, 0, GLASS_SEL_CELLS, text, (int)sizeof text);
    if (strcmp(text, "COLOR") != 0)
        return fail("drag selection");
    glass_paste_text("PRINT 7\n");
    if (glass_key() != 'P' || glass_key() != 'R' || glass_key() != 'I' ||
        glass_key() != 'N' || glass_key() != 'T' || glass_key() != ' ' ||
        glass_key() != '7' || glass_key() != '\r' || glass_key() != -1)
        return fail("paste keys");
    memset(vram, 0x20, sizeof vram);
    vram[0] = 'O';
    vram[1] = 'K' | 0x40;
    glass_decode_apf(vram, 32, 16, cells, invert);
    if (cells[0][0] != 'O' || cells[0][1] != 'K' || invert[0][1] != 1)
        return fail("APF OK decode");
    glass_set_size(80, 24);
    if (glass_cols() != 80 || glass_rows() != 24)
        return fail("EXORterm size restore");
    if (brand_from_title("CoCo1") != BRAND_COCO1 ||
        brand_from_title("CoCo2") != BRAND_COCO2 ||
        brand_from_title("CoCo3") != BRAND_COCO3 ||
        brand_from_title("CoCo") != BRAND_COCO)
        return fail("CoCo version brand");
    printf("glass_vdg ok\n");
    return 0;
}

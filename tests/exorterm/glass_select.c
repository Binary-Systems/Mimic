/* Headless EXORterm glass decode and GIGI-style selection text. */

#include "glass.h"

#include <stdio.h>
#include <string.h>

static int fail(const char *msg)
{
    fprintf(stderr, "glass_select: %s\n", msg);
    return 1;
}

int main(void)
{
    uint8_t vram[GLASS_ROWS * GLASS_COLS];
    uint8_t cells[GLASS_ROWS][GLASS_COLS];
    uint8_t invert[GLASS_ROWS][GLASS_COLS];
    char text[GLASS_ROWS * (GLASS_COLS + 1) + 4];
    int n;

    memset(vram, ' ', sizeof vram);
    memcpy(vram, "EXBUG09 2.1", 11);
    vram[11] = 0xE8;
    vram[12] = 'h';
    memcpy(vram + GLASS_COLS, "MDOS09  3.04", 12);
    glass_decode_exorterm(vram, cells, invert);
    if (memcmp(cells[0], "EXBUG09 2.1", 11) != 0)
        return fail("banner decode");
    if (cells[0][11] != ' ' || cells[0][12] != ' ')
        return fail("FAC $E8 still visible");
    if (memcmp(cells[1], "MDOS09  3.04", 12) != 0)
        return fail("second row decode");

    n = glass_selection_text(cells, 0, 0, 6, 0, GLASS_SEL_WORD, text, (int)sizeof text);
    if (n <= 0 || strcmp(text, "EXBUG09") != 0)
        return fail("word selection");

    n = glass_selection_text(cells, 3, 0, 3, 0, GLASS_SEL_LINE, text, (int)sizeof text);
    if (strcmp(text, "EXBUG09 2.1\n") != 0)
        return fail("line selection");

    n = glass_selection_text(cells, 0, 0, 5, 1, GLASS_SEL_CELLS, text, (int)sizeof text);
    if (strcmp(text, "EXBUG09 2.1\nMDOS09") != 0)
        return fail("drag selection");

    n = glass_screen_text(cells, text, (int)sizeof text);
    if (strstr(text, "EXBUG09 2.1") == NULL || strstr(text, "MDOS09  3.04") == NULL)
        return fail("whole screen");
    if (strstr(text, "h") != NULL)
        return fail("whole screen kept FAC h");

    glass_paste_text("DIR\n");
    if (glass_key() != 'D' || glass_key() != 'I' || glass_key() != 'R' ||
        glass_key() != '\r' || glass_key() != -1)
        return fail("paste keys");

    puts("glass_select ok");
    return 0;
}

int glass_plat_available(void) { return 0; }
int glass_plat_open(const char *title) { (void)title; return -1; }
void glass_plat_close(void) {}
void glass_plat_pump(void) {}
void glass_plat_redraw(void) {}
void glass_plat_clipboard_set(const char *text) { (void)text; }
char *glass_plat_clipboard_get(void) { return NULL; }

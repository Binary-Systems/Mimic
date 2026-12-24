/* panel.c — SuperMon PIA panel.
 *
 * Paint uses the same ANSI set as SuperMon: cursor address, erase to end
 * of line, and CR LF after each row. That set works on Mac Terminal, xterm,
 * and a VK100 GIGI in text mode. Glyphs are ASCII. Red LEDs use ESC [ 31 m.
 * GIGI has PF1-PF4 and a keypad, and this panel does not ask GIGI for mouse
 * reports. Mac Terminal and xterm can click a switch. */

#include "panel.h"
#include "ice.h"
#include "screen.h"

#include <ctype.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

static int live;
static int focus;
static int gigi;
static int mouse;
static int raw_on;
static struct termios cooked;
static int nport;
static uint16_t port_addr[6];
static uint8_t port_ddr[6];
static uint8_t port_level[6];
static uint8_t port_in[6];
static uint8_t c2[3];
static char display[81];
static int cell_row[6];
static int cell_col[6];

static int term_has(const char *term, const char *needle)
{
    size_t n;
    if (!term || !needle) return 0;
    n = strlen(needle);
    for (; *term; term++) {
        size_t i;
        for (i = 0; i < n; i++) {
            unsigned char a = (unsigned char)term[i];
            unsigned char b = (unsigned char)needle[i];
            if (!a) return 0;
            if (tolower(a) != tolower(b)) break;
        }
        if (i == n) return 1;
    }
    return 0;
}

static void detect_term(void)
{
    const char *term = getenv("TERM");
    gigi = term_has(term, "gigi") || term_has(term, "vk100");
    mouse = !gigi && isatty(STDIN_FILENO);
}

static void wr(const char *s)
{
    size_t n = strlen(s);
    while (n) {
        ssize_t w = write(STDOUT_FILENO, s, n);
        if (w < 0) return;
        s += w;
        n -= (size_t)w;
    }
}

static void cup(int row, int col)
{
    char b[24];
    snprintf(b, sizeof b, "\033[%d;%dH", row, col);
    wr(b);
}

static int ice_panel(const uint8_t *payload, int len, uint8_t *out, int *outn)
{
    return ice_panel_xchg(payload, len, out, outn);
}

static int refresh(void)
{
    uint8_t req = 0;
    uint8_t out[256];
    int n = 0, i, p;
    if (ice_panel(&req, 1, out, &n) || n < 1) return -1;
    nport = out[0];
    if (nport > 6) nport = 6;
    p = 1;
    for (i = 0; i < nport; i++) {
        if (p + 5 > n) return -1;
        port_addr[i] = (uint16_t)((out[p] << 8) | out[p + 1]);
        port_ddr[i] = out[p + 2];
        port_level[i] = out[p + 3];
        port_in[i] = out[p + 4];
        p += 5;
    }
    for (i = 0; i < 3; i++) {
        if (p >= n) return -1;
        c2[i] = out[p++];
    }
    display[0] = 0;
    if (p < n) {
        int d = out[p++];
        if (d > 80) d = 80;
        if (p + d > n) d = n - p;
        if (d < 0) d = 0;
        memcpy(display, out + p, (size_t)d);
        display[d] = 0;
    }
    if (focus >= nport) focus = 0;
    return 0;
}

static void paint_row(int row, const char *text)
{
    cup(row, 1);
    wr(text);
    wr("\033[K\r\n");
}

static void paint(void)
{
    char line[128];
    int i, b, row;
    wr("\033[0m");
    snprintf(line, sizeof line, "Mimic PIA  $%04X   %s",
             nport ? port_addr[0] : 0x8400,
             gigi ? "PF1-PF4 and 1-8 toggle  Tab port  A ACK  Q back"
                  : "click or F1-F8 or 1-8  Tab port  A ACK  Q back");
    paint_row(1, line);
    row = 3;
    for (i = 0; i < nport; i++) {
        int n = 0;
        cell_row[i] = row;
        cell_col[i] = 8;
        n += snprintf(line + n, sizeof line - (size_t)n, "%s%04X  ",
                      i == focus ? ">" : " ", port_addr[i]);
        for (b = 0; b < 8; b++) {
            int bit = 1 << b;
            if (port_ddr[i] & bit) {
                if (port_level[i] & bit) {
                    n += snprintf(line + n, sizeof line - (size_t)n, "\033[31m * \033[0m ");
                } else {
                    n += snprintf(line + n, sizeof line - (size_t)n, " .  ");
                }
            } else {
                n += snprintf(line + n, sizeof line - (size_t)n, "[%c] ",
                              (port_in[i] & bit) ? ' ' : 'X');
            }
        }
        if (i == focus) {
            cup(row, 1);
            wr("\033[7m");
            wr(line);
            wr("\033[0m\033[K\r\n");
        } else {
            paint_row(row, line);
        }
        row++;
    }
    {
        int n = 0;
        n += snprintf(line + n, sizeof line - (size_t)n, "C2  ");
        for (i = 0; i < 3; i++) {
            int ha = c2[i] & 0x80;
            int hb = c2[i] & 0x40;
            int a = c2[i] & 1;
            int bb = c2[i] & 2;
            n += snprintf(line + n, sizeof line - (size_t)n, "P%dA ", i + 1);
            if (ha && a) n += snprintf(line + n, sizeof line - (size_t)n, "\033[31m*\033[0m ");
            else n += snprintf(line + n, sizeof line - (size_t)n, "%s ", ha ? "." : "-");
            n += snprintf(line + n, sizeof line - (size_t)n, "P%dB ", i + 1);
            if (hb && bb) n += snprintf(line + n, sizeof line - (size_t)n, "\033[31m*\033[0m ");
            else n += snprintf(line + n, sizeof line - (size_t)n, "%s ", hb ? "." : "-");
        }
        paint_row(row++, line);
    }
    snprintf(line, sizeof line, "DISPLAY  %s", display[0] ? display : "");
    paint_row(row, line);
    fflush(stdout);
}

static void set_bit(int bit)
{
    uint8_t req[4];
    uint8_t out[8];
    int n = 0;
    int level;
    if (focus < 0 || focus >= nport) return;
    if (port_ddr[focus] & (1 << bit)) return;
    level = (port_in[focus] & (1 << bit)) ? 0 : 1;
    req[0] = 1;
    req[1] = (uint8_t)focus;
    req[2] = (uint8_t)bit;
    req[3] = (uint8_t)level;
    ice_panel(req, 4, out, &n);
}

static void ack(void)
{
    uint8_t req[2];
    uint8_t out[8];
    int n = 0;
    req[0] = 2;
    req[1] = (uint8_t)(focus / 2);
    ice_panel(req, 2, out, &n);
}

static int read_byte(int timeout_ms)
{
    unsigned char c;
    struct pollfd p;
    p.fd = STDIN_FILENO;
    p.events = POLLIN;
    p.revents = 0;
    if (poll(&p, 1, timeout_ms) <= 0) return -1;
    if (read(STDIN_FILENO, &c, 1) != 1) return -1;
    return c;
}

static void handle_key(void)
{
    int c = read_byte(0);
    int d, e, f;
    if (c < 0) return;
    if (c == 'q' || c == 'Q' || c == 0x03) {
        live = 0;
        ice_halt();
        return;
    }
    if (c == '\t') {
        if (nport) focus = (focus + 1) % nport;
        return;
    }
    if (c == 'a' || c == 'A') {
        ack();
        return;
    }
    if (c >= '1' && c <= '8') {
        set_bit(c - '1');
        return;
    }
    if (c != 0x1B) return;
    d = read_byte(40);
    if (d < 0) {
        live = 0;
        ice_halt();
        return;
    }
    /* GIGI PF1-PF4 and VT100 application keys: ESC O P/Q/R/S. */
    if (d == 'O') {
        e = read_byte(40);
        if (e == 'P') set_bit(0);
        else if (e == 'Q') set_bit(1);
        else if (e == 'R') set_bit(2);
        else if (e == 'S') set_bit(3);
        else if (e == 'A' && focus > 0) focus--;
        else if (e == 'B' && focus + 1 < nport) focus++;
        return;
    }
    if (d == 'A' && focus > 0) focus--;
    if (d == 'B' && focus + 1 < nport) focus++;
    if (d != '[') return;
    e = read_byte(40);
    if (e == 'A' && focus > 0) focus--;
    else if (e == 'B' && focus + 1 < nport) focus++;
    else if (e == 'P') set_bit(0);
    else if (e == 'Q') set_bit(1);
    else if (e == 'R') set_bit(2);
    else if (e == 'S') set_bit(3);
    else if (e >= '1' && e <= '9') {
        int num = e - '0';
        f = read_byte(40);
        if (f >= '0' && f <= '9') {
            num = num * 10 + (f - '0');
            f = read_byte(40);
        }
        /* xterm F1-F8: ESC [ 11~ .. 18~ */
        if (f == '~' && num >= 11 && num <= 18) set_bit(num - 11);
    } else if (mouse && e == '<') {
        int btn = 0, x = 0, y = 0, field = 0, v = 0, i;
        for (;;) {
            f = read_byte(40);
            if (f < 0) break;
            if (f >= '0' && f <= '9') {
                v = v * 10 + (f - '0');
                continue;
            }
            if (field == 0) btn = v;
            else if (field == 1) x = v;
            else y = v;
            field++;
            v = 0;
            if (f == 'M' || f == 'm') break;
        }
        if (f == 'M' && btn == 0) {
            for (i = 0; i < nport; i++) {
                int b;
                if (y != cell_row[i]) continue;
                for (b = 0; b < 8; b++) {
                    int col = cell_col[i] + b * 4;
                    if (x >= col && x <= col + 2) {
                        focus = i;
                        set_bit(b);
                    }
                }
            }
        }
    } else if (mouse && e == 'M') {
        int btn = read_byte(40);
        int x = read_byte(40);
        int y = read_byte(40);
        int i, b;
        if (btn < 0 || x < 0 || y < 0) return;
        btn -= 32;
        x -= 32;
        y -= 32;
        if (btn != 0) return;
        for (i = 0; i < nport; i++) {
            if (y != cell_row[i]) continue;
            for (b = 0; b < 8; b++) {
                int col = cell_col[i] + b * 4;
                if (x >= col && x <= col + 2) {
                    focus = i;
                    set_bit(b);
                }
            }
        }
    }
}

static int enter_raw(void)
{
    struct termios t;
    if (!isatty(STDIN_FILENO)) return 0;
    if (tcgetattr(STDIN_FILENO, &cooked) != 0) return 0;
    t = cooked;
    cfmakeraw(&t);
    t.c_lflag |= ISIG;
    t.c_iflag |= IXON;
    t.c_oflag |= OPOST | ONLCR;
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &t) != 0) return 0;
    raw_on = 1;
    return 1;
}

static void leave_raw(void)
{
    if (!raw_on) return;
    tcsetattr(STDIN_FILENO, TCSANOW, &cooked);
    raw_on = 0;
}

int panel_live(void) { return live; }

void panel_tick(void)
{
    if (!live) return;
    handle_key();
    if (refresh() == 0) paint();
}

void panel_dump(void)
{
    int i, b;
    uint8_t cap[2] = { 3, 1 };
    uint8_t out[8];
    int n = 0;
    ice_panel(cap, 2, out, &n);
    if (refresh()) {
        printf("pia needs a BSI board. Start mimicVM with --Panel, --Votrax, or --OKI.\n");
        return;
    }
    for (i = 0; i < nport; i++) {
        printf("%04X DDR %02X PIN %02X IN %02X ", port_addr[i], port_ddr[i],
               port_level[i], port_in[i]);
        for (b = 0; b < 8; b++) {
            if (port_ddr[i] & (1 << b))
                putchar((port_level[i] & (1 << b)) ? '*' : '.');
            else
                putchar((port_in[i] & (1 << b)) ? '-' : 'X');
        }
        putchar('\n');
    }
    if (display[0]) printf("DISPLAY %s\n", display);
}

void panel_run(void)
{
    uint8_t cap[2] = { 3, 1 };
    uint8_t out[8];
    int n = 0;
    int was;
    if (!ice_master_on()) {
        printf("pia needs an attached mimicVM\n");
        return;
    }
    ice_panel(cap, 2, out, &n);
    if (refresh()) {
        printf("pia needs a BSI board. Start mimicVM with --Panel, --Votrax, or --OKI.\n");
        return;
    }
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        panel_dump();
        cap[1] = 0;
        ice_panel(cap, 2, out, &n);
        return;
    }
    detect_term();
    was = screen_is_active();
    if (was) screen_suspend();
    enter_raw();
    wr("\033[H\033[J");
    if (mouse) wr("\033[?1000h\033[?1006h");
    live = 1;
    paint();
    ice_set_go_hook(panel_tick);
    ice_regs_push();
    ice_go();
    live = 0;
    ice_set_go_hook(NULL);
    if (mouse) wr("\033[?1000l\033[?1006l");
    wr("\033[0m\033[H\033[J");
    leave_raw();
    cap[1] = 0;
    ice_panel(cap, 2, out, &n);
    if (was) screen_resume();
}

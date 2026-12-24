/* bsi.c — BSI annunciator PIAs for mimicVM.
 * Votrax and OKI already own the same map when those options are on.
 * --Panel attaches this board when neither speech option is present. */

#include "bsi.h"
#include "acia.h"
#include "cpu.h"
#include "oki.h"
#include "votrax.h"

#include <string.h>

typedef struct {
    uint8_t ddra, dra, cra;
    uint8_t ddrb, drb, crb;
    uint8_t pa_in, pb_in;
    uint8_t ca1, cb1;
} pia_t;

static int attached;
static int own;
static uint16_t pia1_base;
static pia_t pia1, pia2, pia3;
static uint8_t ptm_cr1, ptm_cr2, ptm_cr3, ptm_status;
static uint16_t ptm_latch3, ptm_count3;
static uint64_t ptm_cycle;
static uint64_t clk_cycle;
static int clk_level;
static int capturing;
static char display[160];
static int display_n;

static void pia_reset(pia_t *p)
{
    memset(p, 0, sizeof *p);
    p->pa_in = 0xFF;
    p->pb_in = 0xFF;
    p->ca1 = 1;
    p->cb1 = 1;
}

static uint8_t pia_read(pia_t *p, uint16_t off)
{
    switch (off & 3) {
    case 0:
        if (!(p->cra & 0x04)) return p->ddra;
        p->cra &= (uint8_t)~0xC0;
        return (uint8_t)((p->dra & p->ddra) | (p->pa_in & (uint8_t)~p->ddra));
    case 1:
        if (!(p->crb & 0x04)) return p->ddrb;
        p->crb &= (uint8_t)~0xC0;
        return (uint8_t)((p->drb & p->ddrb) | (p->pb_in & (uint8_t)~p->ddrb));
    case 2:
        return p->cra;
    default:
        return p->crb;
    }
}

static void pia_write(pia_t *p, uint16_t off, uint8_t val)
{
    switch (off & 3) {
    case 0:
        if (p->cra & 0x04) p->dra = val;
        else p->ddra = val;
        break;
    case 1:
        if (p->crb & 0x04) p->drb = val;
        else p->ddrb = val;
        break;
    case 2:
        p->cra = (uint8_t)((p->cra & 0xC0) | (val & 0x3F));
        break;
    default:
        p->crb = (uint8_t)((p->crb & 0xC0) | (val & 0x3F));
        break;
    }
}

static void pia_ca1(pia_t *p, int level)
{
    int rise = !p->ca1 && level;
    int fall = p->ca1 && !level;
    p->ca1 = level ? 1 : 0;
    if ((p->cra & 0x02) ? rise : fall) p->cra |= 0x80;
}

static int pia_irq(const pia_t *p)
{
    if ((p->cra & 0x80) && (p->cra & 0x01)) return 1;
    if ((p->crb & 0x80) && (p->crb & 0x01)) return 1;
    return 0;
}

static uint8_t pia1_read(uint16_t off) { return pia_read(&pia1, off); }
static void pia1_write(uint16_t off, uint8_t val) { pia_write(&pia1, off, val); }
static uint8_t pia2_read(uint16_t off) { return pia_read(&pia2, off); }
static void pia2_write(uint16_t off, uint8_t val) { pia_write(&pia2, off, val); }
static uint8_t pia3_read(uint16_t off) { return pia_read(&pia3, off); }
static void pia3_write(uint16_t off, uint8_t val) { pia_write(&pia3, off, val); }

static uint8_t ptm_read(uint16_t off)
{
    switch (off & 7) {
    case 0:
        return (ptm_cr2 & 1) ? ptm_cr1 : ptm_cr3;
    case 1:
        return ptm_status;
    case 6:
        ptm_status &= (uint8_t)~0x85;
        return (uint8_t)(ptm_count3 >> 8);
    case 7:
        return (uint8_t)ptm_count3;
    default:
        return 0;
    }
}

static void ptm_write(uint16_t off, uint8_t val)
{
    switch (off & 7) {
    case 0:
        if (ptm_cr2 & 1) ptm_cr1 = val;
        else ptm_cr3 = val;
        break;
    case 1:
        ptm_cr2 = val;
        break;
    case 6:
        ptm_latch3 = (uint16_t)((ptm_latch3 & 0x00FF) | ((uint16_t)val << 8));
        break;
    case 7:
        ptm_latch3 = (uint16_t)((ptm_latch3 & 0xFF00) | val);
        ptm_count3 = ptm_latch3;
        ptm_cycle = cpu.total_cycles;
        ptm_status &= (uint8_t)~0x85;
        break;
    default:
        break;
    }
}

static pia_t *own_pia(int n)
{
    if (n == 1) return &pia2;
    if (n == 2) return &pia3;
    return &pia1;
}

static void acia_tx(uint8_t ch)
{
    unsigned char c = (unsigned char)(ch & 0x7F);
    if (c == 0x0E) {
        display_n = 0;
        display[0] = 0;
        return;
    }
    if (c == 0x0D || c == 0x0A) return;
    if (c < 0x20) return;
    if (display_n + 1 >= (int)sizeof display) {
        memmove(display, display + 1, (size_t)display_n - 1);
        display_n--;
    }
    display[display_n++] = (char)c;
    display[display_n] = 0;
}

int bsi_attach(uint16_t pia_base)
{
    uint16_t pia2_base;
    pia1_base = pia_base;
    attached = 1;
    display_n = 0;
    display[0] = 0;
    if (votrax_present() || oki_present()) {
        own = 0;
        if (votrax_present()) pia1_base = votrax_pia_base();
        else pia1_base = oki_pia_base();
        return 0;
    }
    own = 1;
    pia2_base = (pia_base == 0x1280) ? 0x1300 : (uint16_t)(pia_base + 8);
    pia_reset(&pia1);
    pia_reset(&pia2);
    pia_reset(&pia3);
    clk_level = 1;
    clk_cycle = 0;
    ptm_cr1 = ptm_cr2 = ptm_cr3 = ptm_status = 0;
    ptm_latch3 = ptm_count3 = 0;
    ptm_cycle = 0;
    cpu_register_device(pia1_base, pia1_read, pia1_write);
    cpu_register_device(pia2_base, pia2_read, pia2_write);
    if (pia_base != 0x1280) {
        cpu_register_device_span((uint16_t)(pia1_base + 0x10), 8, ptm_read, ptm_write);
        cpu_register_device(0x8E00, pia3_read, pia3_write);
    }
    return 0;
}

int bsi_present(void)
{
    return attached || votrax_present() || oki_present();
}

uint16_t bsi_pia_base(void)
{
    if (votrax_present()) return votrax_pia_base();
    if (oki_present()) return oki_pia_base();
    return pia1_base ? pia1_base : 0x8400;
}

uint16_t bsi_acia_base(void)
{
    uint16_t base = bsi_pia_base();
    return (base == 0x1280) ? 0x1140 : (uint16_t)(base + 0x18);
}

void bsi_poll(void)
{
    int irq = 0;
    if (!own) return;
    if (ptm_latch3 && cpu.total_cycles >= ptm_cycle + 100000u) {
        ptm_cycle += 100000u;
        ptm_status |= 0x85;
        if (ptm_count3) ptm_count3--;
        else ptm_count3 = ptm_latch3;
    }
    if (cpu.total_cycles >= clk_cycle + 100000u) {
        clk_cycle += 100000u;
        clk_level = !clk_level;
        pia_ca1(&pia2, clk_level);
    }
    if (pia_irq(&pia1) || pia_irq(&pia2) || pia_irq(&pia3)) irq = 1;
    if (ptm_status & 0x80) irq = 1;
    cpu_set_irq(irq);
}

void bsi_done(void)
{
    attached = 0;
    own = 0;
    if (capturing) {
        acia_set_panel(0, NULL);
        capturing = 0;
    }
    if (!votrax_present() && !oki_present()) cpu_set_irq(0);
}

static int rom_nonzero(uint16_t start, uint16_t end)
{
    uint16_t a;
    for (a = start; a != (uint16_t)(end + 1); a++) {
        if (memory[a]) return 1;
        if (a == 0xFFFF) break;
    }
    return 0;
}

void bsi_map_rom(void)
{
    uint16_t reset;
    if (votrax_present()) {
        votrax_map_rom();
        return;
    }
    if (!bsi_present()) return;
    reset = (uint16_t)((memory[0xFFFE] << 8) | memory[0xFFFF]);
    if (reset != 0 && reset != 0xFFFF) return;
    if (rom_nonzero(0xD000, 0xDFFF) && memory[0xDFFE] != 0xFF) {
        memcpy(memory + 0xF000, memory + 0xD000, 0x1000);
        cpu_lock_rom(0xD000, 0xDFFF);
        cpu_lock_rom(0xF000, 0xFFFF);
        return;
    }
    if (rom_nonzero(0xE800, 0xEFFF) && memory[0xEFFE] != 0xFF) {
        memcpy(memory + 0xF800, memory + 0xE800, 0x0800);
        cpu_lock_rom(0xE800, 0xEFFF);
        cpu_lock_rom(0xF800, 0xFFFF);
    }
}

int bsi_nport(void)
{
    if (votrax_present()) return votrax_nport();
    if (oki_present()) return oki_nport();
    if (!own) return 0;
    return (pia1_base == 0x1280) ? 4 : 6;
}

uint16_t bsi_port_addr(int port)
{
    uint16_t pia2_base;
    if (votrax_present()) return votrax_port_addr(port);
    if (oki_present()) return oki_port_addr(port);
    pia2_base = (pia1_base == 0x1280) ? 0x1300 : (uint16_t)(pia1_base + 8);
    if (port < 2) return (uint16_t)(pia1_base + (port & 1));
    if (port < 4) return (uint16_t)(pia2_base + (port & 1));
    return (uint16_t)(0x8E00 + (port & 1));
}

void bsi_port_state(int port, uint8_t *ddr, uint8_t *level, uint8_t *in)
{
    pia_t *p;
    uint8_t d, pins, ext;
    if (votrax_present()) {
        votrax_port_state(port, ddr, level, in);
        return;
    }
    if (oki_present()) {
        oki_port_state(port, ddr, level, in);
        return;
    }
    p = own_pia(port / 2);
    if (port & 1) {
        d = p->ddrb;
        pins = p->drb;
        ext = p->pb_in;
    } else {
        d = p->ddra;
        pins = p->dra;
        ext = p->pa_in;
    }
    if (ddr) *ddr = d;
    if (in) *in = ext;
    if (level) *level = (uint8_t)((pins & d) | (ext & (uint8_t)~d));
}

void bsi_pin_in(int port, int bit, int level)
{
    pia_t *p;
    uint8_t mask;
    if (votrax_present()) {
        votrax_pin_in(port, bit, level);
        return;
    }
    if (oki_present()) {
        oki_pin_in(port, bit, level);
        return;
    }
    if (bit < 0 || bit > 7) return;
    p = own_pia(port / 2);
    mask = (uint8_t)(1u << bit);
    if (port & 1) {
        if (level) p->pb_in |= mask;
        else p->pb_in &= (uint8_t)~mask;
    } else {
        if (level) p->pa_in |= mask;
        else p->pa_in &= (uint8_t)~mask;
    }
}

void bsi_pulse_ca1(int pia)
{
    pia_t *p;
    if (votrax_present()) {
        votrax_pulse_ca1(pia);
        return;
    }
    if (oki_present()) {
        oki_pulse_ca1(pia);
        return;
    }
    p = own_pia(pia);
    pia_ca1(p, 0);
    pia_ca1(p, 1);
}

int bsi_c2_out(int pia, int side, int *level)
{
    pia_t *p;
    uint8_t cr;
    if (votrax_present()) return votrax_c2_out(pia, side, level);
    if (oki_present()) return oki_c2_out(pia, side, level);
    p = own_pia(pia);
    cr = side ? p->crb : p->cra;
    if ((cr & 0x30) != 0x30) return 0;
    if (level) *level = (cr & 0x08) ? 1 : 0;
    return 1;
}

void bsi_capture(int on)
{
    capturing = on ? 1 : 0;
    acia_set_panel(capturing, capturing ? acia_tx : NULL);
}

int bsi_display(char *out, int cap)
{
    int n = display_n;
    if (!out || cap < 1) return 0;
    if (n >= cap) n = cap - 1;
    memcpy(out, display, (size_t)n);
    out[n] = 0;
    return n;
}

int bsi_ice(uint8_t *payload, int len, uint8_t *out, int *outn)
{
    int op, n, i, level;
    if (!payload || len < 1 || !out || !outn) return -1;
    *outn = 0;
    if (!bsi_present()) return -1;
    op = payload[0];
    if (op == 0) {
        n = bsi_nport();
        if (n > 6) n = 6;
        out[0] = (uint8_t)n;
        for (i = 0; i < n; i++) {
            uint8_t ddr = 0, pins = 0, in = 0;
            uint16_t addr = bsi_port_addr(i);
            bsi_port_state(i, &ddr, &pins, &in);
            out[1 + i * 5] = (uint8_t)(addr >> 8);
            out[2 + i * 5] = (uint8_t)addr;
            out[3 + i * 5] = ddr;
            out[4 + i * 5] = pins;
            out[5 + i * 5] = in;
        }
        n = 1 + n * 5;
        for (i = 0; i < 3; i++) {
            int a = 0, b = 0;
            int ha = bsi_c2_out(i, 0, &a);
            int hb = bsi_c2_out(i, 1, &b);
            out[n++] = (uint8_t)((ha ? 0x80 : 0) | (a ? 1 : 0) |
                                 (hb ? 0x40 : 0) | (b ? 2 : 0));
        }
        i = bsi_display((char *)out + n + 1, 80);
        out[n++] = (uint8_t)i;
        n += i;
        *outn = n;
        return 0;
    }
    if (op == 1 && len >= 4) {
        bsi_pin_in(payload[1], payload[2], payload[3] ? 1 : 0);
        return 0;
    }
    if (op == 2 && len >= 2) {
        bsi_pulse_ca1(payload[1]);
        return 0;
    }
    if (op == 3 && len >= 2) {
        bsi_capture(payload[1]);
        return 0;
    }
    (void)level;
    return -1;
}

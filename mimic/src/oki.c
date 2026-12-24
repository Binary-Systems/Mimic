/* oki.c — OKI MSM5205 digitized playback on the BSI Real Voice board.
 *
 * This is not a Votrax Speech-PAC. Firmware streams ADPCM bytes and
 * waits for the board busy line. Binary Systems jobs use two maps:
 *   Mikul $8400: 1259 and the Mikul build of 2115
 *   WINTEK $1280: 2115.hex and 2342 RealVox
 */

#include "oki.h"
#include "cpu.h"
#include "votrax.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t ddra, dra, cra;
    uint8_t ddrb, drb, crb;
    uint8_t pa_in, pb_in;
    uint8_t ca1, cb1;
} pia_t;

static int attached;
static int wintek;
static uint16_t pia1_base, pia2_base;
static pia_t pia1, pia2;
static uint8_t sample;
static int stb_a, stb_2342;
static int reset_a, reset_b;
static int pending;
static int cleared;
static uint64_t ready_cycle;
static uint64_t force_cycle;
static int log_on = 1;

static void pia_reset(pia_t *p)
{
    memset(p, 0, sizeof *p);
    p->pa_in = 0xFF;
    p->pb_in = 0xFF;
    p->ca1 = 1;
    p->cb1 = 1;
}

/* BSI Mikul and WINTEK boards decode a 6821 as data A, data B, CRA, CRB. */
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

static void clear_busy(void)
{
    pia1.cra &= (uint8_t)~0x80;
    pia1.crb &= (uint8_t)~0x80;
    pia2.cra &= (uint8_t)~0x80;
    pia2.crb &= (uint8_t)~0x80;
}

static void set_busy(void)
{
    /* Firmware waits until the busy control register bit 7 is set. */
    if (wintek) pia2.crb |= 0x80;
    else {
        pia2.cra |= 0x80;
        pia2.crb |= 0x80;
    }
}

static void start_sample(void)
{
    pending = 1;
    cleared = 0;
    ready_cycle = cpu.total_cycles + 80u;
    force_cycle = cpu.total_cycles + 400u;
    clear_busy();
    if (log_on) fprintf(stderr, "OKI %02X\n", sample);
}

static void note_reset(void)
{
    pending = 0;
    cleared = 0;
    clear_busy();
    if (log_on) fprintf(stderr, "OKI reset\n");
}

static void watch_edge(int *prev, int now, void (*fn)(void))
{
    if (!*prev && now) fn();
    *prev = now;
}

static void observe(void)
{
    /* Strobe and reset are driven outputs. Input pull-ups must not look like a pulse. */
    uint8_t p1a = (uint8_t)(pia1.dra & pia1.ddra);
    uint8_t p2b = (uint8_t)(pia2.drb & pia2.ddrb);

    if (wintek) {
        /* 2115 WINTEK: data PIA2A, strobe PIA2A CR bit 3, reset PIA1A bit 7.
         * 2342 RealVox: data PIA1B, strobe PIA2B bit 6, reset PIA2B bit 0. */
        watch_edge(&stb_a, (pia2.cra & 0x08) ? 1 : 0, start_sample);
        watch_edge(&stb_2342, (p2b & 0x40) ? 1 : 0, start_sample);
        watch_edge(&reset_a, (p1a & 0x80) ? 1 : 0, note_reset);
        watch_edge(&reset_b, (p2b & 0x01) ? 1 : 0, note_reset);
    } else {
        /* Mikul: data PIA2A $8408, strobe $840A bit 3.
         * 1259 reset is PIA2B bit 4. 2115 Mikul reset is PIA1A bit 7. */
        watch_edge(&stb_a, (pia2.cra & 0x08) ? 1 : 0, start_sample);
        watch_edge(&reset_a, (p1a & 0x80) ? 1 : 0, note_reset);
        watch_edge(&reset_b, (p2b & 0x10) ? 1 : 0, note_reset);
    }
}

static uint8_t pia1_read(uint16_t off)
{
    uint8_t v = pia_read(&pia1, off);
    if ((off & 3) == 0 || (off & 3) == 1) {
        if (pending) cleared = 1;
    }
    return v;
}

static void pia1_write(uint16_t off, uint8_t val)
{
    pia_write(&pia1, off, val);
    if (wintek && (off & 3) == 1 && (pia1.crb & 0x04)) sample = val;
    observe();
}

static uint8_t pia2_read(uint16_t off)
{
    uint8_t v = pia_read(&pia2, off);
    if ((off & 3) == 0 || (off & 3) == 1) {
        if (pending) cleared = 1;
    }
    return v;
}

static void pia2_write(uint16_t off, uint8_t val)
{
    pia_write(&pia2, off, val);
    if ((off & 3) == 0 && (pia2.cra & 0x04)) sample = val;
    observe();
}

int oki_attach(uint16_t pia_base)
{
    pia1_base = pia_base;
    wintek = (pia_base == 0x1280);
    pia2_base = wintek ? 0x1300 : (uint16_t)(pia_base + 8);
    pia_reset(&pia1);
    pia_reset(&pia2);
    sample = 0;
    stb_a = stb_2342 = 0;
    reset_a = reset_b = 0;
    pending = 0;
    cleared = 0;
    cpu_register_device(pia1_base, pia1_read, pia1_write);
    cpu_register_device(pia2_base, pia2_read, pia2_write);
    attached = 1;
    return 0;
}

int oki_present(void) { return attached; }

uint16_t oki_acia_base(void)
{
    return wintek ? 0x1140 : (uint16_t)(pia1_base + 0x18);
}

uint16_t oki_pia_base(void) { return pia1_base; }

void oki_set_log(int on) { log_on = on ? 1 : 0; }

static pia_t *oki_pia(int n)
{
    return n ? &pia2 : &pia1;
}

static void pia_ca1(pia_t *p, int level)
{
    int rise = !p->ca1 && level;
    int fall = p->ca1 && !level;
    p->ca1 = level ? 1 : 0;
    if ((p->cra & 0x02) ? rise : fall) p->cra |= 0x80;
}

int oki_nport(void) { return attached ? 4 : 0; }

uint16_t oki_port_addr(int port)
{
    if (port < 2) return (uint16_t)(pia1_base + (port & 1));
    return (uint16_t)(pia2_base + (port & 1));
}

void oki_port_state(int port, uint8_t *ddr, uint8_t *level, uint8_t *in)
{
    pia_t *p = oki_pia(port / 2);
    uint8_t d, pins, ext;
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

void oki_pin_in(int port, int bit, int level)
{
    pia_t *p = oki_pia(port / 2);
    uint8_t mask;
    if (bit < 0 || bit > 7) return;
    mask = (uint8_t)(1u << bit);
    if (port & 1) {
        if (level) p->pb_in |= mask;
        else p->pb_in &= (uint8_t)~mask;
    } else {
        if (level) p->pa_in |= mask;
        else p->pa_in &= (uint8_t)~mask;
    }
}

void oki_pulse_ca1(int pia)
{
    pia_t *p = oki_pia(pia);
    pia_ca1(p, 0);
    pia_ca1(p, 1);
}

int oki_c2_out(int pia, int side, int *level)
{
    pia_t *p = oki_pia(pia);
    uint8_t cr = side ? p->crb : p->cra;
    if ((cr & 0x30) != 0x30) return 0;
    if (level) *level = (cr & 0x08) ? 1 : 0;
    return 1;
}

void oki_poll(void)
{
    if (!attached) return;
    if (pending && cpu.total_cycles >= ready_cycle &&
        (cleared || cpu.total_cycles >= force_cycle)) {
        pending = 0;
        set_busy();
    }
    if (pia1.cra & 0x80 || pia1.crb & 0x80 || pia2.cra & 0x80 || pia2.crb & 0x80)
        cpu_set_irq(1);
    else if (!votrax_present())
        cpu_set_irq(0);
}

void oki_done(void)
{
    attached = 0;
    if (!votrax_present()) cpu_set_irq(0);
}

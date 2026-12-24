/* votrax.c — Votrax SC-01 / Speech-PAC on a 6821 PIA.
 *
 * Binary Systems annunciator and remote firmware writes a 6-bit
 * phoneme on PIA port B, pulses STB on PB6, and waits for A/R on
 * the port B control register. Job 1873 (MP299C) and job 2191
 * (Chevron remote) both use VOICE/SPEECH at $8401.
 */

#include "votrax.h"
#include "cpu.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    uint8_t ddra, dra, cra;
    uint8_t ddrb, drb, crb;
    uint8_t pa_in, pb_in;
    uint8_t ca1, cb1;
} pia_t;

static int attached;
static uint16_t pia1_base;
static pia_t pia1, pia2, pia3;
static uint8_t ptm_cr1, ptm_cr2, ptm_cr3, ptm_status;
static uint16_t ptm_latch3, ptm_count3;
static uint64_t ptm_cycle;
static uint64_t clk_cycle;
static int clk_level;
static int ar_level;
static int stb_level;
static uint8_t latched;
static uint64_t ar_ready_cycle;
static int speaking;
static int log_on = 1;

static const char *phoneme_name[64] = {
    "EH3", "EH2", "EH1", "PA0", "DT",  "A2",  "A1",  "ZH",
    "AH2", "I3",  "I2",  "I1",  "M",   "N",   "B",   "V",
    "CH",  "SH",  "Z",   "AW1", "NG",  "AH1", "OO1", "OO",
    "L",   "K",   "J",   "H",   "G",   "F",   "D",   "S",
    "A",   "AY",  "Y1",  "UH3", "AH",  "P",   "O",   "I",
    "U",   "Y",   "T",   "R",   "E",   "W",   "AE",  "AE1",
    "AW2", "UH2", "UH1", "UH",  "O2",  "O1",  "IU",  "U1",
    "THV", "TH",  "ER",  "EH",  "E1",  "AW",  "PA1", "STOP"
};

/* SC-01 durations at the nominal 720 kHz clock, milliseconds. */
static const uint8_t phoneme_ms[64] = {
    59,  71,  121, 47,  55,  71,  103, 90,
    71,  55,  80,  121, 103, 80,  71,  71,
    71,  121, 71,  90,  121, 90,  59,  90,
    103, 80,  47,  71,  71,  103, 55,  90,
    185, 65,  80,  47,  250, 103, 185, 185,
    185, 103, 71,  90,  185, 80,  185, 103,
    80,  71,  103, 185, 80,  121, 59,  90,
    71,  71,  90,  185, 121, 250, 71,  47
};

static void pia_reset(pia_t *p, uint8_t pa, uint8_t pb)
{
    memset(p, 0, sizeof *p);
    p->pa_in = pa;
    p->pb_in = pb;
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

static void pia_ca1(pia_t *p, int level)
{
    int rise = !p->ca1 && level;
    int fall = p->ca1 && !level;
    p->ca1 = level ? 1 : 0;
    if ((p->cra & 0x02) ? rise : fall) p->cra |= 0x80;
}

static void pia_cb1(pia_t *p, int level)
{
    int rise = !p->cb1 && level;
    int fall = p->cb1 && !level;
    p->cb1 = level ? 1 : 0;
    if ((p->crb & 0x02) ? rise : fall) p->crb |= 0x80;
}

static int pia_irq(const pia_t *p)
{
    if ((p->cra & 0x80) && (p->cra & 0x01)) return 1;
    if ((p->crb & 0x80) && (p->crb & 0x01)) return 1;
    return 0;
}

static uint8_t speech_port(void)
{
    return (uint8_t)((pia1.drb & pia1.ddrb) | (pia1.pb_in & (uint8_t)~pia1.ddrb));
}

static void start_phoneme(uint8_t code)
{
    unsigned ms;
    latched = (uint8_t)(code & 0x3F);
    ms = phoneme_ms[latched];
    if (ms < 20) ms = 20;
    /* Keep A/R inside the firmware fail loop. Datasheet times can
     * exceed the $5000 spin when a cycle is treated as 1 us. */
    if (ms > 40) ms = 40;
    speaking = 1;
    ar_level = 0;
    pia_cb1(&pia1, 0);
    ar_ready_cycle = cpu.total_cycles + (uint64_t)ms * 1000u;
    if (log_on) fprintf(stderr, "Votrax %s\n", phoneme_name[latched]);
}

static void speech_written(void)
{
    uint8_t port = speech_port();
    int stb = (port & 0x40) ? 1 : 0;
    /* SC-01 latches the phoneme on the rising edge of STB. */
    if (!stb_level && stb) start_phoneme(port);
    stb_level = stb;
}

static uint8_t pia1_read(uint16_t off)
{
    return pia_read(&pia1, off);
}

static void pia1_write(uint16_t off, uint8_t val)
{
    pia_write(&pia1, off, val);
    if ((off & 3) == 1) speech_written();
}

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

int votrax_attach(uint16_t pia_base)
{
    uint16_t pia2_base;
    pia1_base = pia_base;
    /* WINTEK C0012 puts PIA2 at $1300. Mikul 6809-3 puts it at base+8. */
    pia2_base = (pia_base == 0x1280) ? 0x1300 : (uint16_t)(pia_base + 8);
    pia_reset(&pia1, 0xFF, 0xFF);
    pia_reset(&pia2, 0xFF, 0xFF);
    pia_reset(&pia3, 0xFF, 0xFF);
    ar_level = 1;
    stb_level = 0;
    speaking = 0;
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
    attached = 1;
    return 0;
}

int votrax_present(void) { return attached; }

uint16_t votrax_acia_base(void)
{
    return (pia1_base == 0x1280) ? 0x1140 : (uint16_t)(pia1_base + 0x18);
}

uint16_t votrax_pia_base(void) { return pia1_base; }

void votrax_set_log(int on) { log_on = on ? 1 : 0; }

static pia_t *votrax_pia(int n)
{
    if (n == 1) return &pia2;
    if (n == 2) return &pia3;
    return &pia1;
}

int votrax_nport(void)
{
    if (!attached) return 0;
    return (pia1_base == 0x1280) ? 4 : 6;
}

uint16_t votrax_port_addr(int port)
{
    uint16_t pia2_base = (pia1_base == 0x1280) ? 0x1300 : (uint16_t)(pia1_base + 8);
    if (port < 2) return (uint16_t)(pia1_base + (port & 1));
    if (port < 4) return (uint16_t)(pia2_base + (port & 1));
    return (uint16_t)(0x8E00 + (port & 1));
}

void votrax_port_state(int port, uint8_t *ddr, uint8_t *level, uint8_t *in)
{
    pia_t *p = votrax_pia(port / 2);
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

void votrax_pin_in(int port, int bit, int level)
{
    pia_t *p = votrax_pia(port / 2);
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

void votrax_pulse_ca1(int pia)
{
    pia_t *p = votrax_pia(pia);
    pia_ca1(p, 0);
    pia_ca1(p, 1);
}

int votrax_c2_out(int pia, int side, int *level)
{
    pia_t *p = votrax_pia(pia);
    uint8_t cr = side ? p->crb : p->cra;
    if ((cr & 0x30) != 0x30) return 0;
    if (level) *level = (cr & 0x08) ? 1 : 0;
    return 1;
}

void votrax_poll(void)
{
    int irq = 0;
    if (!attached) return;

    if (speaking && cpu.total_cycles >= ar_ready_cycle) {
        speaking = 0;
        ar_level = 1;
        pia_cb1(&pia1, 1);
    }

    /* 6840 timer 3: 0.1 s at the 1 MHz board clock after /8. */
    if (ptm_latch3 && cpu.total_cycles >= ptm_cycle + 100000u) {
        ptm_cycle += 100000u;
        ptm_status |= 0x85;
        if (ptm_count3) ptm_count3--;
        else ptm_count3 = ptm_latch3;
    }

    /* Job 2191 WINTEK takes the 0.1 s clock on PIA2A CA1. */
    if (cpu.total_cycles >= clk_cycle + 100000u) {
        clk_cycle += 100000u;
        clk_level = !clk_level;
        pia_ca1(&pia2, clk_level);
    }

    if (pia_irq(&pia1) || pia_irq(&pia2) || pia_irq(&pia3)) irq = 1;
    if (ptm_status & 0x80) irq = 1;
    cpu_set_irq(irq);
}

void votrax_done(void)
{
    attached = 0;
    cpu_set_irq(0);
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

void votrax_map_rom(void)
{
    uint16_t reset;
    if (!attached) return;
    reset = (uint16_t)((memory[0xFFFE] << 8) | memory[0xFFFF]);
    if (reset != 0 && reset != 0xFFFF) return;
    /* 4K PROM at $D000, mirrored through $F000. Job 1873 reset is $D800. */
    if (rom_nonzero(0xD000, 0xDFFF) && memory[0xDFFE] != 0xFF) {
        memcpy(memory + 0xF000, memory + 0xD000, 0x1000);
        cpu_lock_rom(0xD000, 0xDFFF);
        cpu_lock_rom(0xF000, 0xFFFF);
        return;
    }
    /* 2K PROM at $E800, mirrored through $F800. Job 2191 reset is $E800. */
    if (rom_nonzero(0xE800, 0xEFFF) && memory[0xEFFE] != 0xFF) {
        memcpy(memory + 0xF800, memory + 0xE800, 0x0800);
        cpu_lock_rom(0xE800, 0xEFFF);
        cpu_lock_rom(0xF800, 0xFFFF);
    }
}

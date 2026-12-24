/* machine.c — EXORciser, EXORterm, CoCo, Dragon, and APF maps for full mimicVM. */

#include "machine.h"
#include "acia.h"
#include "cpu.h"
#include "glass.h"
#include "vdg.h"

#include <dirent.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int kind = MACH_NONE;
static char romdir_buf[512];
static uint8_t disk_img[512512];
static int disk_bytes = 0;
static int disk_sects = 0;
static FILE *disk_fp = NULL;
static char disk_path[512];
static int painted = 0;
static int boot_mdos = 0;
static const char *boot_keys = "";
static int boot_i = 0;

static const char *rom_root(const char *hint)
{
    const char *env;
    static char home[512];
    if (hint && *hint) return hint;
    env = getenv("MIMIC_ROMS");
    if (env && *env) return env;
    env = getenv("HOME");
    if (env) {
        snprintf(home, sizeof home, "%s/.mimic/roms", env);
        if (access(home, R_OK) == 0) return home;
    }
    return "roms";
}

static int load_at(const char *path, uint16_t addr)
{
    FILE *f = fopen(path, "rb");
    int n = 0, c;
    if (!f) return -1;
    while ((c = fgetc(f)) != EOF) {
        memory[(uint16_t)(addr + n)] = (uint8_t)c;
        n++;
        if (addr + n > 0x10000) break;
    }
    fclose(f);
    return n;
}

static int load_64k(const char *path)
{
    FILE *f = fopen(path, "rb");
    size_t n;
    if (!f) return -1;
    n = fread(memory, 1, 65536, f);
    fclose(f);
    return n == 65536 ? 0 : -1;
}

static uint8_t pia_ff(uint16_t off)
{
    (void)off;
    return 0xFF;
}

static void pia_nop(uint16_t off, uint8_t val)
{
    (void)off;
    (void)val;
}

/* Minimal 6821. EXORterm firmware reads control registers back and
 * takes IRQs from the display timer, keyboard, and ACIA. */
typedef struct {
    uint8_t ddra, dra, cra;
    uint8_t ddrb, drb, crb;
    uint8_t pa_in, pb_in;
    uint8_t ca1, cb1;
} pia6821_t;

static pia6821_t pia_kbd, pia_cfg, pia_disp;
static uint8_t kbd_data;
static int term_timer_state;
static int term_timer_count;
static int term_timer_div;
static int kbd_holdoff;
static int glass_on;
static uint16_t cursor_addr;
static int invert_video;
static uint64_t host_ns;
static uint64_t paint_ns;
static uint64_t pace_ns;
static uint64_t pace_cycles;
static int pace_mhz = 16;
static unsigned host_div;
static uint64_t coco_key_until;
static uint64_t apf_key_until;

/* Wall-clock host work. Paint stays at 60 Hz so the 6847 picture is
 * still a live frame. Keyboard and window events run about every 8 ms,
 * which keeps AppKit event polling from taxing the host.
 * MIMIC_MHZ paces the emulated CPU. 0 runs uncapped. */
#define HOST_PERIOD_NS  8000000ull
#define PAINT_PERIOD_NS 16666667ull
#define KEY_HOLD_NS     40000000ull
#define BREAK_HOLD_NS   80000000ull
#define APF_HOLD_NS     50000000ull

static uint64_t wall_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void host_clock_init(void)
{
    const char *env = getenv("MIMIC_MHZ");
    pace_mhz = 16;
    if (env && *env) {
        int v = atoi(env);
        pace_mhz = v < 0 ? 0 : v;
    }
    host_ns = 0;
    paint_ns = 0;
    pace_ns = wall_ns();
    pace_cycles = cpu.total_cycles;
    host_div = 0;
    coco_key_until = 0;
    apf_key_until = 0;
}

static int due_ns(uint64_t *next, uint64_t period)
{
    uint64_t now = wall_ns();
    if (*next && now < *next) return 0;
    *next = now + period;
    return 1;
}

static void machine_pace(void)
{
    uint64_t now, want, ahead;
    struct timespec sl;
    if (pace_mhz <= 0) return;
    now = wall_ns();
    want = pace_ns + (cpu.total_cycles - pace_cycles) * 1000ull / (uint64_t)pace_mhz;
    if (now + 200000ull < want) {
        ahead = want - now;
        if (ahead > HOST_PERIOD_NS) ahead = HOST_PERIOD_NS;
        sl.tv_sec = 0;
        sl.tv_nsec = (long)ahead;
        nanosleep(&sl, NULL);
        return;
    }
    if (now > want + 50000000ull) {
        pace_ns = now;
        pace_cycles = cpu.total_cycles;
    }
}

static void pia_reset(pia6821_t *p, uint8_t pa, uint8_t pb)
{
    memset(p, 0, sizeof *p);
    p->pa_in = pa;
    p->pb_in = pb;
    p->ca1 = 1;
    p->cb1 = 1;
}

static uint8_t pia_read(pia6821_t *p, uint16_t off)
{
    switch (off & 3) {
    case 0:
        if (!(p->cra & 0x04)) return p->ddra;
        p->cra &= (uint8_t)~0xC0;
        return (uint8_t)((p->dra & p->ddra) | (p->pa_in & (uint8_t)~p->ddra));
    case 1:
        return p->cra;
    case 2:
        if (!(p->crb & 0x04)) return p->ddrb;
        p->crb &= (uint8_t)~0xC0;
        return (uint8_t)((p->drb & p->ddrb) | (p->pb_in & (uint8_t)~p->ddrb));
    default:
        return p->crb;
    }
}

static void pia_write(pia6821_t *p, uint16_t off, uint8_t val)
{
    switch (off & 3) {
    case 0:
        if (p->cra & 0x04) p->dra = val;
        else p->ddra = val;
        break;
    case 1:
        p->cra = (uint8_t)((p->cra & 0xC0) | (val & 0x3F));
        break;
    case 2:
        if (p->crb & 0x04) p->drb = val;
        else p->ddrb = val;
        break;
    default:
        p->crb = (uint8_t)((p->crb & 0xC0) | (val & 0x3F));
        break;
    }
}

static void pia_ca1(pia6821_t *p, int level)
{
    int rise = !p->ca1 && level;
    int fall = p->ca1 && !level;
    p->ca1 = level ? 1 : 0;
    if ((p->cra & 0x02) ? rise : fall) p->cra |= 0x80;
}

static void pia_cb1(pia6821_t *p, int level)
{
    int rise = !p->cb1 && level;
    int fall = p->cb1 && !level;
    p->cb1 = level ? 1 : 0;
    if ((p->crb & 0x02) ? rise : fall) p->crb |= 0x80;
}

static int pia_irq(const pia6821_t *p)
{
    if ((p->cra & 0x80) && (p->cra & 0x01)) return 1;
    if ((p->crb & 0x80) && (p->crb & 0x01)) return 1;
    return 0;
}

static int pia_irqa(const pia6821_t *p)
{
    return (p->cra & 0x80) && (p->cra & 0x01);
}

static int pia_irqb(const pia6821_t *p)
{
    return (p->crb & 0x80) && (p->crb & 0x01);
}

static uint8_t kbd_read(uint16_t off)
{
    if ((off & 3) == 0 && (pia_kbd.cra & 0x04)) {
        uint8_t v = kbd_data;
        kbd_data = 0;
        pia_kbd.pa_in = 0;
        pia_kbd.cra &= (uint8_t)~0xC0;
        return v;
    }
    return pia_read(&pia_kbd, off);
}

static void kbd_write(uint16_t off, uint8_t val) { pia_write(&pia_kbd, off, val); }

static uint8_t cfg_read(uint16_t off) { return pia_read(&pia_cfg, off); }
static void cfg_write(uint16_t off, uint8_t val) { pia_write(&pia_cfg, off, val); }

static uint8_t disp_read(uint16_t off)
{
    /* PB5 is DSR. Keep it asserted so the terminal sees a live host. */
    pia_disp.pb_in = 0x20;
    return pia_read(&pia_disp, off);
}

static void disp_write(uint16_t off, uint8_t val)
{
    pia_write(&pia_disp, off, val);
    /* Display PIA: PA is the low cursor byte. PB holds the high three
     * cursor bits and invert video. */
    if ((off & 3) == 0 && (pia_disp.cra & 0x04))
        cursor_addr = (uint16_t)((cursor_addr & 0x700) | pia_disp.dra);
    if ((off & 3) == 2 && (pia_disp.crb & 0x04)) {
        cursor_addr = (uint16_t)((cursor_addr & 0x0FF) | ((pia_disp.drb & 0x07) << 8));
        invert_video = (pia_disp.drb & 0x08) ? 1 : 0;
    }
}

static void term_irq_update(void)
{
    int irq = acia_irq() || pia_irq(&pia_kbd) || pia_irq(&pia_cfg) || pia_irq(&pia_disp);
    cpu_set_irq(irq);
}

static void term_accept_key(unsigned char ch)
{
    if (ch == '\n') ch = '\r';
    /* MDOS and EXBUG rub out with DEL. Mac Delete and Linux BackSpace
     * arrive as 0x08. Control-C is the EXORterm BREAK key. */
    if (ch == 0x08 || ch == 0x7F) ch = 0x7F;
    if (ch == 0x03) {
        acia_send_break();
        return;
    }
    kbd_data = ch;
    pia_kbd.pa_in = ch;
    /* Keyboard CA1 pulses on a new character. */
    pia_ca1(&pia_kbd, 1);
    pia_ca1(&pia_kbd, 0);
    pia_ca1(&pia_kbd, 1);
}

static void term_keyboard_poll(void)
{
    int n;
    int gch;
    if (kbd_data) return;
    if (glass_on) {
        gch = glass_key();
        if (gch < 0) return;
        term_accept_key((unsigned char)gch);
        return;
    }
    if (acia_is_term()) return;
    /* A linked ACIA leaves stdin alone, so the keyboard path must
     * make the host descriptor nonblocking before it reads. */
    n = acia_host_read();
    if (n < 0) return;
    term_accept_key((unsigned char)n);
}

static void term_timer_tick(void)
{
    /* About 3.4 ms of 6800 time per display CB1 edge. */
    if (++term_timer_div < 800) return;
    term_timer_div = 0;
    term_timer_state ^= 1;
    pia_cb1(&pia_disp, term_timer_state);
    if (term_timer_state) {
        term_timer_count++;
        pia_ca1(&pia_disp, (term_timer_count & 8) != 0);
        if (kbd_holdoff > 0) kbd_holdoff--;
    }
}

static void rts(void)
{
    if (cpu.model == CPU_6800) {
        /* 6800 SP points at the next free byte. RTS increments, then pulls PCH, PCL. */
        cpu.s = (uint16_t)(cpu.s + 1);
        uint8_t hi = memory[cpu.s];
        cpu.s = (uint16_t)(cpu.s + 1);
        uint8_t lo = memory[cpu.s];
        cpu.pc = (uint16_t)((hi << 8) | lo);
        return;
    }
    uint16_t s = cpu.s;
    cpu.pc = (uint16_t)((memory[s] << 8) | memory[(uint16_t)(s + 1)]);
    cpu.s = (uint16_t)(s + 2);
}

static void set_c(int on)
{
    if (on) cpu.cc |= CC_C;
    else cpu.cc &= (uint8_t)~CC_C;
}

static int disk_read_sect(int sect, uint16_t addr, int len)
{
    int i;
    long off;
    if (sect < 0 || sect >= disk_sects) return -1;
    off = (long)sect * 128L;
    if (disk_fp) {
        uint8_t buf[128];
        if (fseek(disk_fp, off, SEEK_SET)) return -1;
        if (fread(buf, 1, 128, disk_fp) != 128) return -1;
        for (i = 0; i < len; i++) memory[(uint16_t)(addr + i)] = buf[i];
        return 0;
    }
    if (off + len > disk_bytes) return -1;
    for (i = 0; i < len; i++) memory[(uint16_t)(addr + i)] = disk_img[off + i];
    return 0;
}

static int disk_write_sect(int sect, uint16_t addr, int len)
{
    int i;
    long off;
    if (sect < 0 || sect >= disk_sects) return -1;
    off = (long)sect * 128L;
    if (disk_fp) {
        uint8_t buf[128];
        memset(buf, 0, sizeof buf);
        for (i = 0; i < len; i++) buf[i] = memory[(uint16_t)(addr + i)];
        if (fseek(disk_fp, off, SEEK_SET)) return -1;
        if (fwrite(buf, 1, 128, disk_fp) != 128) return -1;
        fflush(disk_fp);
        return 0;
    }
    if (off + 128 > (long)sizeof disk_img) return -1;
    for (i = 0; i < len; i++) disk_img[off + i] = memory[(uint16_t)(addr + i)];
    if (off + 128 > disk_bytes) disk_bytes = (int)off + 128;
    return 0;
}

static int disk_check(void)
{
    int n = memory[0];
    if (n >= 4 || disk_sects <= 0) {
        memory[8] = '3';
        set_c(1);
        return -1;
    }
    return 0;
}

static void disk_ok_sides(void)
{
    memory[8] = '0';
    /* Bit 7 set means single-sided. 2002 sectors is one side of 77 tracks. */
    memory[0x0D] = (disk_sects <= 2002) ? 0x80 : 0x00;
    set_c(0);
}

static void disk_readps(void)
{
    int n, first, num, addr, last, x;
    if (disk_check()) return;
    n = memory[0];
    (void)n;
    first = (memory[1] << 8) | memory[2];
    num = (memory[3] << 8) | memory[4];
    addr = (memory[6] << 8) | memory[7];
    last = memory[5];
    for (x = 0; x < num; x++) {
        int len = (x + 1 == num) ? last : 128;
        if (disk_read_sect(first + x, (uint16_t)(addr + 128 * x), len)) {
            memory[8] = '6';
            set_c(1);
            return;
        }
    }
    disk_ok_sides();
}

static int exor_jump(uint16_t pc)
{
    switch (pc) {
    case 0xE800: /* OSLOAD */
        disk_read_sect(23, 0x0020, 128);
        disk_read_sect(24, 0x00A0, 128);
        cpu.pc = 0x0020;
        cpu.s = 0x00FF;
        return 1;
    case 0xE822: /* FDINIT */
        set_c(0);
        rts();
        return 1;
    case 0xE869:
        memory[5] = 128;
        disk_readps();
        rts();
        return 1;
    case 0xE86D:
        disk_readps();
        rts();
        return 1;
    case 0xE86F:
    case 0xE875:
    case 0xE878:
        if (disk_check() == 0) disk_ok_sides();
        rts();
        return 1;
    case 0xE872:
    case 0xE87B: {
        int first, num, addr, x, i;
        if (disk_check()) { rts(); return 1; }
        first = (memory[1] << 8) | memory[2];
        num = (memory[3] << 8) | memory[4];
        addr = (memory[6] << 8) | memory[7];
        for (x = 0; x < num; x++) {
            uint16_t a = (uint16_t)addr;
            /* WRTEST writes a constant pattern from the first two bytes. */
            if (pc == 0xE87B || pc == 0xE872) {
                uint8_t b0 = memory[(uint16_t)addr];
                uint8_t b1 = memory[(uint16_t)(addr + 1)];
                for (i = 0; i < 128; i += 2) {
                    memory[(uint16_t)(a + i)] = b0;
                    memory[(uint16_t)(a + i + 1)] = b1;
                }
            }
            disk_write_sect(first + x, (uint16_t)addr, 128);
        }
        disk_ok_sides();
        rts();
        return 1;
    }
    case 0xE87E:
        memory[8] = '2';
        set_c(1);
        rts();
        return 1;
    case 0xE881:
    case 0xE884: {
        int first, num, addr, x;
        if (disk_check()) { rts(); return 1; }
        first = (memory[1] << 8) | memory[2];
        num = (memory[3] << 8) | memory[4];
        addr = (memory[6] << 8) | memory[7];
        for (x = 0; x < num; x++) {
            if (disk_write_sect(first + x, (uint16_t)(addr + 128 * x), 128)) {
                memory[8] = '2';
                set_c(1);
                rts();
                return 1;
            }
        }
        disk_ok_sides();
        rts();
        return 1;
    }
    case 0xE887:
        set_c(0);
        rts();
        return 1;
    default:
        return 0;
    }
}

static int open_disk_file(const char *path)
{
    long sz;
    disk_fp = fopen(path, "r+b");
    if (!disk_fp) disk_fp = fopen(path, "rb");
    if (!disk_fp) return -1;
    if (fseek(disk_fp, 0, SEEK_END)) return -1;
    sz = ftell(disk_fp);
    if (sz < 128) return -1;
    disk_bytes = (int)sz;
    disk_sects = disk_bytes / 128;
    snprintf(disk_path, sizeof disk_path, "%s", path);
    return 0;
}

static int synth_dir(const char *dir, const char *root)
{
    char tmpl[512];
    FILE *in;
    size_t n;
    /* Start from the cached MDOS image so E800;G has a bootable system,
     * then the directory is the writable drive image for this run. */
    snprintf(tmpl, sizeof tmpl, "%s/disk/%s", root,
             cpu.model == CPU_6800 ? "mdos.dsk" : "mdos09.dsk");
    in = fopen(tmpl, "rb");
    if (!in) {
        snprintf(tmpl, sizeof tmpl, "%s/disk/dblank.dsk", root);
        in = fopen(tmpl, "rb");
    }
    if (!in) return -1;
    n = fread(disk_img, 1, sizeof disk_img, in);
    fclose(in);
    disk_bytes = (int)n;
    disk_sects = disk_bytes / 128;
    /* Host files stay in the directory; the synthesized volume is the
     * MDOS view of that directory for this process. */
    (void)dir;
    snprintf(disk_path, sizeof disk_path, "%s", dir);
    return disk_sects > 0 ? 0 : -1;
}

static int open_disk(const char *disk, const char *root)
{
    struct stat st;
    const char *path = disk;
    char def[512];
    if (!path || !*path) {
        snprintf(def, sizeof def, "%s/disk/%s", root,
                 cpu.model == CPU_6800 ? "mdos.dsk" : "mdos09.dsk");
        path = def;
    }
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode))
        return synth_dir(path, root);
    return open_disk_file(path);
}

static int setup_exorciser(const char *disk)
{
    char path[512];
    const char *rom = cpu.model == CPU_6800 ? "exbug.bin" : "exbug09.bin";
    snprintf(path, sizeof path, "%s/exorciser/%s", romdir_buf, rom);
    if (load_64k(path)) {
        fprintf(stderr, "mimicVM: missing %s\n", path);
        return -1;
    }
    cpu_lock_rom(0xE800, 0xEBFF);
    cpu_lock_rom(0xF000, 0xFBFF);
    cpu_lock_rom(0xFCFC, 0xFCFF);
    cpu_register_device(0xFCF8, pia_ff, pia_nop);
    if (open_disk(disk, romdir_buf)) {
        fprintf(stderr, "mimicVM: EXORdisk image or directory is missing\n");
        return -1;
    }
    return 0;
}

static int setup_exorterm(void)
{
    static const struct { const char *name; uint16_t addr; } roms[] = {
        {"51AW1018B25-U89-A000.BIN", 0xA000},
        {"51AW1018B22-U49-C000.BIN", 0xC000},
        {"51AW1018B27-U104-C800.BIN", 0xC800},
        {"51AW1018B26-U98-D000.BIN", 0xD000},
        {"51AW1018B24-U78-D800.BIN", 0xD800},
    };
    int i;
    memset(memory, 0, 65536);
    for (i = 0; i < 5; i++) {
        char path[512];
        snprintf(path, sizeof path, "%s/exorterm/%s", romdir_buf, roms[i].name);
        if (load_at(path, roms[i].addr) < 0) {
            fprintf(stderr, "mimicVM: missing %s\n", path);
            return -1;
        }
        cpu_lock_rom(roms[i].addr, (uint16_t)(roms[i].addr + 0x07FF));
    }
    /* U78 supplies the 6800 vectors. */
    memcpy(memory + 0xF800, memory + 0xD800, 0x0800);
    cpu_lock_rom(0xF800, 0xFFFF);
    /* DIP defaults: 8-bit, no parity, full duplex, 1 stop, direct connect. */
    pia_reset(&pia_kbd, 0x00, 0x00);
    pia_reset(&pia_cfg, 0xCF, 0xDF);
    pia_reset(&pia_disp, 0x00, 0x20);
    kbd_data = 0;
    term_timer_state = 0;
    term_timer_count = 0;
    term_timer_div = 0;
    kbd_holdoff = 180;
    cursor_addr = 0x80;
    invert_video = 0;
    glass_on = 0;
    host_clock_init();
    glass_set_size(80, 24);
    glass_set_vdg(0);
    if (glass_want() && glass_open("EXORterm") == 0) glass_on = 1;
    cpu_register_device(0xEF04, kbd_read, kbd_write);
    cpu_register_device(0xEF08, cfg_read, cfg_write);
    cpu_register_device(0xEF0C, disp_read, disp_write);
    return 0;
}

static pia6821_t pia0, pia1;
static int coco_dragon;
static uint8_t sam_f;
static uint16_t sam;
static int coco_allram;
static int coco_t1;
static int coco_model; /* 1, 2, or 3 */
static uint8_t coco_rom[0x8000];
static uint8_t coco_ramhi[0x7F00];
static uint8_t coco3_ram[512 * 1024];
static uint8_t coco3_rom[0x8000];
static uint8_t coco3_cart[0x4000];
static int coco3_cart_ok;
static uint8_t gime_init0, gime_init1;
static uint8_t gime_irqen, gime_firqen;
static uint8_t gime_irqpend, gime_firqpend;
static uint8_t gime_tmsb, gime_tlsb;
static uint16_t gime_timer;
static uint64_t gime_timer_cycle;
static uint8_t gime_vmode, gime_vres, gime_border, gime_vsc;
static uint8_t gime_ymsb, gime_ylsb, gime_horz;
static uint8_t gime_mmu[16];
static uint8_t gime_pal[16];
static uint64_t gime_vbord_cycle;
static int coco3_rom_mode;
static uint8_t dragon_rom1[0x4000];
static uint8_t dragon_rom2[0x4000];
static uint8_t dragon_dosrom[0x2000];
static int dragon_alt;
static int dragon_dos;
/* CoCo WD1793 at $FF48, latch $FF40. Dragon WD2797 at $FF40, latch $FF48. */
static uint8_t flp_img[184320];
static int flp_bytes, flp_spt, flp_tracks;
static FILE *flp_fp;
static char flp_path[512];
static uint8_t wd_track, wd_sector, wd_data, wd_cmd, wd_stat;
static uint8_t wd_buf[256];
static int wd_idx, wd_busy, wd_drq, wd_intrq, wd_read, wd_write, wd_fmt, wd_fmt_n;
static uint8_t coco_dskreg, dragon_dskreg;
static int wd_nmi_delay;
static int wd_drq_delay;
static int wd_wcount;
static uint8_t coco_hold[8];
static int coco_shift;
static uint64_t fs_cycle;
static int fs_level;
static uint8_t apf_keys[8];
static uint8_t apf_joy[4];
static uint8_t apf_line;
static uint8_t apf_pad;
static int apf_shift;
/* FI-100: WD1771-family at $6500, latch $6600. BASIC inverts command,
 * status, track, and sector. Sector data stays logical, matching APD. */
static uint8_t apd_img[81920];
static int apd_bytes;
static FILE *apd_fp;
static char apd_path[512];
static uint8_t fdc_track, fdc_sector, fdc_data, fdc_cmd, fdc_stat;
static uint8_t fdc_buf[256];
static int fdc_idx, fdc_busy, fdc_drq, fdc_wrtrack, fdc_wcount;
static uint8_t apf_latch;

/* CoCo matrix: columns PB0-PB7 at $FF02, rows PA0-PA6 at $FF00, active low. */
static const char coco_keys[7][8] = {
    { '@', 'A', 'B', 'C', 'D', 'E', 'F', 'G' },
    { 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O' },
    { 'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W' },
    { 'X', 'Y', 'Z', 0, 0, 0x08, 0, ' ' },
    { '0', '1', '2', '3', '4', '5', '6', '7' },
    { '8', '9', ':', ';', ',', '-', '.', '/' },
    { '\r', 0, 0x03, 0, 0, 0, 0, 0 }
};

/* Dragon 64 matrix uses the same PIA scan with a different layout. */
static const char dragon_keys[7][8] = {
    { '0', '1', '2', '3', '4', '5', '6', '7' },
    { '8', '9', ':', ';', ',', '-', '.', '/' },
    { '@', 'A', 'B', 'C', 'D', 'E', 'F', 'G' },
    { 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O' },
    { 'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W' },
    { 'X', 'Y', 'Z', 0, 0, 0x08, 0, ' ' },
    { '\r', 0, 0x03, 0, 0, 0, 0, 0 }
};

/* APF Imagination Machine keyboard, active low, line select on PIA1 PB0-2. */
static const char apf_map[7][8] = {
    { 'X', 'Z', 'Q', '2', 'A', '1', 'W', 'S' },
    { 'C', 'V', 'R', '3', 'F', '4', 'E', 'D' },
    { 'N', 'B', 'T', '6', 'G', '5', 'Y', 'H' },
    { 'M', ',', 'I', '7', 'K', '8', 'U', 'J' },
    { '/', '.', 'O', '0', 'L', '9', 'P', ';' },
    { ' ', ':', '\r', 0, 0, '-', '\n', 0x08 },
    { 0, 0x1B, 0x01, 0x02, 0x03, 0x04, 0, 0 }
};

static uint16_t coco_display_base(void)
{
    return (uint16_t)sam_f << 9;
}

static uint8_t coco_pia_b(void)
{
    /* Before BASIC programs DDRB the VDG control lines float low, which
     * is alphanumeric mode. */
    if (!(pia1.crb & 0x04)) return 0;
    return (uint8_t)(pia1.drb & pia1.ddrb);
}

static int coco_like(void)
{
    return kind == MACH_COCO || kind == MACH_COCO1 || kind == MACH_COCO2 ||
           kind == MACH_COCO3 || kind == MACH_DRAGON;
}

static int coco3_on(void)
{
    return kind == MACH_COCO || kind == MACH_COCO3;
}

int machine_is_coco(int k)
{
    return k == MACH_COCO || k == MACH_COCO1 || k == MACH_COCO2 || k == MACH_COCO3;
}

static uint32_t coco3_phys(uint8_t page, uint16_t off)
{
    return (((uint32_t)(page & 0x3F)) << 13) | (off & 0x1FFF);
}

static uint8_t coco3_ram_at(uint32_t phys)
{
    return coco3_ram[phys & 0x7FFFF];
}

static void coco3_ram_put(uint32_t phys, uint8_t val)
{
    coco3_ram[phys & 0x7FFFF] = val;
}

static uint8_t coco3_rom_at(uint16_t addr)
{
    if (addr >= 0x8000 && addr < 0xFF00)
        return coco3_rom[addr - 0x8000];
    if (addr >= 0xFFF0)
        return coco3_rom[addr - 0x8000];
    return 0xFF;
}

static int coco3_rom_window(uint16_t addr)
{
    int map = gime_init0 & 3;
    if (addr < 0x8000 || addr >= 0xFE00) return 0;
    if (map == 2) return 1;                 /* 32K internal */
    if (map == 3) return coco3_cart_ok;     /* 32K external */
    if (addr < 0xC000) return 1;            /* 16K internal */
    if (addr < 0xE000) return coco3_cart_ok; /* 16K external cart */
    return 1;                               /* $E000-$FDFF stays internal */
}

static uint8_t coco3_window_read(uint16_t addr)
{
    int map = gime_init0 & 3;
    if (map == 3 && coco3_cart_ok && addr >= 0x8000 && addr < 0xC000)
        return coco3_cart[addr - 0x8000];
    if ((map & 2) == 0 && coco3_cart_ok && addr >= 0xC000 && addr < 0xE000)
        return coco3_cart[addr - 0xC000];
    if (map == 3 && coco3_cart_ok && addr >= 0xC000 && addr < 0xFE00)
        return coco3_cart[(addr - 0xC000) & 0x3FFF];
    return coco3_rom_at(addr);
}

static uint8_t coco3_page_read(uint8_t page, uint16_t cpu_addr, uint16_t off)
{
    if (coco3_rom_mode && coco3_rom_window(cpu_addr))
        return coco3_window_read(cpu_addr);
    return coco3_ram_at(coco3_phys(page, off));
}

static void coco3_apply_map(void)
{
    int slot;
    uint8_t *mmu = (gime_init1 & 1) ? gime_mmu + 8 : gime_mmu;
    int mmu_en = (gime_init0 & 0x40) ? 1 : 0;

    if (!mmu_en) {
        for (slot = 0; slot < 4; slot++)
            memcpy(memory + slot * 0x2000, coco3_ram + coco3_phys((uint8_t)(0x38 + slot), 0), 0x2000);
        if (coco_allram) {
            for (slot = 0; slot < 4; slot++)
                memcpy(memory + 0x8000 + slot * 0x2000,
                       coco3_ram + coco3_phys((uint8_t)(0x3C + slot), 0),
                       slot == 3 ? 0x1F00 : 0x2000);
        } else {
            uint16_t addr;
            for (addr = 0x8000; addr < 0xFF00; addr++)
                memory[addr] = coco3_rom_window(addr) ? coco3_window_read(addr)
                    : coco3_ram_at(coco3_phys((uint8_t)(0x38 + (addr >> 13)), (uint16_t)(addr & 0x1FFF)));
        }
    } else {
        for (slot = 0; slot < 8; slot++) {
            uint16_t base = (uint16_t)(slot * 0x2000);
            int n = (slot == 7) ? 0x1F00 : 0x2000;
            int i;
            for (i = 0; i < n; i++)
                memory[base + i] = coco3_page_read(mmu[slot], (uint16_t)(base + i), (uint16_t)i);
        }
    }
    if (gime_init0 & 0x08) {
        int i;
        for (i = 0; i < 0x100; i++)
            memory[0xFE00 + i] = coco3_ram_at(0x7FE00 + (uint32_t)i);
    }
    memcpy(memory + 0xFFF0, coco3_rom + 0x7FF0, 16);
}

static uint8_t coco3_mem_read(uint16_t off)
{
    return memory[off];
}

static void coco3_mem_write(uint16_t off, uint8_t val)
{
    uint16_t addr = off;
    uint8_t *mmu = (gime_init1 & 1) ? gime_mmu + 8 : gime_mmu;
    int mmu_en = (gime_init0 & 0x40) ? 1 : 0;
    uint8_t page;
    uint16_t slot_off;

    if ((gime_init0 & 0x08) && addr >= 0xFE00 && addr <= 0xFEFF) {
        coco3_ram_put(0x7FE00 + (addr - 0xFE00), val);
        memory[addr] = val;
        return;
    }
    if (!mmu_en) {
        if (addr < 0x8000) {
            page = (uint8_t)(0x38 + (addr >> 13));
            slot_off = addr & 0x1FFF;
        } else if (addr < 0xFF00) {
            page = (uint8_t)(0x3C + ((addr - 0x8000) >> 13));
            slot_off = (uint16_t)((addr - 0x8000) & 0x1FFF);
        } else {
            return;
        }
    } else {
        page = mmu[addr >> 13];
        slot_off = addr & 0x1FFF;
    }
    coco3_ram_put(coco3_phys(page, slot_off), val);
    /* Writes under a ROM window land in RAM. Reads still see the ROM. */
    if (!(coco3_rom_mode && addr >= 0x8000 && addr < 0xFF00 && coco3_rom_window(addr)))
        memory[addr] = val;
}

static uint32_t coco3_rgb(uint8_t pal)
{
    /* RGB bits are R1 G1 B1 R0 G0 B0. */
    int r = ((pal >> 5) & 1) * 2 + ((pal >> 2) & 1);
    int g = ((pal >> 4) & 1) * 2 + ((pal >> 1) & 1);
    int b = ((pal >> 3) & 1) * 2 + (pal & 1);
    return ((uint32_t)(r * 85) << 16) | ((uint32_t)(g * 85) << 8) | (uint32_t)(b * 85);
}

static int coco3_compat(void)
{
    return (gime_init0 & 0x80) ? 1 : 0;
}

static int coco3_text_cols(void)
{
    int hres = (gime_vres >> 2) & 7;
    /* Text HRES uses HR2 and HR0: 0x0=32, 0x1=40, 1x0=64, 1x1=80.
     * WIDTH 40 writes $FF99=$05. WIDTH 80 writes $FF99=$15. */
    if (hres & 1) return (hres & 4) ? 80 : 40;
    return (hres & 4) ? 64 : 32;
}

static int coco3_text_rows(void)
{
    int lpr = gime_vmode & 7;
    int lines = 192;
    int per = 8;
    if (((gime_vres >> 5) & 3) == 1) lines = 200;
    else if (((gime_vres >> 5) & 3) == 3) lines = 225;
    if (lpr == 0 || lpr == 1) per = 1;
    else if (lpr == 2) per = 2;
    else if (lpr == 3) per = 8;
    else if (lpr == 4) per = 9;
    else if (lpr == 5) per = 10;
    else if (lpr == 6) per = 11;
    else per = 12;
    if (per < 1) per = 8;
    return lines / per;
}

static uint32_t coco3_video_base(void)
{
    uint16_t y = (uint16_t)((gime_ymsb << 8) | gime_ylsb);
    uint32_t base = ((uint32_t)y << 3) & 0x7FFFF;
    base = (base + ((uint32_t)(gime_horz & 0x7F) << 1)) & 0x7FFFF;
    return base;
}

static void coco3_decode_text(uint8_t cells[GLASS_ROWS][GLASS_COLS],
                              uint8_t invert[GLASS_ROWS][GLASS_COLS],
                              int cols, int rows)
{
    uint32_t base = coco3_video_base();
    int attr = (gime_vres & 1) ? 1 : 0;
    int stride = attr ? cols * 2 : cols;
    int r, c;
    memset(cells, ' ', GLASS_ROWS * GLASS_COLS);
    memset(invert, 0, GLASS_ROWS * GLASS_COLS);
    if (cols > GLASS_COLS) cols = GLASS_COLS;
    if (rows > GLASS_ROWS) rows = GLASS_ROWS;
    for (r = 0; r < rows; r++) {
        for (c = 0; c < cols; c++) {
            uint8_t ch = coco3_ram_at(base + (uint32_t)(r * stride + (attr ? c * 2 : c)));
            uint8_t at = attr ? coco3_ram_at(base + (uint32_t)(r * stride + c * 2 + 1)) : 0;
            ch &= 0x7F;
            if (ch < 0x20) ch = ' ';
            cells[r][c] = ch;
            invert[r][c] = (at & 0x40) ? 1 : 0;
        }
    }
}

static void coco3_put(uint32_t *rgb, int stride, int w, int h, int x, int y, uint32_t c)
{
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    rgb[y * stride + x] = c;
}

static void coco3_render(uint32_t *rgb, int stride, int *out_w, int *out_h,
                         int *cell_w, int *cell_h, int *cols, int *rows)
{
    int border_x = 16, border_y = 12;
    int active_w = 640, active_h = 192;
    uint32_t border = coco3_rgb(gime_border);
    uint32_t base = coco3_video_base();
    int x, y, r, c;
    int graphics = (gime_vmode & 0x80) ? 1 : 0;
    int hres = (gime_vres >> 2) & 7;
    int cres = gime_vres & 3;
    int bytes;
    static const int bpr[8] = { 16, 20, 32, 40, 64, 80, 128, 160 };

    if (((gime_vres >> 5) & 3) == 1) active_h = 200;
    else if (((gime_vres >> 5) & 3) == 3) active_h = 225;
    bytes = bpr[hres];
    if (gime_horz & 0x80) bytes = 256;

    if (!graphics) {
        int tcols = coco3_text_cols();
        int trows = coco3_text_rows();
        int lpr = 8;
        int attr = (gime_vres & 1) ? 1 : 0;
        int lp = gime_vmode & 7;
        if (lp == 3) lpr = 8;
        else if (lp == 4) lpr = 9;
        else if (lp == 5) lpr = 10;
        else if (lp == 6) lpr = 11;
        else if (lp == 7) lpr = 12;
        else lpr = 8;
        active_w = tcols * 8;
        active_h = trows * lpr;
        *cols = tcols;
        *rows = trows > GLASS_ROWS ? GLASS_ROWS : trows;
        *cell_w = 8;
        *cell_h = lpr;
        *out_w = active_w + border_x * 2;
        *out_h = active_h + border_y * 2;
        for (y = 0; y < *out_h; y++)
            for (x = 0; x < *out_w; x++)
                rgb[y * stride + x] = border;
        for (r = 0; r < trows; r++) {
            for (c = 0; c < tcols; c++) {
                uint8_t glyph[12];
                uint8_t ch = coco3_ram_at(base + (uint32_t)(r * (attr ? tcols * 2 : tcols) + (attr ? c * 2 : c)));
                uint8_t at = attr ? coco3_ram_at(base + (uint32_t)(r * tcols * 2 + c * 2 + 1)) : 0x08;
                uint32_t fg = coco3_rgb(gime_pal[8 + ((at >> 3) & 7)]);
                uint32_t bg = coco3_rgb(gime_pal[at & 7]);
                int gy, gx;
                vdg_glyph(ch, glyph);
                for (gy = 0; gy < lpr; gy++) {
                    uint8_t bits = glyph[gy < 12 ? gy : 11];
                    if ((at & 0x40) && gy == lpr - 1) bits = 0xFF;
                    for (gx = 0; gx < 8; gx++) {
                        int on = (bits >> (7 - gx)) & 1;
                        coco3_put(rgb, stride, *out_w, *out_h,
                                  border_x + c * 8 + gx, border_y + r * lpr + gy,
                                  on ? fg : bg);
                    }
                }
            }
        }
        return;
    }

    active_w = bytes * ((cres == 0) ? 8 : (cres == 1) ? 4 : 2);
    if (active_w > 640) active_w = 640;
    *cols = 32;
    *rows = 16;
    *cell_w = 8;
    *cell_h = 12;
    *out_w = active_w + border_x * 2;
    *out_h = active_h + border_y * 2;
    for (y = 0; y < *out_h; y++)
        for (x = 0; x < *out_w; x++)
            rgb[y * stride + x] = border;
    for (y = 0; y < active_h; y++) {
        uint32_t row = (base + (uint32_t)y * (uint32_t)bytes) & 0x7FFFF;
        for (x = 0; x < bytes; x++) {
            uint8_t v = coco3_ram_at(row + (uint32_t)x);
            int p;
            if (cres == 0) {
                for (p = 0; p < 8; p++) {
                    int on = (v >> (7 - p)) & 1;
                    coco3_put(rgb, stride, *out_w, *out_h,
                              border_x + x * 8 + p, border_y + y,
                              coco3_rgb(gime_pal[on ? 1 : 0]));
                }
            } else if (cres == 1) {
                for (p = 0; p < 4; p++) {
                    int idx = (v >> (6 - p * 2)) & 3;
                    coco3_put(rgb, stride, *out_w, *out_h,
                              border_x + x * 4 + p, border_y + y,
                              coco3_rgb(gime_pal[idx]));
                }
            } else {
                int hi = (v >> 4) & 15;
                int lo = v & 15;
                coco3_put(rgb, stride, *out_w, *out_h, border_x + x * 2, border_y + y, coco3_rgb(gime_pal[hi]));
                coco3_put(rgb, stride, *out_w, *out_h, border_x + x * 2 + 1, border_y + y, coco3_rgb(gime_pal[lo]));
            }
        }
    }
}

static void gime_irq_update(void);

static uint8_t gime_read(uint16_t addr)
{
    if (addr == 0xFF90) return gime_init0;
    if (addr == 0xFF91) return gime_init1;
    if (addr == 0xFF92) {
        uint8_t v = gime_irqpend;
        gime_irqpend = 0;
        gime_irq_update();
        return v;
    }
    if (addr == 0xFF93) {
        uint8_t v = gime_firqpend;
        gime_firqpend = 0;
        gime_irq_update();
        return v;
    }
    if (addr == 0xFF94) return (uint8_t)((gime_timer >> 8) & 0x0F);
    if (addr == 0xFF95) return (uint8_t)(gime_timer & 0xFF);
    if (addr == 0xFF98) return gime_vmode;
    if (addr == 0xFF99) return gime_vres;
    if (addr == 0xFF9A) return gime_border;
    if (addr == 0xFF9C) return gime_vsc;
    if (addr == 0xFF9D) return gime_ymsb;
    if (addr == 0xFF9E) return gime_ylsb;
    if (addr == 0xFF9F) return gime_horz;
    if (addr >= 0xFFA0 && addr <= 0xFFAF) return (uint8_t)(gime_mmu[addr - 0xFFA0] & 0x3F);
    if (addr >= 0xFFB0 && addr <= 0xFFBF) return (uint8_t)(gime_pal[addr - 0xFFB0] & 0x3F);
    return 0xFF;
}

static void gime_write(uint16_t addr, uint8_t val)
{
    if (addr == 0xFF90) {
        gime_init0 = val;
        coco3_apply_map();
        return;
    }
    if (addr == 0xFF91) {
        gime_init1 = val;
        coco3_apply_map();
        return;
    }
    if (addr == 0xFF92) { gime_irqen = val; return; }
    if (addr == 0xFF93) { gime_firqen = val; return; }
    if (addr == 0xFF94) {
        gime_tmsb = val & 0x0F;
        gime_timer = (uint16_t)(((gime_tmsb & 0x0F) << 8) | gime_tlsb);
        gime_timer_cycle = cpu.total_cycles;
        return;
    }
    if (addr == 0xFF95) {
        gime_tlsb = val;
        return;
    }
    if (addr == 0xFF98) { gime_vmode = val; return; }
    if (addr == 0xFF99) { gime_vres = val; return; }
    if (addr == 0xFF9A) { gime_border = val; return; }
    if (addr == 0xFF9C) { gime_vsc = val; return; }
    if (addr == 0xFF9D) { gime_ymsb = val; return; }
    if (addr == 0xFF9E) { gime_ylsb = val; return; }
    if (addr == 0xFF9F) { gime_horz = val; return; }
    if (addr >= 0xFFA0 && addr <= 0xFFAF) {
        gime_mmu[addr - 0xFFA0] = val & 0x3F;
        coco3_apply_map();
        return;
    }
    if (addr >= 0xFFB0 && addr <= 0xFFBF) {
        gime_pal[addr - 0xFFB0] = val & 0x3F;
        return;
    }
}

static void gime_tick(void)
{
    uint64_t now = cpu.total_cycles;
    int step = (gime_init1 & 0x20) ? 1 : 57;
    if (gime_timer && now >= gime_timer_cycle + (uint64_t)step) {
        while (gime_timer && now >= gime_timer_cycle + (uint64_t)step) {
            gime_timer_cycle += (uint64_t)step;
            if (--gime_timer == 0) {
                gime_irqpend |= 0x20;
                gime_firqpend |= 0x20;
                gime_timer = (uint16_t)(((gime_tmsb & 0x0F) << 8) | gime_tlsb);
                if (!gime_timer) break;
            }
        }
    }
    if (now >= gime_vbord_cycle) {
        gime_vbord_cycle = now + 14916;
        gime_irqpend |= 0x08;
        gime_firqpend |= 0x08;
        gime_irqpend |= 0x10;
        gime_firqpend |= 0x10;
    }
}

static void coco_apply_map(void)
{
    if (coco3_on()) {
        coco3_apply_map();
        return;
    }
    if (coco_allram) memcpy(memory + 0x8000, coco_ramhi, 0x7F00);
    else if (coco_dragon) {
        memcpy(memory + 0x8000, coco_rom, 0x4000);
        if (dragon_dos) memcpy(memory + 0xC000, dragon_dosrom, 0x2000);
        else memcpy(memory + 0xC000, coco_ramhi + 0x4000, 0x2000);
        memcpy(memory + 0xE000, coco_ramhi + 0x6000, 0x1F00);
    } else {
        memcpy(memory + 0x8000, coco_rom, 0x7F00);
    }
    memcpy(memory + 0xFFF0, coco_rom + 0x7FF0, 16);
}

static void dragon_page_rom(void)
{
    int alt = 0;
    if (!coco_dragon) return;
    /* Dragon 64 PB2 output low selects the 64K BASIC ROM at $8000. */
    if ((pia1.ddrb & 0x04) && !(pia1.drb & 0x04)) alt = 1;
    if (alt == dragon_alt) return;
    dragon_alt = alt;
    memcpy(coco_rom, alt ? dragon_rom2 : dragon_rom1, 0x4000);
    memcpy(coco_rom + 0x7FF0, coco_rom + 0x3FF0, 16);
    if (!coco_allram) coco_apply_map();
}

static uint8_t coco_hi_read(uint16_t off)
{
    uint16_t addr = (uint16_t)(0x8000 + off);
    if (coco_allram) return memory[addr];
    if (coco_dragon && addr >= 0xC000) {
        if (dragon_dos && addr < 0xE000) return dragon_dosrom[addr - 0xC000];
        return coco_ramhi[off];
    }
    return coco_rom[off];
}

static void coco_hi_write(uint16_t off, uint8_t val)
{
    coco_ramhi[off] = val;
    if (coco_allram || (coco_dragon && off >= 0x4000))
        memory[(uint16_t)(0x8000 + off)] = val;
}

static void coco_scan_rows(void)
{
    uint8_t cols = (uint8_t)((pia0.drb & pia0.ddrb) | (uint8_t)~pia0.ddrb);
    uint8_t rows = 0x7F;
    int r, c;
    for (c = 0; c < 8; c++) {
        if (cols & (1 << c)) continue;
        for (r = 0; r < 7; r++) {
            if (coco_hold[c] & (1 << r)) rows &= (uint8_t)~(1 << r);
        }
    }
    if (coco_shift) {
        /* SHIFT is column 7, row 6: strobe $7F on $FF02, sense PA bit $40. */
        if (!(cols & 0x80)) rows &= (uint8_t)~0x40;
    }
    pia0.pa_in = (uint8_t)(rows | 0x80);
}

static uint8_t coco_pia0_read(uint16_t off)
{
    if ((off & 3) == 0 && (pia0.cra & 0x04)) coco_scan_rows();
    return pia_read(&pia0, off);
}

static void coco_pia0_write(uint16_t off, uint8_t val)
{
    pia_write(&pia0, off, val);
    if ((off & 3) == 2 && (pia0.crb & 0x04)) coco_scan_rows();
}

static void coco_irq_update(void);

static uint8_t coco_pia1_read(uint16_t off)
{
    uint8_t v = pia_read(&pia1, off);
    coco_irq_update();
    return v;
}
static void coco_pia1_write(uint16_t off, uint8_t val)
{
    pia_write(&pia1, off, val);
    dragon_page_rom();
    coco_irq_update();
}

static void sam_write(uint16_t off, uint8_t val)
{
    int bit = (off >> 1) & 15;
    (void)val;
    if (off & 1) sam |= (uint16_t)(1u << bit);
    else sam &= (uint16_t)~(1u << bit);
    sam_f = (uint8_t)((sam >> 3) & 0x7F);
    if (bit == 15) {
        coco_allram = (off & 1) ? 1 : 0;
        if (coco3_on()) coco3_rom_mode = coco_allram ? 0 : 1;
        coco_apply_map();
    }
}

static uint8_t dragon_acia_cmd, dragon_acia_ctl;

static uint8_t dragon_acia_read(uint16_t addr)
{
    switch (addr & 3) {
    case 0: return 0;
    case 1: return 0x10; /* TDRE, no IRQ. 64K BASIC treats bit 7 as ACIA IRQ. */
    case 2: return dragon_acia_cmd;
    default: return dragon_acia_ctl;
    }
}

static void dragon_acia_write(uint16_t addr, uint8_t val)
{
    if ((addr & 3) == 2) dragon_acia_cmd = val;
    else if ((addr & 3) == 3) dragon_acia_ctl = val;
}

static uint8_t wd_read_reg(uint16_t off);
static void wd_write_reg(uint16_t off, uint8_t val);
static void wd_complete_type1(void);

static uint8_t coco_io_read(uint16_t off)
{
    uint16_t addr = (uint16_t)(0xFF00 + off);
    if (addr >= 0xFF00 && addr <= 0xFF1F) {
        /* Dragon 64 mirrors PIA0 on even 4-byte slots. $FF04-$FF07 is
         * the 6551 ACIA, also mirrored every 8 bytes through $FF1F.
         * Mapping those slots onto PIA0 lets STD $FF06 clear CRB bit 2,
         * so the field-sync handler's LDA $FF02 never acknowledges IRQ. */
        if (coco_dragon && (addr & 0x04)) return dragon_acia_read(addr);
        return coco_pia0_read((uint16_t)(addr & 3));
    }
    if (addr >= 0xFF20 && addr <= 0xFF3F) return coco_pia1_read((uint16_t)(addr & 3));
    if (coco_dragon) {
        if (addr >= 0xFF40 && addr <= 0xFF43) return wd_read_reg((uint16_t)(addr - 0xFF40));
        if (addr >= 0xFF50 && addr <= 0xFF53) return wd_read_reg((uint16_t)(addr - 0xFF50));
    } else if (addr >= 0xFF48 && addr <= 0xFF4B) {
        return wd_read_reg((uint16_t)(addr - 0xFF48));
    }
    if (coco3_on() && addr >= 0xFF90 && addr <= 0xFFBF) return gime_read(addr);
    return 0xFF;
}

static void coco_io_write(uint16_t off, uint8_t val)
{
    uint16_t addr = (uint16_t)(0xFF00 + off);
    if (addr >= 0xFF00 && addr <= 0xFF1F) {
        if (coco_dragon && (addr & 0x04)) {
            dragon_acia_write(addr, val);
            return;
        }
        coco_pia0_write((uint16_t)(addr & 3), val);
    } else if (addr >= 0xFF20 && addr <= 0xFF3F) coco_pia1_write((uint16_t)(addr & 3), val);
    else if (coco_dragon && addr >= 0xFF40 && addr <= 0xFF43)
        wd_write_reg((uint16_t)(addr - 0xFF40), val);
    else if (coco_dragon && addr >= 0xFF50 && addr <= 0xFF53)
        wd_write_reg((uint16_t)(addr - 0xFF50), val);
    else if (coco_dragon && (addr == 0xFF48 || addr == 0xFF49))
        dragon_dskreg = val;
    else if (!coco_dragon && addr >= 0xFF40 && addr <= 0xFF47)
        coco_dskreg = val;
    else if (!coco_dragon && addr >= 0xFF48 && addr <= 0xFF4B)
        wd_write_reg((uint16_t)(addr - 0xFF48), val);
    else if (coco3_on() && addr >= 0xFF90 && addr <= 0xFFBF)
        gime_write(addr, val);
    else if (addr >= 0xFFC0 && addr <= 0xFFDF) sam_write(addr, val);
}

/* Color BASIC and Dragon BASIC read SHIFT with the unshifted key.
 * Host and glass already deliver the shifted character. */
static unsigned char coco_shift_base(unsigned char ch)
{
    switch (ch) {
    case '!': return '1';
    case '"': return '2';
    case '#': return '3';
    case '$': return '4';
    case '%': return '5';
    case '&': return '6';
    case '\'': return '7';
    case '(': return '8';
    case ')': return '9';
    case '*': return ':';
    case '+': return ';';
    case '<': return ',';
    case '=': return '-';
    case '>': return '.';
    case '?': return '/';
    default: return 0;
    }
}

static void coco_press(unsigned char ch)
{
    const char (*map)[8] = coco_dragon ? dragon_keys : coco_keys;
    unsigned char base;
    int r, c;
    memset(coco_hold, 0, sizeof coco_hold);
    coco_shift = 0;
    /* Caps Lock, or a host NUL, is CoCo SHIFT-0, the lowercase toggle. */
    if (ch == 0) {
        coco_shift = 1;
        ch = '0';
    } else if (ch >= 'a' && ch <= 'z') {
        /* CoCo 2 and CoCo 3 type lowercase with SHIFT and the letter. */
        if (coco_model >= 2) coco_shift = 1;
        ch = (unsigned char)(ch - 32);
    }
    if (ch == '\n') ch = '\r';
    if (ch == 0x7F) ch = 0x08;
    base = coco_shift_base(ch);
    if (base) {
        ch = base;
        coco_shift = 1;
    }
    for (r = 0; r < 7; r++) {
        for (c = 0; c < 8; c++) {
            if ((unsigned char)map[r][c] == ch) {
                coco_hold[c] |= (uint8_t)(1 << r);
                return;
            }
        }
    }
}

static void coco_keyboard_poll(void)
{
    int n;
    int gch;
    uint64_t now = wall_ns();
    if (coco_key_until) {
        if (now < coco_key_until) return;
        coco_key_until = 0;
        memset(coco_hold, 0, sizeof coco_hold);
        coco_shift = 0;
    }
    if (glass_on) {
        gch = glass_key();
        if (gch < 0) return;
        coco_press((unsigned char)gch);
        coco_key_until = now + ((gch == 0x03) ? BREAK_HOLD_NS : KEY_HOLD_NS);
        return;
    }
    n = acia_host_read();
    if (n < 0) return;
    coco_press((unsigned char)n);
    coco_key_until = now + ((n == 0x03) ? BREAK_HOLD_NS : KEY_HOLD_NS);
}

static void gime_irq_update(void)
{
    int irq = 0, firq = 0;
    if (coco3_on()) {
        if ((gime_init0 & 0x20) && (gime_irqpend & gime_irqen)) irq = 1;
        if ((gime_init0 & 0x10) && (gime_firqpend & gime_firqen)) firq = 1;
    }
    cpu_set_irq(pia_irq(&pia0) || pia_irqa(&pia1) || irq);
    cpu_set_firq(pia_irqb(&pia1) || firq);
}

static void coco_irq_update(void)
{
    /* PIA0 and PIA1 side A raise IRQ. Cartridge CART / PIA1 CB1 is FIRQ. */
    gime_irq_update();
}

static void fs_tick(pia6821_t *p)
{
    if (cpu.total_cycles < fs_cycle) return;
    fs_cycle = cpu.total_cycles + 14916;
    fs_level ^= 1;
    pia_cb1(p, fs_level);
}

static int load_rom_buf(const char *path, uint8_t *buf, int cap)
{
    FILE *f = fopen(path, "rb");
    int n;
    if (!f) return -1;
    n = (int)fread(buf, 1, (size_t)cap, f);
    fclose(f);
    return n;
}

static int flp_offset(int track, int sector)
{
    if (track < 0 || sector < 1 || sector > flp_spt) return -1;
    if (track >= flp_tracks) return -1;
    return (track * flp_spt + (sector - 1)) * 256;
}

static void flp_flush_sector(int track, int sector, const uint8_t *buf)
{
    int off = flp_offset(track, sector);
    if (off < 0) return;
    memcpy(flp_img + off, buf, 256);
    if (flp_fp) {
        if (fseek(flp_fp, off, SEEK_SET) == 0)
            fwrite(buf, 1, 256, flp_fp);
        fflush(flp_fp);
    }
}

static int flp_load_sector(int track, int sector, uint8_t *buf)
{
    int off = flp_offset(track, sector);
    if (off < 0) return -1;
    memcpy(buf, flp_img + off, 256);
    return 0;
}

static int flp_motor_on(void)
{
    if (coco_dragon) return (dragon_dskreg & 0x04) ? 1 : 0;
    return (coco_dskreg & 0x08) ? 1 : 0;
}

static int flp_nmi_on(void)
{
    if (coco_dragon) return (dragon_dskreg & 0x20) ? 1 : 0;
    return (coco_dskreg & 0x80) ? 1 : 0;
}

static void wd_cart_drq(void)
{
    /* CART / PIA1 CB1. Pulse both edges so either CRB polarity latches. */
    pia_cb1(&pia1, 0);
    pia_cb1(&pia1, 1);
    coco_irq_update();
}

static void wd_pulse_drq(void)
{
    wd_drq = 1;
    if (coco_dragon) {
        /* DragonDOS clears PIA1 after a data write, then SYNCs.
         * Raise CART after that clear so the next DRQ edge is seen. */
        wd_drq_delay = 48;
        pia_cb1(&pia1, 0);
        coco_irq_update();
    }
}

static void wd_tick_drq(void)
{
    if (wd_drq_delay <= 0) return;
    if (--wd_drq_delay == 0 && wd_drq) wd_cart_drq();
}

static void wd_raise_intrq(void)
{
    wd_intrq = 1;
    wd_busy = 0;
    wd_drq = 0;
    wd_drq_delay = 0;
    wd_read = wd_write = wd_fmt = 0;
    if (!flp_nmi_on()) return;
    /* Disk BASIC and DragonDOS store the last sector byte after the
     * data-register read. Delay NMI so that store finishes first. */
    wd_nmi_delay = coco_dragon ? 8 : 4;
}

static void wd_tick_nmi(void)
{
    wd_tick_drq();
    if (wd_wcount > 0 && wd_busy && wd_cmd < 0x80) {
        if (--wd_wcount == 0) wd_complete_type1();
    }
    if (wd_nmi_delay <= 0) return;
    if (--wd_nmi_delay == 0) {
        cpu_assert_nmi();
        if (!coco_dragon) coco_dskreg &= (uint8_t)~0x80;
    }
}

static void wd_idle_type1(void)
{
    wd_busy = 0;
    wd_drq = 0;
    wd_read = wd_write = wd_fmt = 0;
    wd_stat = 0x20; /* head loaded */
    if (wd_track == 0) wd_stat |= 0x04;
    if (!flp_bytes || !flp_motor_on()) wd_stat |= 0x80;
}

static void wd_complete_type1(void)
{
    wd_idle_type1();
    wd_raise_intrq();
    wd_stat &= (uint8_t)~0x01;
}

static void wd_start_read(void)
{
    if (!flp_bytes || !flp_motor_on() || flp_load_sector(wd_track, wd_sector, wd_buf)) {
        wd_stat = 0x10; /* record not found */
        if (!flp_bytes || !flp_motor_on()) wd_stat |= 0x80;
        wd_raise_intrq();
        return;
    }
    wd_idx = 0;
    wd_busy = 1;
    wd_read = 1;
    wd_write = 0;
    wd_data = wd_buf[0];
    wd_stat = 0x03;
    wd_pulse_drq();
}

static void wd_start_write(void)
{
    if (!flp_bytes || !flp_motor_on() || flp_offset(wd_track, wd_sector) < 0) {
        wd_stat = 0x10;
        if (!flp_bytes || !flp_motor_on()) wd_stat |= 0x80;
        wd_raise_intrq();
        return;
    }
    memset(wd_buf, 0, sizeof wd_buf);
    wd_idx = 0;
    wd_busy = 1;
    wd_write = 1;
    wd_read = 0;
    wd_stat = 0x03;
    wd_pulse_drq();
}

static void wd_format_track(void)
{
    int s;
    uint8_t blank[256];
    memset(blank, 0xFF, sizeof blank);
    for (s = 1; s <= flp_spt; s++) flp_flush_sector(wd_track, s, blank);
}

static void wd_command(uint8_t cmd)
{
    wd_cmd = cmd;
    wd_intrq = 0;
    wd_fmt = 0;
    if ((cmd & 0xF0) == 0xD0) {
        wd_idle_type1();
        if (cmd & 0x08) wd_raise_intrq();
        return;
    }
    if (!flp_bytes && (cmd & 0x80)) {
        wd_stat = 0x80;
        wd_raise_intrq();
        return;
    }
    if (cmd < 0x80) {
        wd_busy = 1;
        wd_drq = 0;
        wd_stat = 0x01;
        if ((cmd & 0xF0) == 0x00) wd_track = 0;
        else if ((cmd & 0xF0) == 0x10) wd_track = wd_data;
        else if ((cmd & 0xE0) == 0x20) {
            /* step keeps the last direction; treat as step-in */
            if (wd_track < flp_tracks - 1) wd_track++;
        } else if ((cmd & 0xE0) == 0x40) {
            if (wd_track < flp_tracks - 1) wd_track++;
        } else if ((cmd & 0xE0) == 0x60) {
            if (wd_track > 0) wd_track--;
        }
        /* DragonDOS waits for restore/seek inside an NMI loop.
         * Completing during the command write unwinds the wrong stack. */
        if (coco_dragon) {
            wd_wcount = 400;
            return;
        }
        wd_complete_type1();
        return;
    }
    if ((cmd & 0xE0) == 0x80) {
        wd_start_read();
        return;
    }
    if ((cmd & 0xE0) == 0xA0) {
        wd_start_write();
        return;
    }
    if ((cmd & 0xF0) == 0xC0) {
        /* Read address: track, side, sector, length=1 (256), CRC, CRC. */
        wd_buf[0] = wd_track;
        wd_buf[1] = 0;
        wd_buf[2] = wd_sector ? wd_sector : 1;
        wd_buf[3] = 1;
        wd_buf[4] = 0;
        wd_buf[5] = 0;
        wd_idx = 0;
        wd_busy = 1;
        wd_read = 1;
        wd_data = wd_buf[0];
        wd_stat = 0x03;
        wd_pulse_drq();
        return;
    }
    if ((cmd & 0xF0) == 0xF0) {
        wd_format_track();
        wd_fmt = 1;
        wd_fmt_n = 0;
        wd_busy = 1;
        wd_stat = 0x03;
        wd_pulse_drq();
        return;
    }
    wd_complete_type1();
}

static uint8_t wd_read_reg(uint16_t off)
{
    uint8_t v;
    off &= 3;
    if (off == 0) {
        v = wd_stat;
        if (wd_busy) v |= 0x01;
        if (wd_drq) v |= 0x02;
        if (!flp_bytes || !flp_motor_on()) v |= 0x80;
        wd_intrq = 0;
        return v;
    }
    if (off == 1) return wd_track;
    if (off == 2) return wd_sector;
    if (wd_read && wd_drq) {
        int last = ((wd_cmd & 0xF0) == 0xC0) ? 6 : 256;
        v = wd_buf[wd_idx++];
        if (wd_idx >= last) {
            wd_stat = 0;
            wd_raise_intrq();
        } else {
            wd_data = wd_buf[wd_idx];
            wd_pulse_drq();
        }
        return v;
    }
    return wd_data;
}

static void wd_write_reg(uint16_t off, uint8_t val)
{
    off &= 3;
    if (off == 0) {
        wd_command(val);
        return;
    }
    if (off == 1) {
        wd_track = val;
        return;
    }
    if (off == 2) {
        wd_sector = val;
        return;
    }
    wd_data = val;
    if (wd_fmt && wd_busy) {
        wd_fmt_n++;
        if (wd_fmt_n >= 64) {
            wd_stat = 0;
            wd_raise_intrq();
        } else {
            wd_pulse_drq();
        }
        return;
    }
    if (wd_write && wd_drq) {
        wd_buf[wd_idx++] = val;
        if (wd_idx >= 256) {
            flp_flush_sector(wd_track, wd_sector, wd_buf);
            wd_stat = 0;
            wd_raise_intrq();
        } else {
            wd_pulse_drq();
        }
    }
}

static void wd_reset(void)
{
    wd_track = 0;
    wd_sector = 1;
    wd_data = 0;
    wd_cmd = 0;
    wd_idx = 0;
    wd_busy = 0;
    wd_drq = 0;
    wd_intrq = 0;
    wd_read = wd_write = wd_fmt = wd_fmt_n = 0;
    wd_nmi_delay = 0;
    wd_drq_delay = 0;
    wd_wcount = 0;
    coco_dskreg = 0;
    dragon_dskreg = 0;
    wd_idle_type1();
    cpu_set_halt_line(0);
}

static int open_floppy(const char *path)
{
    long sz;
    flp_fp = fopen(path, "r+b");
    if (!flp_fp) flp_fp = fopen(path, "rb");
    if (!flp_fp) return -1;
    if (fseek(flp_fp, 0, SEEK_END)) return -1;
    sz = ftell(flp_fp);
    if (sz < 18 * 256 || sz > (long)sizeof flp_img || (sz % 256) != 0) return -1;
    if (fseek(flp_fp, 0, SEEK_SET)) return -1;
    memset(flp_img, 0xFF, sizeof flp_img);
    if (fread(flp_img, 1, (size_t)sz, flp_fp) != (size_t)sz) return -1;
    flp_bytes = (int)sz;
    flp_spt = 18;
    flp_tracks = flp_bytes / (flp_spt * 256);
    snprintf(flp_path, sizeof flp_path, "%s", path);
    return 0;
}

static void dragon_format_blank(uint8_t *img)
{
    int lsn;
    uint8_t *bam, *dir;
    memset(img, 0xE5, 184320);
    /* Track 20 sectors 1-2: free-sector bitmap, set bit = free.
     * Bytes 0-179 cover LSNs 0-719. Unused BAM bytes stay zero. */
    bam = img + (20 * 18) * 256;
    memset(bam, 0, 512);
    memset(bam, 0xFF, 90);
    for (lsn = 16 * 18; lsn < 17 * 18; lsn++)
        bam[lsn / 8] &= (uint8_t)~(1u << (lsn % 8));
    for (lsn = 20 * 18; lsn < 21 * 18; lsn++)
        bam[lsn / 8] &= (uint8_t)~(1u << (lsn % 8));
    bam[0xFC] = 40;
    bam[0xFD] = 18;
    bam[0xFE] = (uint8_t)~40;
    bam[0xFF] = (uint8_t)~18;
    dir = img + (20 * 18 + 2) * 256;
    memset(dir, 0, 16 * 256);
    /* Deleted + end-of-directory + continuation: reusable empty slots. */
    for (lsn = 0; lsn < 16 * 10; lsn++)
        dir[lsn * 25] = 0x89;
    /* Track 16 holds the backup directory copy. */
    memcpy(img + (16 * 18) * 256, img + (20 * 18) * 256, 18 * 256);
}

static int copy_file(const char *src, const char *dst)
{
    FILE *in = fopen(src, "rb");
    FILE *out = in ? fopen(dst, "wb") : NULL;
    char buf[4096];
    size_t n;
    if (!in || !out) {
        if (in) fclose(in);
        if (out) fclose(out);
        return -1;
    }
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            fclose(in);
            fclose(out);
            return -1;
        }
    }
    fclose(in);
    fclose(out);
    return 0;
}

static int setup_floppy(const char *disk, int dragon)
{
    char def[512], tmp[512];
    const char *path = disk;
    flp_bytes = 0;
    flp_fp = NULL;
    flp_path[0] = 0;
    flp_spt = 18;
    flp_tracks = dragon ? 40 : 35;
    wd_reset();
    if (!path || !*path) {
        if (dragon) {
            snprintf(def, sizeof def, "%s/dragon/disk/blank.dsk", romdir_buf);
            if (access(def, R_OK) == 0) path = def;
        } else {
            snprintf(def, sizeof def, "%s/coco/disk/158K-RS.DSK", romdir_buf);
            if (access(def, R_OK) == 0) path = def;
            else {
                snprintf(def, sizeof def, "%s/coco/disk/158k-rs.dsk", romdir_buf);
                if (access(def, R_OK) == 0) path = def;
            }
        }
        if (!path || !*path) {
            /* No cached image: mount a private blank so SAVE still works. */
            snprintf(tmp, sizeof tmp, "/tmp/mimic-%s-%d.dsk",
                     dragon ? "dragon" : "coco", (int)getpid());
            if (dragon) {
                FILE *f = fopen(tmp, "wb");
                if (!f) return 0;
                dragon_format_blank(flp_img);
                fwrite(flp_img, 1, 184320, f);
                fclose(f);
            } else {
                FILE *f = fopen(tmp, "wb");
                if (!f) return 0;
                memset(flp_img, 0xFF, 161280);
                fwrite(flp_img, 1, 161280, f);
                fclose(f);
            }
            path = tmp;
        } else {
            snprintf(tmp, sizeof tmp, "/tmp/mimic-%s-%d.dsk",
                     dragon ? "dragon" : "coco", (int)getpid());
            if (copy_file(path, tmp)) {
                fprintf(stderr, "mimicVM: cannot copy disk %s\n", path);
                return -1;
            }
            path = tmp;
        }
    }
    if (open_floppy(path)) {
        fprintf(stderr, "mimicVM: disk image missing or bad: %s\n", path);
        return -1;
    }
    return 0;
}

static int load_dragon_dos(void)
{
    static const char *names[] = {
        "ddos42.rom", "ddos40.rom", "ddos12a.rom", "ddos11c.rom", "ddos10.rom"
    };
    char path[512];
    int i;
    dragon_dos = 0;
    memset(dragon_dosrom, 0xFF, sizeof dragon_dosrom);
    for (i = 0; i < 5; i++) {
        snprintf(path, sizeof path, "%s/dragon/%s", romdir_buf, names[i]);
        if (load_rom_buf(path, dragon_dosrom, 0x2000) == 0x2000) {
            dragon_dos = 1;
            return 0;
        }
    }
    return 0;
}

static int load_coco_bas(char *path, size_t cap, int model)
{
    static const char *coco1[] = { "bas12.rom", "bas11.rom", "bas10.rom" };
    static const char *coco2[] = { "bas14.rom", "bas13.rom", "bas12.rom" };
    const char **names = (model == 1) ? coco1 : coco2;
    int n = 3, i;
    for (i = 0; i < n; i++) {
        snprintf(path, cap, "%s/coco/%s", romdir_buf, names[i]);
        if (access(path, R_OK) == 0) return load_at(path, 0xA000);
    }
    fprintf(stderr, "mimicVM: missing Color BASIC ROM for CoCo %d\n", model);
    return -1;
}

static int load_coco_ext(char *path, size_t cap, int model)
{
    static const char *coco1[] = { "extbas10.rom", "extbas11.rom" };
    static const char *coco2[] = { "extbas11.rom", "extbas10.rom" };
    const char **names = (model == 1) ? coco1 : coco2;
    int i;
    for (i = 0; i < 2; i++) {
        snprintf(path, cap, "%s/coco/%s", romdir_buf, names[i]);
        if (access(path, R_OK) == 0) return load_at(path, 0x8000);
    }
    fprintf(stderr, "mimicVM: missing Extended BASIC ROM for CoCo %d\n", model);
    return -1;
}

static void load_coco_disk(char *path, size_t cap, int model)
{
    static const char *coco1[] = { "disk10.rom", "disk11.rom" };
    static const char *coco2[] = { "disk11.rom", "disk10.rom" };
    const char **names = (model == 1) ? coco1 : coco2;
    int i;
    for (i = 0; i < 2; i++) {
        snprintf(path, cap, "%s/coco/%s", romdir_buf, names[i]);
        if (access(path, R_OK) == 0) {
            load_at(path, 0xC000);
            return;
        }
    }
}

static int setup_coco(int dragon, int model, const char *disk)
{
    char path[512];
    memset(memory, 0, 65536);
    memset(coco_rom, 0xFF, sizeof coco_rom);
    memset(coco_ramhi, 0, sizeof coco_ramhi);
    coco_dragon = dragon;
    coco_model = dragon ? 0 : model;
    coco_allram = 0;
    coco_t1 = 0;
    coco3_rom_mode = 1;
    dragon_alt = 0;
    dragon_dos = 0;
    dragon_acia_cmd = 0;
    dragon_acia_ctl = 0;
    sam = 0;
    if (dragon) {
        snprintf(path, sizeof path, "%s/dragon/d64rom1.rom", romdir_buf);
        if (load_rom_buf(path, dragon_rom1, 0x4000) != 0x4000) {
            fprintf(stderr, "mimicVM: missing %s\n", path);
            return -1;
        }
        snprintf(path, sizeof path, "%s/dragon/d64rom2.rom", romdir_buf);
        if (load_rom_buf(path, dragon_rom2, 0x4000) != 0x4000) {
            fprintf(stderr, "mimicVM: missing %s\n", path);
            return -1;
        }
        memcpy(coco_rom, dragon_rom1, 0x4000);
        memcpy(memory + 0x8000, dragon_rom1, 0x4000);
        memcpy(memory + 0xFFF0, memory + 0xBFF0, 16);
        memcpy(coco_rom + 0x7FF0, memory + 0xFFF0, 16);
        load_dragon_dos();
        if (dragon_dos) memcpy(memory + 0xC000, dragon_dosrom, 0x2000);
        snprintf(path, sizeof path, "%s/vdg/mc6847_charset.bin", romdir_buf);
        if (vdg_load_font(path, VDG_FONT_6847) < 0) {
            fprintf(stderr, "mimicVM: missing %s\n", path);
            return -1;
        }
    } else {
        if (load_coco_ext(path, sizeof path, model) < 0) return -1;
        if (load_coco_bas(path, sizeof path, model) < 0) return -1;
        load_coco_disk(path, sizeof path, model);
        memcpy(memory + 0xFFF0, memory + 0xBFF0, 16);
        memcpy(coco_rom, memory + 0x8000, 0x8000);
        if (model == 2) {
            snprintf(path, sizeof path, "%s/vdg/mc6847t1_charset_needredump.bin", romdir_buf);
            if (vdg_load_font(path, VDG_FONT_6847T1) < 0) {
                snprintf(path, sizeof path, "%s/vdg/mc6847_charset.bin", romdir_buf);
                if (vdg_load_font(path, VDG_FONT_6847) < 0) {
                    fprintf(stderr, "mimicVM: missing MC6847 character ROM\n");
                    return -1;
                }
            } else {
                coco_t1 = 1;
            }
        } else {
            snprintf(path, sizeof path, "%s/vdg/mc6847_charset.bin", romdir_buf);
            if (vdg_load_font(path, VDG_FONT_6847) < 0) {
                fprintf(stderr, "mimicVM: missing %s\n", path);
                return -1;
            }
        }
    }
    cpu_lock_rom(0xFFF0, 0xFFFF);
    cpu_set_sync_wait(1);
    pia_reset(&pia0, 0xFF, 0xFF);
    pia_reset(&pia1, 0xFF, 0xFF);
    memset(coco_hold, 0, sizeof coco_hold);
    coco_shift = 0;
    sam_f = 2;
    sam = (uint16_t)(2 << 3);
    fs_cycle = 0;
    fs_level = 1;
    host_clock_init();
    pia_cb1(&pia0, 1);
    glass_on = 0;
    glass_set_size(32, 16);
    glass_set_vdg(1);
    glass_set_vdg_geom(VDG_W, VDG_H, 8, 12);
    if (glass_want() && glass_open(dragon ? "Dragon" : (model == 1 ? "CoCo1" : "CoCo2")) == 0)
        glass_on = 1;
    cpu_register_device_span(0x8000, 0x7F00, coco_hi_read, coco_hi_write);
    cpu_register_device_span(0xFF00, 0x00F0, coco_io_read, coco_io_write);
    if (setup_floppy(disk, dragon)) return -1;
    return 0;
}

static void coco3_reset_gime(void)
{
    int i;
    gime_init0 = 0;
    gime_init1 = 0;
    gime_irqen = gime_firqen = 0;
    gime_irqpend = gime_firqpend = 0;
    gime_tmsb = gime_tlsb = 0;
    gime_timer = 0;
    gime_timer_cycle = 0;
    gime_vmode = 0;
    gime_vres = 0;
    gime_border = 0;
    gime_vsc = 0;
    gime_ymsb = 0;
    gime_ylsb = 0;
    gime_horz = 0;
    gime_vbord_cycle = 0;
    coco3_rom_mode = 1;
    coco_allram = 0;
    for (i = 0; i < 8; i++) {
        gime_mmu[i] = (uint8_t)(0x38 + i);
        gime_mmu[8 + i] = (uint8_t)(0x38 + i);
    }
    memset(gime_pal, 0, sizeof gime_pal);
    gime_pal[0] = 0x12; /* green */
    gime_pal[1] = 0x36;
    gime_pal[8] = 0x00;
    gime_pal[9] = 0x12;
}

static int setup_coco3(const char *disk)
{
    char path[512];
    memset(memory, 0, 65536);
    memset(coco3_ram, 0, sizeof coco3_ram);
    memset(coco3_rom, 0xFF, sizeof coco3_rom);
    memset(coco3_cart, 0xFF, sizeof coco3_cart);
    coco3_cart_ok = 0;
    coco_dragon = 0;
    coco_model = 3;
    coco_t1 = 1;
    sam = 0;
    snprintf(path, sizeof path, "%s/coco/coco3.rom", romdir_buf);
    if (load_rom_buf(path, coco3_rom, 0x8000) != 0x8000) {
        fprintf(stderr, "mimicVM: missing %s\n", path);
        return -1;
    }
    /* Super Extended BASIC lives in the 32K CoCo 3 ROM. Disk BASIC 2.1 is the cart. */
    memcpy(coco3_ram + 0x78000, coco3_rom, 0x8000);
    snprintf(path, sizeof path, "%s/coco/DISK21.ROM", romdir_buf);
    if (access(path, R_OK) != 0)
        snprintf(path, sizeof path, "%s/coco/disk21.rom", romdir_buf);
    if (access(path, R_OK) == 0) {
        int n = load_rom_buf(path, coco3_cart, 0x4000);
        if (n > 0) coco3_cart_ok = 1;
    }
    coco3_reset_gime();
    coco3_apply_map();
    snprintf(path, sizeof path, "%s/vdg/mc6847t1_charset_needredump.bin", romdir_buf);
    if (vdg_load_font(path, VDG_FONT_6847T1) < 0) {
        snprintf(path, sizeof path, "%s/vdg/mc6847_charset.bin", romdir_buf);
        if (vdg_load_font(path, VDG_FONT_6847) < 0) {
            fprintf(stderr, "mimicVM: missing MC6847 character ROM\n");
            return -1;
        }
        coco_t1 = 0;
    }
    cpu_lock_rom(0xFFF0, 0xFFFF);
    cpu_set_sync_wait(1);
    pia_reset(&pia0, 0xFF, 0xFF);
    pia_reset(&pia1, 0xFF, 0xFF);
    memset(coco_hold, 0, sizeof coco_hold);
    coco_shift = 0;
    sam_f = 2;
    sam = (uint16_t)(2 << 3);
    fs_cycle = 0;
    fs_level = 1;
    host_clock_init();
    pia_cb1(&pia0, 1);
    glass_on = 0;
    glass_set_size(32, 16);
    glass_set_vdg(1);
    glass_set_vdg_geom(VDG_W, VDG_H, 8, 12);
    if (glass_want() && glass_open("CoCo3") == 0)
        glass_on = 1;
    cpu_register_device_span(0x0000, 0xFF00, coco3_mem_read, coco3_mem_write);
    cpu_register_device_span(0xFF00, 0x00F0, coco_io_read, coco_io_write);
    if (setup_floppy(disk, 0)) return -1;
    return 0;
}

static uint8_t apf_vram_read(uint16_t off) { return memory[off & 0x03FF]; }
static void apf_vram_write(uint16_t off, uint8_t val) { memory[off & 0x03FF] = val; }

/* Right-hand pad, active low. BIOS menu keys 1 and 2 are pad keys.
 * Row select is PIA0 PB0-3, active low, matching the M1000 scan. */
static uint8_t apf_pad_read(void)
{
    uint8_t data = 0xFF;
    int i;
    for (i = 3; i >= 0; i--) {
        if (!(apf_pad & (1 << i))) data &= apf_joy[i];
    }
    return data;
}

static void apf_pad_press(unsigned char ch)
{
    memset(apf_joy, 0xFF, sizeof apf_joy);
    switch (ch) {
    case '1': apf_joy[0] &= (uint8_t)~0x01; break;
    case '0': apf_joy[0] &= (uint8_t)~0x02; break;
    case '4': apf_joy[0] &= (uint8_t)~0x04; break;
    case '7': apf_joy[0] &= (uint8_t)~0x08; break;
    case '3': apf_joy[2] &= (uint8_t)~0x01; break;
    case '6': apf_joy[2] &= (uint8_t)~0x04; break;
    case '9': apf_joy[2] &= (uint8_t)~0x08; break;
    case '2': apf_joy[3] &= (uint8_t)~0x01; break;
    case '\r': apf_joy[3] &= (uint8_t)~0x02; break;
    case '5': apf_joy[3] &= (uint8_t)~0x04; break;
    case '8': apf_joy[3] &= (uint8_t)~0x08; break;
    default: break;
    }
}

static uint8_t apf_pia0_read(uint16_t off)
{
    if ((off & 3) == 0 && (pia0.cra & 0x04)) {
        pia0.pa_in = apf_pad_read();
        return pia_read(&pia0, off);
    }
    return pia_read(&pia0, off);
}

static void apf_pia0_write(uint16_t off, uint8_t val)
{
    pia_write(&pia0, off, val);
    if ((off & 3) == 2 && (pia0.crb & 0x04)) apf_pad = pia0.drb;
}

static uint8_t apf_pia1_read(uint16_t off)
{
    if ((off & 3) == 0 && (pia1.cra & 0x04)) {
        uint8_t keys = apf_keys[apf_line & 7];
        if (apf_shift && (apf_line & 7) == 6) keys &= (uint8_t)~0x01;
        pia1.pa_in = keys;
        return pia_read(&pia1, off);
    }
    if ((off & 3) == 2 && (pia1.crb & 0x04)) {
        pia1.pb_in = (uint8_t)(pia1.drb | 0x80);
        return pia_read(&pia1, off);
    }
    return pia_read(&pia1, off);
}

static void apf_pia1_write(uint16_t off, uint8_t val)
{
    pia_write(&pia1, off, val);
    if ((off & 3) == 2 && (pia1.crb & 0x04)) apf_line = (uint8_t)(pia1.drb & 7);
}

static uint8_t apf_pia0_span_read(uint16_t off) { return apf_pia0_read((uint16_t)(off & 3)); }
static void apf_pia0_span_write(uint16_t off, uint8_t val) { apf_pia0_write((uint16_t)(off & 3), val); }
static uint8_t apf_pia1_span_read(uint16_t off) { return apf_pia1_read((uint16_t)(off & 3)); }
static void apf_pia1_span_write(uint16_t off, uint8_t val) { apf_pia1_write((uint16_t)(off & 3), val); }

/* APF BASIC sees SHIFT as line 6 PA bit 0. The unshifted table entry is 0,
 * then the scan uses the shifted table at $82F4. */
static unsigned char apf_shift_base(unsigned char ch)
{
    switch (ch) {
    case '!': return '1';
    case '"': return '2';
    case '#': return '3';
    case '$': return '4';
    case '%': return '5';
    case '&': return '6';
    case '\'': return '7';
    case '(': return '8';
    case ')': return '9';
    case '^': return 'N';
    case ']': return 'M';
    case '<': return ',';
    case '[': return 'K';
    case '?': return '/';
    case '>': return '.';
    case '_': return 'O';
    case '\\': return 'L';
    case '@': return 'P';
    case '+': return ';';
    case '*': return ':';
    case '=': return '-';
    default: return 0;
    }
}

static void apf_press(unsigned char ch)
{
    unsigned char base;
    int r, c;
    memset(apf_keys, 0xFF, sizeof apf_keys);
    apf_shift = 0;
    if (ch >= 'a' && ch <= 'z') ch = (unsigned char)(ch - 32);
    if (ch == '\n') ch = '\r';
    if (ch == 0x7F) ch = 0x08;
    apf_pad_press(ch);
    base = apf_shift_base(ch);
    if (base) {
        ch = base;
        apf_shift = 1;
        apf_keys[6] &= (uint8_t)~0x01;
    }
    for (r = 0; r < 7; r++) {
        for (c = 0; c < 8; c++) {
            if ((unsigned char)apf_map[r][c] == ch) {
                apf_keys[r] &= (uint8_t)~(1 << c);
                return;
            }
        }
    }
}

static void apf_keyboard_poll(void)
{
    int n;
    int gch;
    uint64_t now = wall_ns();
    if (apf_key_until) {
        if (now < apf_key_until) return;
        apf_key_until = 0;
        memset(apf_keys, 0xFF, sizeof apf_keys);
        memset(apf_joy, 0xFF, sizeof apf_joy);
        apf_shift = 0;
    }
    if (glass_on) {
        gch = glass_key();
        if (gch < 0) return;
        apf_press((unsigned char)gch);
        apf_key_until = now + APF_HOLD_NS;
        return;
    }
    n = acia_host_read();
    if (n < 0) return;
    apf_press((unsigned char)n);
    apf_key_until = now + APF_HOLD_NS;
}

static int apd_tracks(void)
{
    if (apd_bytes < 8 * 256) return 0;
    return apd_bytes / (8 * 256);
}

static int apd_offset(int track, int sector)
{
    if (track < 0 || sector < 1 || sector > 8) return -1;
    if (track >= apd_tracks()) return -1;
    return (track * 8 + (sector - 1)) * 256;
}

static void apd_flush_sector(int track, int sector, const uint8_t *buf)
{
    int off = apd_offset(track, sector);
    if (off < 0) return;
    memcpy(apd_img + off, buf, 256);
    if (apd_fp) {
        if (fseek(apd_fp, off, SEEK_SET) == 0)
            fwrite(buf, 1, 256, apd_fp);
        fflush(apd_fp);
    }
}

static int apd_load_sector(int track, int sector, uint8_t *buf)
{
    int off = apd_offset(track, sector);
    if (off < 0) return -1;
    memcpy(buf, apd_img + off, 256);
    return 0;
}

static void fdc_idle_type1(void)
{
    fdc_busy = 0;
    fdc_drq = 0;
    fdc_wrtrack = 0;
    fdc_stat = 0x20; /* head loaded */
    if (fdc_track == 0) fdc_stat |= 0x04;
    if (!apd_bytes) fdc_stat |= 0x80;
}

static void fdc_complete_type1(void)
{
    fdc_idle_type1();
}

static void fdc_start_read(void)
{
    if (apd_load_sector(fdc_track, fdc_sector, fdc_buf)) {
        fdc_busy = 0;
        fdc_drq = 0;
        fdc_stat = 0x10; /* record not found */
        if (!apd_bytes) fdc_stat |= 0x80;
        return;
    }
    fdc_idx = 0;
    fdc_busy = 1;
    fdc_drq = 1;
    fdc_data = fdc_buf[0];
    fdc_stat = 0x03; /* busy + DRQ */
}

static void fdc_start_write(void)
{
    if (apd_offset(fdc_track, fdc_sector) < 0) {
        fdc_busy = 0;
        fdc_drq = 0;
        fdc_stat = 0x10;
        if (!apd_bytes) fdc_stat |= 0x80;
        return;
    }
    memset(fdc_buf, 0, sizeof fdc_buf);
    fdc_idx = 0;
    fdc_busy = 1;
    fdc_drq = 1;
    fdc_stat = 0x03;
}

static void fdc_command(uint8_t cmd)
{
    fdc_cmd = cmd;
    fdc_wrtrack = 0;
    if ((cmd & 0xF0) == 0xD0) {
        fdc_complete_type1();
        return;
    }
    if (!apd_bytes && (cmd & 0x80)) {
        fdc_busy = 0;
        fdc_drq = 0;
        fdc_stat = 0x80;
        return;
    }
    if (cmd < 0x80) {
        fdc_busy = 1;
        fdc_drq = 0;
        fdc_stat = 0x01;
        if ((cmd & 0xF0) == 0x00) fdc_track = 0;
        else if ((cmd & 0xF0) == 0x10) fdc_track = (uint8_t)~fdc_data;
        else if ((cmd & 0xE0) == 0x40) {
            if (fdc_track < 39) fdc_track++;
        } else if ((cmd & 0xE0) == 0x60) {
            if (fdc_track > 0) fdc_track--;
        }
        /* Hold busy long enough for BASIC's post-command poll. */
        fdc_wcount = 40;
        return;
    }
    if ((cmd & 0xE0) == 0x80) {
        fdc_start_read();
        return;
    }
    if ((cmd & 0xE0) == 0xA0) {
        fdc_start_write();
        return;
    }
    if ((cmd & 0xF0) == 0xF0) {
        fdc_wrtrack = 1;
        fdc_wcount = 0;
        fdc_busy = 1;
        fdc_drq = 1;
        fdc_stat = 0x03;
        return;
    }
    fdc_complete_type1();
}

static void fdc_tick(void)
{
    if (fdc_busy && fdc_cmd < 0x80 && fdc_wcount > 0) {
        if (--fdc_wcount == 0) fdc_complete_type1();
    }
}

static uint8_t apf_serial_read(uint16_t off)
{
    (void)off;
    return 0;
}

static void apf_serial_write(uint16_t off, uint8_t val)
{
    (void)off;
    (void)val;
}

static uint8_t apf_fdc_read(uint16_t off)
{
    uint8_t v;
    off &= 3;
    if (off == 0) {
        v = fdc_stat;
        if (fdc_busy) v |= 0x01;
        if (fdc_drq) v |= 0x02;
        return (uint8_t)~v;
    }
    if (off == 1) return (uint8_t)~fdc_track;
    if (off == 2) return (uint8_t)~fdc_sector;
    if (fdc_busy && fdc_drq && (fdc_cmd & 0xE0) == 0x80) {
        v = fdc_buf[fdc_idx++];
        if (fdc_idx >= 256) {
            fdc_busy = 0;
            fdc_drq = 0;
            fdc_stat = 0;
        } else {
            fdc_data = fdc_buf[fdc_idx];
        }
        return v;
    }
    return fdc_data;
}

static void apf_fdc_write(uint16_t off, uint8_t val)
{
    off &= 3;
    if (off == 0) {
        fdc_command((uint8_t)~val);
        return;
    }
    if (off == 1) {
        fdc_track = (uint8_t)~val;
        return;
    }
    if (off == 2) {
        fdc_sector = (uint8_t)~val;
        return;
    }
    fdc_data = val;
    if (fdc_wrtrack && fdc_busy) {
        fdc_wcount++;
        if (fdc_wcount >= 3000) {
            int s;
            uint8_t blank[256];
            memset(blank, 0xE5, sizeof blank);
            for (s = 1; s <= 8; s++) apd_flush_sector(fdc_track, s, blank);
            fdc_wrtrack = 0;
            fdc_busy = 0;
            fdc_drq = 0;
            fdc_stat = 0;
        }
        return;
    }
    if (fdc_busy && fdc_drq && (fdc_cmd & 0xE0) == 0xA0) {
        fdc_buf[fdc_idx++] = val;
        if (fdc_idx >= 256) {
            apd_flush_sector(fdc_track, fdc_sector, fdc_buf);
            fdc_busy = 0;
            fdc_drq = 0;
            fdc_stat = 0;
        }
    }
}

static uint8_t apf_latch_read(uint16_t off)
{
    (void)off;
    return apf_latch;
}

static void apf_latch_write(uint16_t off, uint8_t val)
{
    (void)off;
    apf_latch = val;
}

static int open_apd(const char *path)
{
    long sz;
    apd_fp = fopen(path, "r+b");
    if (!apd_fp) apd_fp = fopen(path, "rb");
    if (!apd_fp) return -1;
    if (fseek(apd_fp, 0, SEEK_END)) return -1;
    sz = ftell(apd_fp);
    if (sz < 8 * 256 || sz > (long)sizeof apd_img || (sz % 256) != 0) return -1;
    if (fseek(apd_fp, 0, SEEK_SET)) return -1;
    memset(apd_img, 0, sizeof apd_img);
    if (fread(apd_img, 1, (size_t)sz, apd_fp) != (size_t)sz) return -1;
    apd_bytes = (int)sz;
    snprintf(apd_path, sizeof apd_path, "%s", path);
    return 0;
}

static int setup_apd(const char *disk)
{
    char def[512], tmp[512];
    const char *path = disk;
    FILE *in, *out;
    apd_bytes = 0;
    apd_fp = NULL;
    apd_path[0] = 0;
    fdc_track = 0;
    fdc_sector = 1;
    fdc_data = 0;
    fdc_cmd = 0;
    fdc_idx = 0;
    fdc_busy = 0;
    fdc_drq = 0;
    fdc_wrtrack = 0;
    fdc_wcount = 0;
    apf_latch = 0;
    fdc_idle_type1();
    if (!path || !*path) {
        snprintf(def, sizeof def, "%s/apf/disk/CHIP8-I.APD", romdir_buf);
        if (access(def, R_OK) == 0) path = def;
        else {
            snprintf(def, sizeof def, "%s/apf/disk/CHIP8-I.apd", romdir_buf);
            if (access(def, R_OK) == 0) path = def;
            else return 0;
        }
        /* Keep the cached sample intact: work on a private copy. */
        snprintf(tmp, sizeof tmp, "/tmp/mimic-apf-%d.apd", (int)getpid());
        in = fopen(path, "rb");
        out = in ? fopen(tmp, "wb") : NULL;
        if (!in || !out) {
            if (in) fclose(in);
            if (out) fclose(out);
            fprintf(stderr, "mimicVM: cannot copy APF disk %s\n", path);
            return -1;
        }
        {
            char buf[4096];
            size_t n;
            while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
                if (fwrite(buf, 1, n, out) != n) {
                    fclose(in);
                    fclose(out);
                    return -1;
                }
            }
        }
        fclose(in);
        fclose(out);
        path = tmp;
    }
    if (open_apd(path)) {
        fprintf(stderr, "mimicVM: APF disk image missing or bad: %s\n", path);
        return -1;
    }
    return 0;
}

static int load_apf_basic(void)
{
    char p80[512], p68[512], p78[512];
    snprintf(p80, sizeof p80, "%s/apf/ebasic/basic_80.bin", romdir_buf);
    snprintf(p68, sizeof p68, "%s/apf/ebasic/basic_68.bin", romdir_buf);
    snprintf(p78, sizeof p78, "%s/apf/ebasic/basic_78.bin", romdir_buf);
    if (access(p80, R_OK) == 0 && access(p68, R_OK) == 0 && access(p78, R_OK) == 0) {
        if (load_at(p80, 0x8000) < 0 || load_at(p68, 0x6800) < 0 || load_at(p78, 0x7800) < 0)
            return -1;
        return 0;
    }
    snprintf(p68, sizeof p68, "%s/apf/basic_68.rom", romdir_buf);
    if (load_at(p68, 0x6800) < 0) {
        snprintf(p68, sizeof p68, "%s/apf/basic_68.bin", romdir_buf);
        if (load_at(p68, 0x6800) < 0) {
            fprintf(stderr, "mimicVM: missing APF BASIC ROM basic_68\n");
            return -1;
        }
    }
    snprintf(p80, sizeof p80, "%s/apf/basic_80.rom", romdir_buf);
    if (load_at(p80, 0x8000) < 0) {
        snprintf(p80, sizeof p80, "%s/apf/basic_80.bin", romdir_buf);
        if (load_at(p80, 0x8000) < 0) {
            fprintf(stderr, "mimicVM: missing APF BASIC ROM basic_80\n");
            return -1;
        }
    }
    return 0;
}

static int load_mirror_bios(const char *path)
{
    int n = load_at(path, 0x4000);
    if (n < 0) return -1;
    memcpy(memory + 0x4800, memory + 0x4000, 0x0800);
    memcpy(memory + 0x5000, memory + 0x4000, 0x0800);
    memcpy(memory + 0x5800, memory + 0x4000, 0x0800);
    memcpy(memory + 0xE000, memory + 0x4000, 0x0800);
    memcpy(memory + 0xE800, memory + 0x4000, 0x0800);
    memcpy(memory + 0xF000, memory + 0x4000, 0x0800);
    memcpy(memory + 0xF800, memory + 0x4000, 0x0800);
    return n;
}

static int setup_apf(const char *disk)
{
    char path[512];
    memset(memory, 0, 65536);
    snprintf(path, sizeof path, "%s/apf/apf_4000.rom", romdir_buf);
    if (load_mirror_bios(path) < 0) {
        fprintf(stderr, "mimicVM: missing %s\n", path);
        return -1;
    }
    if (load_apf_basic()) return -1;
    if (setup_apd(disk)) return -1;
    cpu_lock_rom(0x4000, 0x5FFF);
    cpu_lock_rom(0x6800, 0x9FFF);
    /* 24K RAM: $A000-$FFF7. Keep the 6800 vectors in the BIOS page. */
    cpu_lock_rom(0xFFF8, 0xFFFF);
    snprintf(path, sizeof path, "%s/vdg/s68047_charset_needredump.bin", romdir_buf);
    if (vdg_load_font(path, VDG_FONT_S68047) < 0) {
        snprintf(path, sizeof path, "%s/vdg/mc6847_charset.bin", romdir_buf);
        if (vdg_load_font(path, VDG_FONT_6847) < 0) {
            fprintf(stderr, "mimicVM: missing S68047/MC6847 character ROM\n");
            return -1;
        }
    }
    cpu_set_sync_wait(1);
    pia_reset(&pia0, 0xFF, 0x00);
    pia_reset(&pia1, 0xFF, 0x00);
    memset(apf_keys, 0xFF, sizeof apf_keys);
    memset(apf_joy, 0xFF, sizeof apf_joy);
    apf_line = 0;
    apf_pad = 0;
    apf_shift = 0;
    fs_cycle = 0;
    fs_level = 1;
    host_clock_init();
    pia_cb1(&pia0, 1);
    glass_on = 0;
    glass_set_size(32, 16);
    glass_set_vdg(1);
    if (glass_want() && glass_open("APF") == 0) glass_on = 1;
    cpu_register_device_span(0x0000, 0x2000, apf_vram_read, apf_vram_write);
    cpu_register_device_span(0x2000, 0x2000, apf_pia0_span_read, apf_pia0_span_write);
    cpu_register_device_span(0x6000, 0x0400, apf_pia1_span_read, apf_pia1_span_write);
    cpu_register_device_span(0x6400, 0x0100, apf_serial_read, apf_serial_write);
    cpu_register_device_span(0x6500, 0x0004, apf_fdc_read, apf_fdc_write);
    cpu_register_device_span(0x6600, 0x0001, apf_latch_read, apf_latch_write);
    return 0;
}

void machine_set_boot_mdos(int on)
{
    boot_mdos = on ? 1 : 0;
    boot_i = 0;
    /* 6809 EXBUG09 takes CR then MDOS. 6800 EXBUG takes MAID and E800;G
     * as four-character commands with no CR. */
    boot_keys = (cpu.model == CPU_6800) ? "MAIDE800;G" : "\rMDOS\r";
}

int machine_config(int k, const char *romdir, const char *disk)
{
    kind = k;
    snprintf(romdir_buf, sizeof romdir_buf, "%s", rom_root(romdir));
    painted = 0;
    host_clock_init();
    if (k == MACH_EXORCISER) return setup_exorciser(disk);
    if (k == MACH_EXORTERM) return setup_exorterm();
    if (k == MACH_COCO || k == MACH_COCO3) return setup_coco3(disk);
    if (k == MACH_COCO1) return setup_coco(0, 1, disk);
    if (k == MACH_COCO2) return setup_coco(0, 2, disk);
    if (k == MACH_DRAGON) return setup_coco(1, 0, disk);
    if (k == MACH_APF) return setup_apf(disk);
    return 0;
}

int machine_kind(void) { return kind; }

uint16_t machine_acia_base(void)
{
    if (kind == MACH_EXORCISER) return 0xFCF4;
    if (kind == MACH_EXORTERM) return 0xEF00;
    return 0;
}

int machine_wants_console_acia(void)
{
    return kind == MACH_EXORCISER || kind == MACH_EXORTERM;
}

void machine_before_step(void)
{
    if (kind == MACH_EXORCISER) exor_jump(cpu.pc);
    if (coco_like()) {
        fs_tick(&pia0);
        if (coco3_on()) gime_tick();
        coco_irq_update();
        wd_tick_nmi();
        /* CoCo Disk BASIC holds the 6809 on HALT while DRQ is low. */
        if (!coco_dragon && (coco_dskreg & 0x80) && !wd_drq && wd_nmi_delay == 0)
            cpu_set_halt_line(1);
        else cpu_set_halt_line(0);
    } else if (kind == MACH_APF) {
        fs_tick(&pia0);
        fdc_tick();
        cpu_set_irq(pia_irq(&pia0));
    }
}

/* EXORterm 155 stores a Field Attribute Code when bit 7 is set.
 * $E8 is SET NON-DISPLAY. The CRT leaves that cell blank and hides
 * the rest of the line. Stripping bit 7 would show those cells as 'h'. */
static uint8_t exorterm_glyph(uint8_t code, int *non_display)
{
    if (code & 0x80) {
        *non_display = (code & 0x08) ? 1 : 0;
        return ' ';
    }
    if (*non_display) return ' ';
    code &= 0x7F;
    if (code < 0x20) return ' ';
    return code;
}

static int stdout_writable(void)
{
    struct pollfd pfd;
    if (!isatty(STDOUT_FILENO)) return 0;
    pfd.fd = STDOUT_FILENO;
    pfd.events = POLLOUT;
    pfd.revents = 0;
    /* A full PTY must not stall the CPU or a later ICE attach. */
    return poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLOUT);
}

static void paint_text(uint16_t base, int cols, int rows, int coco)
{
    int r, c, n = 0, off = 0;
    char buf[4096];
    if (!stdout_writable()) return;
    /* Raw keyboard mode clears ONLCR, so a bare LF does not return to
     * column 1. GIGI then draws the next row at the right edge. Home
     * each row and send CR LF. Clear reverse video left by SuperMon. */
    n += snprintf(buf + n, sizeof buf - (size_t)n, "\033[0m");
    if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
    for (r = 0; r < rows; r++) {
        int non_display = 0;
        if (n < (int)sizeof buf)
            n += snprintf(buf + n, sizeof buf - (size_t)n, "\033[%d;1H", r + 1);
        if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
        for (c = 0; c < cols; c++) {
            uint8_t ch = memory[(uint16_t)(base + r * cols + c)];
            if (coco) {
                uint8_t code = ch;
                if (code & 0x80) ch = (code & 0x0F) ? '#' : ' ';
                else {
                    ch = (uint8_t)(code & 0x3F);
                    if (ch < 0x20) ch = (uint8_t)(ch + 0x40);
                    if (coco_t1 && (coco_pia_b() & 0x10) && (code & 0x40) &&
                        (code & 0x3F) >= 1 && (code & 0x3F) <= 26)
                        ch = (uint8_t)('a' + (code & 0x3F) - 1);
                }
            } else if (kind == MACH_APF) {
                /* BIOS clears the text screen with $80. Bit 7 is the
                 * 6847 A/S line; an empty semigraphics cell is blank. */
                if (ch & 0x80) ch = (ch & 0x0F) ? '#' : ' ';
                else {
                    ch &= 0x3F;
                    if (ch < 0x20) ch = (uint8_t)(ch + 0x40);
                }
            } else if (kind == MACH_EXORTERM) {
                ch = exorterm_glyph(ch, &non_display);
            } else {
                ch &= 0x7F;
                if (ch < 0x20) ch = ' ';
            }
            if (n < (int)sizeof buf) buf[n++] = (char)ch;
        }
        if (n < (int)sizeof buf)
            n += snprintf(buf + n, sizeof buf - (size_t)n, "\033[K\r\n");
        if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
    }
    fflush(stdout);
    while (off < n) {
        ssize_t w = write(STDOUT_FILENO, buf + off, (size_t)(n - off));
        if (w < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (w == 0) break;
        off += (int)w;
    }
    painted++;
}

static void paint_exorterm_glass(void)
{
    uint8_t cells[GLASS_ROWS][GLASS_COLS];
    uint8_t invert[GLASS_ROWS][GLASS_COLS];
    int cx = -1, cy = -1;
    glass_decode_exorterm(memory + 0xE080, cells, invert);
    if (cursor_addr >= 0x80 && cursor_addr < 0x80 + GLASS_COLS * GLASS_ROWS) {
        int x = (int)cursor_addr - 0x80;
        cx = x % GLASS_COLS;
        cy = x / GLASS_COLS;
    }
    glass_present(cells, invert, cx, cy, invert_video);
    painted++;
}

void machine_paint(void)
{
    /* Visible EXORterm characters start at $E080. */
    if (kind == MACH_EXORTERM) {
        if (glass_on) paint_exorterm_glass();
        else paint_text(0xE080, 80, 24, 0);
    } else if (coco_like()) {
        if (coco3_on() && !coco3_compat()) {
            uint8_t cells[GLASS_ROWS][GLASS_COLS];
            uint8_t invert[GLASS_ROWS][GLASS_COLS];
            uint32_t rgb[GLASS_VDG_MAX_H * GLASS_VDG_MAX_W];
            int w, h, cw, ch, cols, rows;
            coco3_render(rgb, GLASS_VDG_MAX_W, &w, &h, &cw, &ch, &cols, &rows);
            if (!(gime_vmode & 0x80))
                coco3_decode_text(cells, invert, cols, rows);
            else {
                memset(cells, ' ', sizeof cells);
                memset(invert, 0, sizeof invert);
            }
            if (glass_on) {
                glass_set_size(cols, rows);
                glass_set_vdg_geom(w, h, cw, ch);
                glass_present_vdg(rgb, GLASS_VDG_MAX_W, cells, invert);
                painted++;
            } else if (!(gime_vmode & 0x80)) {
                int r, c, n = 0, off = 0;
                char buf[4096];
                if (stdout_writable()) {
                    n += snprintf(buf + n, sizeof buf - (size_t)n, "\033[0m");
                    for (r = 0; r < rows; r++) {
                        n += snprintf(buf + n, sizeof buf - (size_t)n, "\033[%d;1H", r + 1);
                        for (c = 0; c < cols && n < (int)sizeof buf; c++)
                            buf[n++] = (char)cells[r][c];
                        if (n < (int)sizeof buf)
                            n += snprintf(buf + n, sizeof buf - (size_t)n, "\033[K\r\n");
                    }
                    fflush(stdout);
                    while (off < n) {
                        ssize_t wr = write(STDOUT_FILENO, buf + off, (size_t)(n - off));
                        if (wr < 0) {
                            if (errno == EINTR) continue;
                            break;
                        }
                        if (wr == 0) break;
                        off += (int)wr;
                    }
                    painted++;
                }
            }
        } else if (glass_on) {
            uint8_t cells[GLASS_ROWS][GLASS_COLS];
            uint8_t invert[GLASS_ROWS][GLASS_COLS];
            uint32_t rgb[VDG_H * VDG_W];
            glass_set_size(32, 16);
            glass_set_vdg_geom(VDG_W, VDG_H, 8, 12);
            glass_decode_vdg(memory + coco_display_base(), 32, 16, cells, invert,
                             coco_t1 && (coco_pia_b() & 0x10));
            vdg_render(memory, coco_display_base(), coco_pia_b(), 0, coco_t1, rgb, VDG_W);
            glass_present_vdg(rgb, VDG_W, cells, invert);
            painted++;
        } else {
            paint_text(coco_display_base(), 32, 16, 1);
        }
    } else if (kind == MACH_APF) {
        if (glass_on) {
            uint8_t cells[GLASS_ROWS][GLASS_COLS];
            uint8_t invert[GLASS_ROWS][GLASS_COLS];
            uint32_t rgb[VDG_H * VDG_W];
            uint8_t pia_b = (pia0.crb & 0x04) ? (uint8_t)(pia0.drb & pia0.ddrb) : 0;
            glass_decode_apf(memory + 0x0200, 32, 16, cells, invert);
            vdg_render(memory, 0x0200, pia_b, 1, 0, rgb, VDG_W);
            glass_present_vdg(rgb, VDG_W, cells, invert);
            painted++;
        } else {
            paint_text(0x0200, 32, 16, 0);
        }
    }
}

int machine_quit_requested(void)
{
    return glass_close_requested();
}

void machine_idle(void)
{
    if (!glass_on) return;
    if (kind != MACH_EXORTERM && !coco_like() && kind != MACH_APF)
        return;
    if (due_ns(&host_ns, HOST_PERIOD_NS)) {
        glass_pump();
        if (glass_close_requested()) {
            glass_close();
            glass_on = 0;
            cpu.halted = true;
            return;
        }
    }
    if (due_ns(&paint_ns, PAINT_PERIOD_NS)) machine_paint();
}

void machine_done(void)
{
    cpu_set_halt_line(0);
    cpu_set_sync_wait(0);
    cpu_set_firq(0);
    if (flp_fp) {
        fclose(flp_fp);
        flp_fp = NULL;
    }
    if (apd_fp) {
        fclose(apd_fp);
        apd_fp = NULL;
    }
    if (glass_on) {
        glass_close();
        glass_on = 0;
    }
}

static void boot_mdos_poll(void)
{
    uint16_t wait;
    if (!boot_mdos || kind != MACH_EXORCISER || !boot_keys[boot_i]) return;
    /* Feed the next boot character only while EXBUG is polling ACIA
     * status with an empty receive register. That keeps a linked
     * EXORterm from losing the command, and it waits out the banner. */
    wait = (cpu.model == CPU_6800) ? 0xFA8B : 0xF0D2;
    if (cpu.pc != wait || !acia_rx_idle()) return;
    acia_rx_push((uint8_t)boot_keys[boot_i++]);
}

void machine_poll(void)
{
    acia_tx_ready();
    if (kind == MACH_NONE) {
        acia_poll_input();
        return;
    }
    boot_mdos_poll();
    if (kind == MACH_EXORTERM) {
        term_timer_tick();
        term_irq_update();
    } else if (coco_like()) {
        coco_scan_rows();
        coco_irq_update();
    } else if (kind == MACH_APF) {
        cpu_set_irq(pia_irq(&pia0));
    }
    /* clock_gettime every instruction would tax the host. 128 cycles
     * is a few microseconds at the paced rate. */
    if ((++host_div & 127) != 0) return;
    machine_pace();
    if (!due_ns(&host_ns, HOST_PERIOD_NS)) {
        if (kind != MACH_EXORCISER && due_ns(&paint_ns, PAINT_PERIOD_NS))
            machine_paint();
        return;
    }
    acia_poll_input();
    if (kind == MACH_EXORCISER) return;
    if (glass_on) {
        glass_pump();
        if (glass_close_requested()) {
            glass_close();
            glass_on = 0;
            cpu.halted = true;
            return;
        }
    }
    if (kind == MACH_EXORTERM) {
        if (kbd_holdoff == 0) term_keyboard_poll();
        term_irq_update();
    } else if (coco_like()) {
        coco_keyboard_poll();
        coco_scan_rows();
        coco_irq_update();
    } else if (kind == MACH_APF) {
        apf_keyboard_poll();
        cpu_set_irq(pia_irq(&pia0));
    }
    if (due_ns(&paint_ns, PAINT_PERIOD_NS)) machine_paint();
}

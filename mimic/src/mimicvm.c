/* mimicvm.c — mimicVM virtual machine.
 * One core per process by default: 6800, 6809, or 6309.
 * Default is a 6309 starting in 6809 emulation mode.
 * No debug.c. Shebang load-and-run does not call xc9 or mimic-cc09.
 *
 * Exit status: 0 clean halt or the byte written to $FF01,
 * 2 illegal opcode or unhandled vector, 1 usage or load error.
 * $FF00 writes one byte to stdout unless ICE owns stdio.
 */

#include "cpu.h"
#include "ice.h"
#include "loader.h"

#ifndef MV_TINY
#include "acia.h"
#include "pia.h"
#include "machine.h"
#include "votrax.h"
#include "oki.h"
#include "bsi.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>

#ifdef MV_TINY
#define trap_code (MV_STATE->trap_code_s)
#define ice_stdio (MV_STATE->ice_stdio_s)
#else
static int trap_code = -1;
static int ice_stdio = 0;
#endif

static void trap_write(uint16_t off, uint8_t val)
{
    if (off == 0) {
        unsigned char c;
        if (ice_stdio) return;
        c = val;
        if (write(1, &c, 1) < 0) return;
    } else if (off == 1) {
        trap_code = val & 0x7F;
        cpu.halted = true;
        cpu.stop_code = 0;
    }
}

static uint8_t trap_read(uint16_t off)
{
    (void)off;
    return 0xFF;
}

static void usage(void)
{
#ifdef MV_TINY
    static const char text[] =
        "mimicVM [-c 6800|6809|6309] [--ice stdio|unix:PATH|tcp:PORT] [-a ADDR] [file]\n"
        "cores: 6800, 6809, 6309. default 6309 in 6809 mode. one core per process.\n"
        "shebang: #!/usr/bin/env mimicVM then S-record, Intel HEX, or raw binary.\n"
        "runs at reset vector FFFE. does not call xc9 or mimic-cc09.\n"
        "exit 0 halt or $FF01 value, 2 illegal or unhandled vector, 1 usage or load error.\n"
        "$FF00 writes one byte to stdout. $FF01 writes the exit status and halts.\n";
#else
    static const char text[] =
        "mimicVM [-c 6800|6809|6309] [--ice stdio|unix:PATH|tcp:PORT] [-a ADDR]\n"
        "   [--acia ADDR[=term|unix:PATH|tcp:PORT]] [--pia ADDR] [--EXORciser] [--EXORterm]\n"
        "   [--CoCo] [--CoCo1] [--CoCo2] [--CoCo3] [--Dragon] [--APF] [--Votrax [ADDR]] [--OKI [ADDR]] [--Panel [ADDR]] [--name NAME] [--roms DIR] [--disk PATH] [--EXORdisk [PATH]] [file]\n"
        "--CoCo starts a Color Computer 3. --CoCo1 and --CoCo2 start those earlier machines.\n"
        "cores: 6800, 6809, 6309. default 6309 in 6809 mode.\n"
        "--EXORterm defaults to a 6800 core.\n"
        "--Votrax adds a Speech-PAC PIA, default $8400. Phonemes print on stderr.\n"
        "--OKI adds an MSM5205 Real Voice board, default $8400. Sample bytes print on stderr.\n"
        "--Panel maps the BSI PIA board, default $8400. SuperMon pia paints the switches and LEDs.\n"
        "standalone VM. SuperMon lives in mimic. ACIA links join two mimicVM serial ports.\n"
        "interactive machine glass stays off when MIMIC_GLASS=0.\n"
        "machine CPU defaults to 16 MHz. MIMIC_MHZ=0 runs uncapped.\n"
        "shebang: #!/usr/bin/env mimicVM then S-record, Intel HEX, or raw binary.\n"
        "exit 0 halt or $FF01 value, 2 illegal or unhandled vector, 1 usage or load error.\n";
#endif
    if (write(2, text, sizeof text - 1) < 0) return;
}

static int parse_core(const char *s, cpu_model_t *model)
{
    if (!s) return -1;
    if (strcmp(s, "6809") == 0) { *model = CPU_6809; return 0; }
    if (strcmp(s, "6309") == 0) { *model = CPU_6309; return 0; }
    if (strcmp(s, "6800") == 0) { *model = CPU_6800; return 0; }
    return -1;
}

static int parse_addr(const char *s, uint16_t *out)
{
    unsigned long v;
    char *end = NULL;
    if (!s || !*s) return -1;
    if (s[0] == '$') s++;
    v = strtoul(s, &end, 16);
    if (end == s || *end || v > 0xFFFF) return -1;
    *out = (uint16_t)v;
    return 0;
}

static int unwrap_shebang(const char *path, char *tmp, size_t tmpsz)
{
    FILE *in, *out;
    int c1, c2, c;
    snprintf(tmp, tmpsz, "/tmp/mv-load-%d", (int)getpid());
    in = fopen(path, "rb");
    if (!in) return -1;
    c1 = fgetc(in);
    c2 = fgetc(in);
    if (c1 != '#' || c2 != '!') {
        if (c2 != EOF) ungetc(c2, in);
        if (c1 != EOF) ungetc(c1, in);
        fclose(in);
        return 0;
    }
    while ((c = fgetc(in)) != EOF && c != '\n') {}
    out = fopen(tmp, "wb");
    if (!out) { fclose(in); return -1; }
    while ((c = fgetc(in)) != EOF) fputc(c, out);
    fclose(in);
    fclose(out);
    return 1;
}

#ifndef MV_TINY
static char vm_name[32] = "mimicVM";

static int ice_extra(uint8_t cmd, uint16_t addr, uint8_t *payload, int len,
                     uint8_t *out, int *outn, uint8_t *st)
{
    *st = ICE_OK;
    *outn = 0;
    if (cmd == ICE_TARGETS) {
        const char *name = "6309";
        if (cpu.model == CPU_6800) name = "6800";
        else if (cpu.model == CPU_6809) name = "6809";
        *outn = snprintf((char *)out, 256, "0 %s %s current\n", name, vm_name);
        return 0;
    }
    if (cmd == ICE_SELECT) {
        /* One core per process. SuperMon selects another mimicVM by attaching
         * that process, not by swapping a bank inside this one. */
        if (addr != 0) { *st = ICE_ERR; return 0; }
        return 0;
    }
    if (cmd == ICE_PANEL) {
        if (bsi_ice(payload, len, out, outn)) *st = ICE_ERR;
        return 0;
    }
    if (cmd == ICE_NAME) {
        int i, n = 0;
        if (len < 1) { *st = ICE_ERR; return 0; }
        for (i = 0; i < len && n < 31; i++) {
            unsigned char ch = payload[i];
            if (!((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') ||
                  (ch >= 'a' && ch <= 'z')))
                break;
            vm_name[n++] = (char)ch;
        }
        vm_name[n] = 0;
        return 0;
    }
    *st = ICE_ERR;
    return 0;
}

static void step_hook(void)
{
    machine_poll();
    machine_before_step();
    votrax_poll();
    oki_poll();
    bsi_poll();
}

static int parse_acia(const char *s, uint16_t *base, const char **link)
{
    char tmp[16];
    const char *eq;
    size_t n;
    *link = "term";
    if (!s) return -1;
    eq = strchr(s, '=');
    if (!eq) return parse_addr(s, base);
    n = (size_t)(eq - s);
    if (n == 0 || n >= sizeof tmp) return -1;
    memcpy(tmp, s, n);
    tmp[n] = 0;
    if (parse_addr(tmp, base)) return -1;
    *link = eq + 1;
    return 0;
}
#endif

static int run_image(void)
{
    cpu_reset();
    cpu.halted = false;
    while (!cpu.halted) {
#ifndef MV_TINY
        if (machine_kind() != MACH_NONE) {
            machine_poll();
            machine_before_step();
        } else if (acia_present()) {
            acia_poll_input();
        }
        votrax_poll();
        oki_poll();
        bsi_poll();
#endif
        cpu_step();
    }
#ifndef MV_TINY
    acia_end_run();
    machine_paint();
    machine_done();
    votrax_done();
    oki_done();
    bsi_done();
#endif
    if (trap_code >= 0) return trap_code;
    if (cpu.stop_code == 2) return 2;
    return 0;
}

#ifndef MV_TINY
static char ice_pub_path[64];

static void ice_pub_cleanup(void)
{
    if (ice_pub_path[0]) {
        ice_slave_unlisten(ice_pub_path);
        ice_pub_path[0] = 0;
    }
}

static void ice_pub_signal(int sig)
{
    ice_pub_cleanup();
    signal(sig, SIG_DFL);
    raise(sig);
}

/* Run locally and advertise /tmp/mimic-vm-<pid>.sock so a later mimic
 * can attach. A master attach pauses this loop and serves ICE. Disconnect
 * resumes the machine. KILL ends the process. */
static int run_discoverable(void)
{
    char spec[80];
    unsigned n = 0;
    int killed = 0;

    snprintf(ice_pub_path, sizeof ice_pub_path, "/tmp/mimic-vm-%d.sock", (int)getpid());
    snprintf(spec, sizeof spec, "unix:%s", ice_pub_path);
    unlink(ice_pub_path);
    atexit(ice_pub_cleanup);
    signal(SIGTERM, ice_pub_signal);
    signal(SIGINT, ice_pub_signal);
    if (ice_slave_listen(spec)) {
        ice_pub_path[0] = 0;
        return run_image();
    }

    cpu_reset();
    cpu.halted = false;
    while (!cpu.halted && !killed) {
        int fd;
        if ((n++ & 255) == 0) {
            fd = ice_slave_accept();
            if (fd >= 0) {
                cpu.halted = true;
                killed = ice_slave_serve_fd(fd);
                if (killed) break;
                cpu.halted = false;
                cpu.stop_requested = false;
                continue;
            }
        }
        if (machine_kind() != MACH_NONE) {
            machine_poll();
            machine_before_step();
        } else if (acia_present()) {
            acia_poll_input();
        }
        votrax_poll();
        oki_poll();
        bsi_poll();
        cpu_step();
    }
    ice_pub_cleanup();
    acia_end_run();
    machine_paint();
    machine_done();
    votrax_done();
    oki_done();
    bsi_done();
    if (trap_code >= 0) return trap_code;
    if (cpu.stop_code == 2) return 2;
    return 0;
}
#endif

int main(int argc, char **argv)
{
    cpu_model_t model = CPU_6309;
#ifdef MV_TINY
    mv_state_map();
#endif
    const char *ice = NULL;
    const char *file = NULL;
    uint16_t force = 0;
    int have_force = 0;
    int i;
#ifndef MV_TINY
    uint16_t acia_base[2];
    const char *acia_link[2];
    int nacia = 0;
    int mach = MACH_NONE;
    const char *roms = NULL;
    const char *disk = NULL;
    int boot_mdos = 0;
    int named = 0;
    int votrax = 0;
    uint16_t votrax_base = 0x8400;
    int oki = 0;
    uint16_t oki_base = 0x8400;
    int panel = 0;
    uint16_t panel_base = 0x8400;
    int pia = 0;
    uint16_t pia_base = 0;
#endif

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return 0;
        }
        if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
            if (parse_core(argv[++i], &model)) { usage(); return 1; }
            continue;
        }
        if (strncmp(argv[i], "-c", 2) == 0 && argv[i][2]) {
            if (parse_core(argv[i] + 2, &model)) { usage(); return 1; }
            continue;
        }
        if (strcmp(argv[i], "--ice") == 0 && i + 1 < argc) { ice = argv[++i]; continue; }
        if (strncmp(argv[i], "--ice=", 6) == 0) { ice = argv[i] + 6; continue; }
        if (strcmp(argv[i], "-a") == 0 && i + 1 < argc) {
            if (parse_addr(argv[++i], &force)) { usage(); return 1; }
            have_force = 1;
            continue;
        }
        if (strcmp(argv[i], "-l") == 0 && i + 1 < argc) { file = argv[++i]; continue; }
#ifndef MV_TINY
        if (strcmp(argv[i], "--acia") == 0 && i + 1 < argc) {
            if (nacia >= 2 || parse_acia(argv[++i], &acia_base[nacia], &acia_link[nacia])) {
                usage();
                return 1;
            }
            nacia++;
            continue;
        }
        if (strncmp(argv[i], "--acia=", 7) == 0) {
            if (nacia >= 2 || parse_acia(argv[i] + 7, &acia_base[nacia], &acia_link[nacia])) {
                usage();
                return 1;
            }
            nacia++;
            continue;
        }
        if (strcmp(argv[i], "--pia") == 0 && i + 1 < argc) {
            if (parse_addr(argv[++i], &pia_base)) { usage(); return 1; }
            pia = 1;
            continue;
        }
        if (strcmp(argv[i], "--EXORciser") == 0) { mach = MACH_EXORCISER; continue; }
        if (strcmp(argv[i], "--EXORterm") == 0) { mach = MACH_EXORTERM; continue; }
        if (strcmp(argv[i], "--CoCo") == 0 || strcmp(argv[i], "--Coco") == 0 ||
            strcmp(argv[i], "--CoCo3") == 0 || strcmp(argv[i], "--Coco3") == 0) {
            mach = (strcmp(argv[i], "--CoCo3") == 0 || strcmp(argv[i], "--Coco3") == 0) ? MACH_COCO3 : MACH_COCO;
            continue;
        }
        if (strcmp(argv[i], "--CoCo1") == 0 || strcmp(argv[i], "--Coco1") == 0) { mach = MACH_COCO1; continue; }
        if (strcmp(argv[i], "--CoCo2") == 0 || strcmp(argv[i], "--Coco2") == 0) { mach = MACH_COCO2; continue; }
        if (strcmp(argv[i], "--Dragon") == 0) { mach = MACH_DRAGON; continue; }
        if (strcmp(argv[i], "--APF") == 0) { mach = MACH_APF; continue; }
        if (strcmp(argv[i], "--Votrax") == 0) {
            uint16_t addr;
            votrax = 1;
            if (i + 1 < argc && parse_addr(argv[i + 1], &addr) == 0) {
                votrax_base = addr;
                i++;
            }
            continue;
        }
        if (strcmp(argv[i], "--OKI") == 0) {
            uint16_t addr;
            oki = 1;
            if (i + 1 < argc && parse_addr(argv[i + 1], &addr) == 0) {
                oki_base = addr;
                i++;
            }
            continue;
        }
        if (strcmp(argv[i], "--Panel") == 0) {
            uint16_t addr;
            panel = 1;
            if (i + 1 < argc && parse_addr(argv[i + 1], &addr) == 0) {
                panel_base = addr;
                i++;
            }
            continue;
        }
        if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) {
            const char *nm = argv[++i];
            int k;
            for (k = 0; nm[k]; k++) {
                unsigned char ch = (unsigned char)nm[k];
                if (!((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') ||
                      (ch >= 'a' && ch <= 'z'))) {
                    usage();
                    return 1;
                }
            }
            if (!nm[0] || k > 31) { usage(); return 1; }
            snprintf(vm_name, sizeof vm_name, "%s", nm);
            named = 1;
            continue;
        }
        if (strcmp(argv[i], "--roms") == 0 && i + 1 < argc) { roms = argv[++i]; continue; }
        if (strcmp(argv[i], "--disk") == 0 && i + 1 < argc) { disk = argv[++i]; continue; }
        if (strcmp(argv[i], "--EXORdisk") == 0) {
            mach = MACH_EXORCISER;
            boot_mdos = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') disk = argv[++i];
            continue;
        }
#endif
        if (argv[i][0] == '-') { usage(); return 1; }
        if (!file) file = argv[i];
    }

#ifndef MV_TINY
    if (mach == MACH_EXORTERM || mach == MACH_APF) model = CPU_6800;
    if (!named) {
        if (mach == MACH_EXORCISER) snprintf(vm_name, sizeof vm_name, "EXORciser");
        else if (mach == MACH_EXORTERM) snprintf(vm_name, sizeof vm_name, "EXORterm");
        else if (mach == MACH_COCO) snprintf(vm_name, sizeof vm_name, "CoCo3");
        else if (mach == MACH_COCO1) snprintf(vm_name, sizeof vm_name, "CoCo1");
        else if (mach == MACH_COCO2) snprintf(vm_name, sizeof vm_name, "CoCo2");
        else if (mach == MACH_COCO3) snprintf(vm_name, sizeof vm_name, "CoCo3");
        else if (mach == MACH_DRAGON) snprintf(vm_name, sizeof vm_name, "Dragon");
        else if (mach == MACH_APF) snprintf(vm_name, sizeof vm_name, "APF");
    }
#endif

    cpu_init(model);
    if (model == CPU_6309) cpu_6309_emulation();
    if (ice && strcmp(ice, "stdio") == 0) ice_stdio = 1;

#ifndef MV_TINY
    if (mach != MACH_NONE) {
        if (machine_config(mach, roms, disk)) return 1;
        if (boot_mdos) machine_set_boot_mdos(1);
        if (nacia == 0 && machine_wants_console_acia()) {
            acia_base[0] = machine_acia_base();
            acia_link[0] = "term";
            nacia = 1;
        }
    } else {
        cpu_register_device(0xFF00, trap_read, trap_write);
    }
    for (i = 0; i < nacia; i++) {
        if (acia_attach(acia_base[i], acia_link[i])) {
            fprintf(stderr, "mimicVM: ACIA link failed: %s\n", acia_link[i]);
            return 1;
        }
    }
    if (pia) pia_init(pia_base);
    if (votrax) {
        votrax_attach(votrax_base);
        if (nacia == 0) {
            acia_attach(votrax_acia_base(), "term");
        }
    }
    if (oki) {
        oki_attach(oki_base);
        if (nacia == 0 && !votrax) {
            acia_attach(oki_acia_base(), "term");
        }
    }
    if (panel || votrax || oki) {
        uint16_t base = panel ? panel_base : (votrax ? votrax_base : oki_base);
        bsi_attach(base);
        if (nacia == 0 && !votrax && !oki) {
            acia_attach(bsi_acia_base(), "term");
        }
    }
    ice_set_step_hook(step_hook);
    ice_set_idle_hook(machine_idle);
    ice_set_quit_hook(machine_quit_requested);
    ice_set_extra(ice_extra);
#else
    cpu_register_device(0xFF00, trap_read, trap_write);
#endif

    if (file) {
        char tmp[64];
        const char *path = file;
        int she = unwrap_shebang(file, tmp, sizeof tmp);
        if (she < 0) return 1;
        if (she == 1) path = tmp;
        if (load_file(path, have_force ? force : 0, have_force) < 0) {
            if (she == 1) unlink(tmp);
            return 1;
        }
        if (she == 1) unlink(tmp);
#ifndef MV_TINY
        votrax_map_rom();
        bsi_map_rom();
#endif
    }

    if (ice) {
        if (file) cpu_reset();
#ifndef MV_TINY
        if (mach != MACH_NONE) cpu_reset();
#endif
        if (have_force) cpu.pc = force;
        /* SuperMon owns Ctrl-C. A slave that dies on SIGINT drops ICE
         * and any ACIA link it was holding. */
        signal(SIGINT, SIG_IGN);
        if (ice_slave_serve(ice)) {
#ifndef MV_TINY
            machine_done();
            votrax_done();
            oki_done();
            bsi_done();
#endif
            return 1;
        }
#ifndef MV_TINY
        machine_done();
        votrax_done();
        oki_done();
        bsi_done();
#endif
        return 0;
    }

#ifndef MV_TINY
    if (mach != MACH_NONE) {
        cpu_reset();
        cpu.halted = false;
        return run_discoverable();
    }
#endif

    if (!file) { usage(); return 1; }
    if (have_force) {
        cpu_reset();
        cpu.pc = force;
        cpu.halted = false;
        while (!cpu.halted) {
#ifndef MV_TINY
            votrax_poll();
            oki_poll();
            bsi_poll();
#endif
            cpu_step();
        }
        if (trap_code >= 0) return trap_code;
        if (cpu.stop_code == 2) return 2;
        return 0;
    }
#ifndef MV_TINY
    return run_discoverable();
#else
    return run_image();
#endif
}

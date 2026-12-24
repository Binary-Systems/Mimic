/* mimic.c — Mimic SuperMon front end.
 * Starts at least one mimicVM and debugs it. mimicVM remains a standalone VM. */

#include "cpu.h"
#include "debug.h"
#include "ice.h"
#include "acia.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static pid_t kids[8];
static int nkids = 0;
static char acia_link[108];
static char mv_bin[512];
static char icepath[8][64];
static char ice_spec[8][80];
static char vm_names[8][32];
static int nvm = 0;
static const char *spawn_cpu = "6309";

static void usage(const char *argv0)
{
    printf("mimic — Mimic SuperMon for one or more mimicVM machines\n");
    printf("Usage: %s [options] [file]\n\n", argv0);
    printf("  -c, --cpu 6800|6809|6309   CPU (default 6309 in 6809 mode)\n");
    printf("  -i, --interactive          enter Mimic SuperMon\n");
    printf("  -a, --addr ADDR            force load address for a raw binary\n");
    printf("  -g, --go [ADDR]            run; batch -g returns when the program halts\n");
    printf("  --acia ADDR[=LINK]         map ACIA; LINK is term, unix:PATH, or tcp:PORT\n");
    printf("  --pia ADDR                 map a 6821 PIA at this base\n");
    printf("  --EXORciser                Motorola EXORciser\n");
    printf("  --EXORterm                 EXORterm 155; defaults to a 6800 core\n");
    printf("  --EXORdisk [PATH]          EXORdisk image or host directory; boot MDOS\n");
    printf("  --CoCo                     Color Computer 3 (GIME, 512K)\n");
    printf("  --CoCo1                    Color Computer 1, Color BASIC 1.2, 64K\n");
    printf("  --CoCo2                    Color Computer 2, Color BASIC 1.4, lowercase\n");
    printf("  --CoCo3                    Color Computer 3, same as --CoCo\n");
    printf("  --Dragon                   Dragon 64\n");
    printf("  --APF                      APF Imagination Machine\n");
    printf("  --Votrax [ADDR]            Votrax Speech-PAC PIA, default 8400\n");
    printf("  --OKI [ADDR]               OKI MSM5205 Real Voice, default 8400\n");
    printf("  --Panel [ADDR]             BSI PIA board for the SuperMon pia panel\n");
    printf("  --name NAME                name the first mimicVM\n");
    printf("  --disk PATH                disk image; CoCo/Dragon .dsk, APF APD\n");
    printf("  --roms DIR                 ROM cache\n");
    printf("  --ice unix:PATH            attach to a running mimicVM\n");
    printf("  with no machine option, attach to mimicVMs already running\n");
    printf("  -l, --load FILE            load into the first mimicVM\n");
    printf("  -v, --version\n");
    printf("  -h, --help\n");
}

static int find_mv(char *out, size_t n, const char *argv0)
{
    char tmp[512], dirbuf[512];
    const char *slash;
    snprintf(tmp, sizeof tmp, "%s", argv0);
    slash = strrchr(tmp, '/');
    if (slash) {
        snprintf(dirbuf, sizeof dirbuf, "%s", tmp);
        snprintf(out, n, "%s/mimicVM", dirname(dirbuf));
        if (access(out, X_OK) == 0) return 0;
    }
    if (access("mimic/bin/mimicVM", X_OK) == 0) {
        snprintf(out, n, "mimic/bin/mimicVM");
        return 0;
    }
    if (access("./mimicVM", X_OK) == 0) {
        snprintf(out, n, "./mimicVM");
        return 0;
    }
    snprintf(out, n, "mimicVM");
    return 0;
}

static int wait_sock(const char *path)
{
    int i;
    for (i = 0; i < 100; i++) {
        if (access(path, F_OK) == 0) return 0;
        usleep(20000);
    }
    return -1;
}

static int wait_listen_unix(const char *path)
{
    int i;
    for (i = 0; i < 100; i++) {
        if (access(path, F_OK) == 0) return 0;
        usleep(20000);
    }
    return -1;
}

static pid_t spawn_mv(const char *mv, char **args)
{
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        /* Stay in the SuperMon process group so a terminal EXORterm can
         * read the keyboard. A private group makes that read raise SIGTTIN
         * and stop the slave. Ignore SIGINT here; SuperMon owns Ctrl-C and
         * HALTs the slaves over ICE. */
        signal(SIGINT, SIG_IGN);
        execv(mv, args);
        perror(mv);
        _exit(127);
    }
    if (nkids < 8) kids[nkids++] = pid;
    return pid;
}

static void kill_kids(void)
{
    int i;
    for (i = 0; i < nkids; i++) {
        if (kids[i] > 0) kill(kids[i], SIGTERM);
    }
    for (i = 0; i < nkids; i++) {
        if (kids[i] > 0) waitpid(kids[i], NULL, 0);
    }
}

static void unique_name(char names[][32], int n, const char *base, char *out);

static int add_vm_process(void)
{
    char *av[12];
    char name[32];
    int ac, n;
    if (nvm >= 8 || nkids >= 8) return -1;
    n = nvm;
    unique_name(vm_names, nvm, "mimicVM", name);
    snprintf(icepath[n], sizeof icepath[n], "/tmp/mimic-ice-%d-%d.sock", (int)getpid(), n);
    snprintf(ice_spec[n], sizeof ice_spec[n], "unix:%s", icepath[n]);
    unlink(icepath[n]);
    ac = 0;
    av[ac++] = mv_bin;
    av[ac++] = "--ice";
    av[ac++] = ice_spec[n];
    av[ac++] = "-c";
    av[ac++] = (char *)spawn_cpu;
    av[ac++] = "--name";
    av[ac++] = name;
    av[ac] = NULL;
    if (spawn_mv(mv_bin, av) < 0) return -1;
    if (wait_sock(icepath[n])) {
        kill(kids[nkids - 1], SIGTERM);
        waitpid(kids[nkids - 1], NULL, 0);
        kids[nkids - 1] = 0;
        nkids--;
        unlink(icepath[n]);
        return -1;
    }
    if (ice_master_add(ice_spec[n])) {
        kill(kids[nkids - 1], SIGTERM);
        waitpid(kids[nkids - 1], NULL, 0);
        kids[nkids - 1] = 0;
        nkids--;
        unlink(icepath[n]);
        return -1;
    }
    snprintf(vm_names[n], sizeof vm_names[n], "%s", name);
    ice_master_set_name(n, name);
    nvm++;
    return 0;
}

static int vm_sock_pid(const char *name)
{
    const char *p;
    if (strncmp(name, "mimic-vm-", 9) != 0) return -1;
    p = name + 9;
    if (!isdigit((unsigned char)*p)) return -1;
    while (isdigit((unsigned char)*p)) p++;
    if (strcmp(p, ".sock") != 0) return -1;
    return atoi(name + 9);
}

static int cmp_pid(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

/* Attach to standalone mimicVM processes that advertised ICE sockets.
 * Returns the number attached. Does not take ownership of those processes. */
static int discover_vms(void)
{
    DIR *dir;
    struct dirent *ent;
    int *pids = NULL;
    int np = 0, cap = 0, i, attached = 0;

    dir = opendir("/tmp");
    if (!dir) return 0;
    while ((ent = readdir(dir)) != NULL) {
        int pid = vm_sock_pid(ent->d_name);
        char path[64];
        if (pid <= 0) continue;
        snprintf(path, sizeof path, "/tmp/mimic-vm-%d.sock", pid);
        if (kill((pid_t)pid, 0) != 0) {
            unlink(path);
            continue;
        }
        if (np == cap) {
            int ncap = cap ? cap * 2 : 32;
            int *grown = realloc(pids, (size_t)ncap * sizeof *grown);
            if (!grown) break;
            pids = grown;
            cap = ncap;
        }
        pids[np++] = pid;
    }
    closedir(dir);
    if (np == 0) {
        free(pids);
        return 0;
    }
    qsort(pids, (size_t)np, sizeof pids[0], cmp_pid);

    for (i = 0; i < np && attached < 8; i++) {
        char path[64];
        char spec[80];
        snprintf(path, sizeof path, "/tmp/mimic-vm-%d.sock", pids[i]);
        snprintf(spec, sizeof spec, "unix:%s", path);
        if (attached == 0) {
            if (ice_master_connect(spec)) continue;
        } else if (ice_master_add(spec)) {
            continue;
        }
        ice_master_rcvtimeo(400);
        if (ice_regs_pull()) {
            ice_master_drop(attached);
            continue;
        }
        ice_master_rcvtimeo(0);
        attached++;
        nvm = attached;
    }
    free(pids);
    if (attached) ice_master_select(0);
    return attached;
}

static void unique_name(char names[][32], int n, const char *base, char *out)
{
    int i, k = 1;
    snprintf(out, 32, "%s", base);
    for (;;) {
        int clash = 0;
        for (i = 0; i < n; i++) {
            if (strcasecmp(names[i], out) == 0) clash = 1;
        }
        if (!clash) return;
        k++;
        snprintf(out, 32, "%s%d", base, k);
    }
}

int main(int argc, char **argv)
{
    const char *cpu = "6309";
    const char *file = NULL;
    const char *ice = NULL;
    const char *acia = NULL;
    const char *disk = NULL;
    const char *roms = NULL;
    const char *want_name = NULL;
    int exorciser = 0, exorterm = 0, coco = 0, dragon = 0, apf = 0, exordisk = 0;
    const char *coco_flag = "--CoCo";
    const char *coco_name = "CoCo3";
    int votrax = 0;
    const char *votrax_addr = NULL;
    int oki = 0;
    const char *oki_addr = NULL;
    int panel = 0;
    const char *panel_addr = NULL;
    int autogo = 0;
    int i, nmach = 0;
    const char *flags[8];
    const char *cpus[8];
    char *av[32];
    int ac;
    cpu_model_t model = CPU_6309;
    int interactive = 0;
    int do_go = 0;
    int cpu_explicit = 0;
    const char *force_addr = NULL;
    const char *go_addr = NULL;
    const char *pia = NULL;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        }
        if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--version") == 0) {
            printf("mimic 0.9 (modern re-creation)\n");
            return 0;
        }
        if ((strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "--cpu") == 0) && i + 1 < argc) {
            cpu = argv[++i];
            cpu_explicit = 1;
            continue;
        }
        if (strcmp(argv[i], "-i") == 0 || strcmp(argv[i], "--interactive") == 0) {
            interactive = 1;
            continue;
        }
        if ((strcmp(argv[i], "-a") == 0 || strcmp(argv[i], "--addr") == 0) && i + 1 < argc) {
            force_addr = argv[++i];
            continue;
        }
        if (strcmp(argv[i], "-l") == 0 || strcmp(argv[i], "--load") == 0) {
            if (i + 1 < argc) file = argv[++i];
            continue;
        }
        if (strcmp(argv[i], "-g") == 0 || strcmp(argv[i], "--go") == 0) {
            do_go = 1;
            autogo = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') {
                const char *p = argv[i + 1];
                if (*p == '$') p++;
                if (*p && strspn(p, "0123456789abcdefABCDEFxX") == strlen(p))
                    go_addr = argv[++i];
            }
            continue;
        }
        if (strcmp(argv[i], "--ice") == 0 && i + 1 < argc) { ice = argv[++i]; continue; }
        if (strcmp(argv[i], "--acia") == 0 && i + 1 < argc) { acia = argv[++i]; continue; }
        if (strcmp(argv[i], "--pia") == 0 && i + 1 < argc) { pia = argv[++i]; continue; }
        if (strcmp(argv[i], "--disk") == 0 && i + 1 < argc) { disk = argv[++i]; continue; }
        if (strcmp(argv[i], "--roms") == 0 && i + 1 < argc) { roms = argv[++i]; continue; }
        if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) { want_name = argv[++i]; continue; }
        if (strcmp(argv[i], "--EXORciser") == 0) { exorciser = 1; continue; }
        if (strcmp(argv[i], "--EXORterm") == 0) { exorterm = 1; continue; }
        if (strcmp(argv[i], "--EXORdisk") == 0) {
            exordisk = 1;
            exorciser = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-') disk = argv[++i];
            continue;
        }
        if (strcmp(argv[i], "--CoCo") == 0 || strcmp(argv[i], "--Coco") == 0) {
            coco = 1; coco_flag = "--CoCo"; coco_name = "CoCo3"; continue;
        }
        if (strcmp(argv[i], "--CoCo1") == 0 || strcmp(argv[i], "--Coco1") == 0) {
            coco = 1; coco_flag = "--CoCo1"; coco_name = "CoCo1"; continue;
        }
        if (strcmp(argv[i], "--CoCo2") == 0 || strcmp(argv[i], "--Coco2") == 0) {
            coco = 1; coco_flag = "--CoCo2"; coco_name = "CoCo2"; continue;
        }
        if (strcmp(argv[i], "--CoCo3") == 0 || strcmp(argv[i], "--Coco3") == 0) {
            coco = 1; coco_flag = "--CoCo3"; coco_name = "CoCo3"; continue;
        }
        if (strcmp(argv[i], "--Dragon") == 0) { dragon = 1; continue; }
        if (strcmp(argv[i], "--APF") == 0) { apf = 1; continue; }
        if (strcmp(argv[i], "--Votrax") == 0) {
            votrax = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-' && argv[i + 1][0] != '\0') {
                const char *p = argv[i + 1];
                if (*p == '$') p++;
                if (*p && strspn(p, "0123456789abcdefABCDEF") == strlen(p))
                    votrax_addr = argv[++i];
            }
            continue;
        }
        if (strcmp(argv[i], "--OKI") == 0) {
            oki = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-' && argv[i + 1][0] != '\0') {
                const char *p = argv[i + 1];
                if (*p == '$') p++;
                if (*p && strspn(p, "0123456789abcdefABCDEF") == strlen(p))
                    oki_addr = argv[++i];
            }
            continue;
        }
        if (strcmp(argv[i], "--Panel") == 0) {
            panel = 1;
            if (i + 1 < argc && argv[i + 1][0] != '-' && argv[i + 1][0] != '\0') {
                const char *p = argv[i + 1];
                if (*p == '$') p++;
                if (*p && strspn(p, "0123456789abcdefABCDEF") == strlen(p))
                    panel_addr = argv[++i];
            }
            continue;
        }
        if (argv[i][0] == '-') { usage(argv[0]); return 1; }
        if (!file) file = argv[i];
    }

    if (strcasecmp(cpu, "6800") == 0) model = CPU_6800;
    else if (strcasecmp(cpu, "6809") == 0) model = CPU_6809;
    else if (strcasecmp(cpu, "6309") == 0) model = CPU_6309;
    else { usage(argv[0]); return 1; }

    cpu_init(model);
    if (model == CPU_6309) cpu_6309_emulation();
    monitor_set_exit_text("Exiting mimic.");

    if (ice) {
        if (ice_master_connect(ice)) {
            fprintf(stderr, "ICE connect failed: %s\n", ice);
            return 1;
        }
        ice_master_hooks();
        ice_regs_pull();
        monitor_run();
        ice_master_close();
        return 0;
    }

    /* Bare mimic attaches to mimicVMs that launchers or the shell already started. */
    if (!file && !cpu_explicit && !do_go && !acia && !pia && !disk && !roms &&
        !want_name && !exorciser && !exorterm && !coco && !dragon && !apf &&
        !exordisk && !votrax && !oki && !panel && !force_addr) {
        int found = discover_vms();
        if (found > 0) {
            ice_master_hooks();
            monitor_set_add_vm(add_vm_process);
            find_mv(mv_bin, sizeof mv_bin, argv[0]);
            spawn_cpu = cpu;
            if (ice_regs_pull()) {
                fprintf(stderr, "ICE register read failed\n");
                ice_master_close();
                return 1;
            }
            monitor_run();
            ice_master_close();
            return 0;
        }
    }

    if (exorciser) {
        flags[nmach] = "--EXORciser";
        cpus[nmach] = cpu;
        unique_name(vm_names, nmach, "EXORciser", vm_names[nmach]);
        nmach++;
    }
    if (exorterm) {
        flags[nmach] = "--EXORterm";
        cpus[nmach] = "6800";
        unique_name(vm_names, nmach, "EXORterm", vm_names[nmach]);
        nmach++;
    }
    if (coco) {
        flags[nmach] = coco_flag;
        cpus[nmach] = (strcasecmp(cpu, "6809") == 0) ? "6809" : "6309";
        unique_name(vm_names, nmach, coco_name, vm_names[nmach]);
        nmach++;
    }
    if (dragon) {
        flags[nmach] = "--Dragon";
        cpus[nmach] = (strcasecmp(cpu, "6809") == 0) ? "6809" : "6309";
        unique_name(vm_names, nmach, "Dragon", vm_names[nmach]);
        nmach++;
    }
    if (apf) {
        flags[nmach] = "--APF";
        cpus[nmach] = "6800";
        unique_name(vm_names, nmach, "APF", vm_names[nmach]);
        nmach++;
    }
    if (nmach == 0) {
        flags[0] = NULL;
        cpus[0] = cpu;
        unique_name(vm_names, 0, want_name ? want_name : "mimicVM", vm_names[0]);
        nmach = 1;
    } else if (want_name) {
        snprintf(vm_names[0], sizeof vm_names[0], "%s", want_name);
    }

    find_mv(mv_bin, sizeof mv_bin, argv[0]);
    spawn_cpu = cpu;

    /* Batch -g without SuperMon: standalone mimicVM loads, runs, and returns. */
    if (do_go && !interactive && !ice && !exorciser && !exorterm && !coco &&
        !dragon && !apf && !exordisk) {
        pid_t pid;
        int st;
        ac = 0;
        av[ac++] = mv_bin;
        av[ac++] = "-c";
        av[ac++] = (char *)cpu;
        if (file) {
            av[ac++] = "-l";
            av[ac++] = (char *)file;
        }
        if (force_addr) {
            av[ac++] = "-a";
            av[ac++] = (char *)force_addr;
        } else if (go_addr) {
            av[ac++] = "-a";
            av[ac++] = (char *)go_addr;
        }
        if (acia) {
            av[ac++] = "--acia";
            av[ac++] = (char *)acia;
        }
        if (pia) {
            av[ac++] = "--pia";
            av[ac++] = (char *)pia;
        }
        if (votrax) {
            av[ac++] = "--Votrax";
            if (votrax_addr) av[ac++] = (char *)votrax_addr;
        }
        if (oki) {
            av[ac++] = "--OKI";
            if (oki_addr) av[ac++] = (char *)oki_addr;
        }
        if (panel) {
            av[ac++] = "--Panel";
            if (panel_addr) av[ac++] = (char *)panel_addr;
        }
        av[ac] = NULL;
        if (!file) {
            usage(argv[0]);
            return 1;
        }
        pid = fork();
        if (pid < 0) {
            perror("fork");
            return 1;
        }
        if (pid == 0) {
            execv(mv_bin, av);
            perror(mv_bin);
            _exit(127);
        }
        if (waitpid(pid, &st, 0) < 0) return 1;
        if (WIFEXITED(st)) return WEXITSTATUS(st);
        return 1;
    }

    nvm = 0;
    if (exorciser && exorterm) {
        snprintf(acia_link, sizeof acia_link, "/tmp/mimic-acia-%d.sock", (int)getpid());
        unlink(acia_link);
    }

    for (i = 0; i < nmach; i++) {
        char acia_arg[128];
        snprintf(icepath[i], sizeof icepath[i], "/tmp/mimic-ice-%d-%d.sock", (int)getpid(), i);
        snprintf(ice_spec[i], sizeof ice_spec[i], "unix:%s", icepath[i]);
        unlink(icepath[i]);
        if (i == 1 && exorciser && exorterm && wait_listen_unix(acia_link)) {
            fprintf(stderr, "EXORciser ACIA did not listen\n");
            kill_kids();
            return 1;
        }
        ac = 0;
        av[ac++] = mv_bin;
        av[ac++] = "--ice";
        av[ac++] = ice_spec[i];
        av[ac++] = "-c";
        av[ac++] = (char *)cpus[i];
        if (flags[i]) av[ac++] = (char *)flags[i];
        av[ac++] = "--name";
        av[ac++] = vm_names[i];
        if (i == 0 && exordisk) {
            av[ac++] = "--EXORdisk";
            if (disk) av[ac++] = (char *)disk;
        } else if (i == 0 && disk && flags[i]) {
            av[ac++] = "--disk";
            av[ac++] = (char *)disk;
        }
        if (roms) { av[ac++] = "--roms"; av[ac++] = (char *)roms; }
        if (i == 0 && votrax) {
            av[ac++] = "--Votrax";
            if (votrax_addr) av[ac++] = (char *)votrax_addr;
        }
        if (i == 0 && oki) {
            av[ac++] = "--OKI";
            if (oki_addr) av[ac++] = (char *)oki_addr;
        }
        if (i == 0 && panel) {
            av[ac++] = "--Panel";
            if (panel_addr) av[ac++] = (char *)panel_addr;
        }
        if (i == 0 && acia) {
            av[ac++] = "--acia";
            av[ac++] = (char *)acia;
        } else if (exorciser && exorterm && flags[i] && strcmp(flags[i], "--EXORciser") == 0) {
            snprintf(acia_arg, sizeof acia_arg, "FCF4=unix:%s", acia_link);
            av[ac++] = "--acia";
            av[ac++] = acia_arg;
        } else if (exorciser && exorterm && flags[i] && strcmp(flags[i], "--EXORterm") == 0) {
            snprintf(acia_arg, sizeof acia_arg, "EF00=unix:%s", acia_link);
            av[ac++] = "--acia";
            av[ac++] = acia_arg;
        }
        if (i == 0 && pia) {
            av[ac++] = "--pia";
            av[ac++] = (char *)pia;
        }
        if (i == 0 && force_addr) {
            av[ac++] = "-a";
            av[ac++] = (char *)force_addr;
        }
        if (i == 0 && file) av[ac++] = (char *)file;
        av[ac] = NULL;
        if (spawn_mv(mv_bin, av) < 0) {
            perror("fork");
            kill_kids();
            return 1;
        }
        if (wait_sock(icepath[i])) {
            fprintf(stderr, "mimicVM did not listen on %s\n", icepath[i]);
            kill_kids();
            return 1;
        }
        if (i == 0) {
            if (ice_master_connect(ice_spec[0])) {
                fprintf(stderr, "ICE connect failed: %s\n", ice_spec[0]);
                kill_kids();
                return 1;
            }
        } else if (ice_master_add(ice_spec[i])) {
            fprintf(stderr, "ICE connect failed: %s\n", ice_spec[i]);
            kill_kids();
            return 1;
        }
        ice_master_set_name(i, vm_names[i]);
        nvm++;
    }
    ice_master_select(0);
    ice_master_hooks();
    monitor_set_add_vm(add_vm_process);
    if (ice_regs_pull()) {
        fprintf(stderr, "ICE register read failed\n");
        kill_kids();
        return 1;
    }
    if (file) printf("Loaded via mimicVM: %s\n", file);
    if (exordisk || autogo) monitor_set_autogo(1);
    monitor_run();
    ice_master_close();
    kill_kids();
    for (i = 0; i < nvm; i++) unlink(icepath[i]);
    if (exorciser && exorterm) unlink(acia_link);
    return 0;
}

/* ice.c — framed ICE slave and master.
 * Request:  u8 cmd, u16be addr, u16be length, u8 payload[length]
 * Reply:    u8 cmd, u8 status, u16be addr, u16be length, u8 payload[length]
 * Memory length is 1..256. Register payload names the selected CPU.
 */

#include "ice.h"
#include "cpu.h"
#ifndef MV_TINY
#include "acia.h"
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define ICE_MAX 256

#ifdef MV_TINY
#define ice_fd (MV_STATE->ice_fd_s)
#define ice_listen (MV_STATE->ice_listen_s)
#define ice_on (MV_STATE->ice_on_s)
#else
static int ice_fd = -1;
static int ice_listen = -1;
static int ice_on = 0;
static int ice_fds[8];
static int ice_nfds = 0;
static int ice_cur = 0;
static char ice_names[8][32];
static int ice_master_take_name(int n);
void ice_master_rcvtimeo(int ms);
static void (*ice_step_hook)(void);
static void (*ice_idle_hook)(void);
static int (*ice_quit_hook)(void);
static void (*ice_go_hook)(void);
static int (*ice_extra)(uint8_t cmd, uint16_t addr, uint8_t *payload, int len,
                        uint8_t *out, int *outn, uint8_t *st);
static volatile sig_atomic_t ice_sigint;

static void ice_on_sigint(int sig)
{
    (void)sig;
    ice_sigint = 1;
}
#endif

static int read_full(int fd, uint8_t *buf, int n)
{
    int got = 0;
    while (got < n) {
        ssize_t r = read(fd, buf + got, (size_t)(n - got));
        if (r == 0) return -1;
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        got += (int)r;
    }
    return 0;
}

static int write_full(int fd, const uint8_t *buf, int n)
{
    int put = 0;
    while (put < n) {
        ssize_t w = write(fd, buf + put, (size_t)(n - put));
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        put += (int)w;
    }
    return 0;
}

static void put16(uint8_t *p, unsigned v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static unsigned get16(const uint8_t *p)
{
    return ((unsigned)p[0] << 8) | p[1];
}

static int reg_format(char *out, int cap)
{
    int n;
    if (cpu.model == CPU_6800) {
        n = snprintf(out, (size_t)cap,
                     "A=%02X B=%02X X=%04X SP=%04X PC=%04X CC=%02X",
                     cpu.d.ab.a, cpu.d.ab.b, cpu.x, cpu.s, cpu.pc, cpu.cc);
    } else {
        char e[4], f[4], v[8], md[4];
        if (cpu_6309_visible(0)) snprintf(e, sizeof e, "%02X", cpu.e);
        else snprintf(e, sizeof e, "--");
        if (cpu_6309_visible(1)) snprintf(f, sizeof f, "%02X", cpu.f);
        else snprintf(f, sizeof f, "--");
        if (cpu_6309_visible(2)) snprintf(v, sizeof v, "%04X", cpu.v);
        else snprintf(v, sizeof v, "----");
        if (cpu_6309_visible(3)) snprintf(md, sizeof md, "%02X", cpu.md);
        else snprintf(md, sizeof md, "--");
        n = snprintf(out, (size_t)cap,
                     "PC=%04X CC=%02X D=%04X X=%04X Y=%04X U=%04X S=%04X DP=%02X "
                     "E=%s F=%s V=%s MD=%s",
                     cpu.pc, cpu.cc, cpu.d.d, cpu.x, cpu.y, cpu.u, cpu.s,
                     cpu_get_dp(), e, f, v, md);
    }
    if (n < 0 || n >= cap) return -1;
    return n;
}

static int hexbyte(const char *s, unsigned *o)
{
    unsigned v = 0;
    int i;
    for (i = 0; i < 8 && s[i]; i++) {
        char c = s[i];
        unsigned d;
        if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
        else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
        else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
        else break;
        v = (v << 4) | d;
    }
    if (i == 0) return 0;
    *o = v;
    return i;
}

static void apply_one(const char *name, unsigned v)
{
    if (strcmp(name, "PC") == 0) cpu.pc = (uint16_t)v;
    else if (strcmp(name, "CC") == 0) cpu.cc = (uint8_t)v;
    else if (strcmp(name, "A") == 0) cpu.d.ab.a = (uint8_t)v;
    else if (strcmp(name, "B") == 0) cpu.d.ab.b = (uint8_t)v;
    else if (strcmp(name, "D") == 0) cpu.d.d = (uint16_t)v;
    else if (strcmp(name, "X") == 0) cpu.x = (uint16_t)v;
    else if (strcmp(name, "Y") == 0) cpu.y = (uint16_t)v;
    else if (strcmp(name, "U") == 0) cpu.u = (uint16_t)v;
    else if (strcmp(name, "S") == 0 || strcmp(name, "SP") == 0) cpu.s = (uint16_t)v;
    else if (strcmp(name, "DP") == 0) cpu_set_dp((uint8_t)v);
    else if (strcmp(name, "E") == 0) cpu_write_e((uint8_t)v);
    else if (strcmp(name, "F") == 0) cpu_write_f((uint8_t)v);
    else if (strcmp(name, "V") == 0) cpu_write_v((uint16_t)v);
    else if (strcmp(name, "MD") == 0) cpu_write_md((uint8_t)v);
}

static void reg_apply(const char *text, int n)
{
    char buf[ICE_MAX + 1];
    char *p;
    if (n < 0 || n > ICE_MAX) return;
    memcpy(buf, text, (size_t)n);
    buf[n] = 0;
    p = buf;
    while (*p) {
        char name[8];
        unsigned v = 0;
        int i = 0;
        while (*p == ' ') p++;
        if (!*p) break;
        while (*p && *p != '=' && i < 7) name[i++] = *p++;
        name[i] = 0;
        if (*p != '=') break;
        p++;
        if (*p == '-') {
            if (strcmp(name, "E") == 0) cpu_hide_6309(0);
            else if (strcmp(name, "F") == 0) cpu_hide_6309(1);
            else if (strcmp(name, "V") == 0) cpu_hide_6309(2);
            else if (strcmp(name, "MD") == 0) cpu_hide_6309(3);
            while (*p && *p != ' ') p++;
            continue;
        }
        if (!hexbyte(p, &v)) break;
        while (*p && *p != ' ') p++;
        apply_one(name, v);
    }
}

static int reply(int fd, uint8_t cmd, uint8_t st, uint16_t addr,
                 const uint8_t *payload, int n)
{
    uint8_t hdr[6];
    if (n < 0) n = 0;
    if (n > ICE_MAX) n = ICE_MAX;
    hdr[0] = cmd;
    hdr[1] = st;
    put16(hdr + 2, addr);
    put16(hdr + 4, (unsigned)n);
    if (write_full(fd, hdr, 6)) return -1;
    if (n && write_full(fd, payload, n)) return -1;
    return 0;
}

static int exec_some(int fd, int count, int until_stop, uint8_t *st)
{
    int i;
    *st = ICE_OK;
    for (i = 0; until_stop || i < count; i++) {
        struct pollfd pfd;
        if (bp_check_exec(cpu.pc)) { *st = ICE_BREAK; return 0; }
        /* GO used to poll the ICE socket on every instruction. That made
         * MDOS RAM sizing take many seconds. Check HALT often enough for
         * Ctrl-C, and keep STEP on the per-instruction path. */
        if (!until_stop || (i & 255) == 0) {
            pfd.fd = fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            if (poll(&pfd, 1, 0) > 0) {
                uint8_t hdr[5];
                uint8_t payload[ICE_MAX];
                unsigned len;
                if (read_full(fd, hdr, 5)) return -1;
                len = get16(hdr + 3);
                if (len > ICE_MAX) return -1;
                if (len && read_full(fd, payload, (int)len)) return -1;
                if (hdr[0] == ICE_HALT) {
                    *st = ICE_HALTED;
                    cpu.halted = true;
                    return 0;
                }
                /* Any other command is answered, then execution continues. */
                if (hdr[0] == ICE_MEM_R && len >= 1 && len <= ICE_MAX) {
                    uint8_t tmp[ICE_MAX];
                    unsigned a = get16(hdr + 1);
                    int k;
                    for (k = 0; k < (int)len; k++) tmp[k] = mem_read8((uint16_t)(a + k));
                    if (reply(fd, ICE_MEM_R, ICE_OK, (uint16_t)a, tmp, (int)len)) return -1;
#ifndef MV_TINY
                } else if (hdr[0] == ICE_PANEL && ice_extra) {
                    uint8_t tmp[ICE_MAX];
                    uint8_t pst = ICE_OK;
                    int pn = 0;
                    if (ice_extra(ICE_PANEL, 0, payload, (int)len, tmp, &pn, &pst))
                        pst = ICE_ERR;
                    if (reply(fd, ICE_PANEL, pst, 0, tmp, pn)) return -1;
#endif
                } else if (reply(fd, hdr[0], ICE_ERR, 0, NULL, 0)) return -1;
            }
        }
        if (cpu.halted) {
            *st = cpu.stop_code == 2 ? ICE_ERR : ICE_HALTED;
            return 0;
        }
#ifndef MV_TINY
        if (ice_step_hook) ice_step_hook();
#endif
        cpu_step();
        if (cpu.halted) {
            *st = cpu.stop_code == 2 ? ICE_ERR : ICE_HALTED;
            return 0;
        }
    }
    return 0;
}

static int handle(int fd, uint8_t cmd, uint16_t addr, uint8_t *payload, int len)
{
    uint8_t st = ICE_OK;
    uint8_t out[ICE_MAX];
    int outn = 0;
    int i;

    if (cmd == ICE_MEM_R || cmd == ICE_MEM_W || cmd == ICE_LOAD) {
        if (len < 1 || len > ICE_MAX) st = ICE_ERR;
        else if (cmd == ICE_MEM_R) {
            for (i = 0; i < len; i++) out[i] = mem_read8((uint16_t)(addr + i));
            outn = len;
        } else {
            for (i = 0; i < len; i++) mem_write8((uint16_t)(addr + i), payload[i]);
        }
    } else if (cmd == ICE_REG_R) {
        outn = reg_format((char *)out, ICE_MAX);
        if (outn < 0) st = ICE_ERR;
    } else if (cmd == ICE_REG_W) {
        reg_apply((char *)payload, len);
        outn = reg_format((char *)out, ICE_MAX);
        if (outn < 0) st = ICE_ERR;
    } else if (cmd == ICE_BRK_SET) {
        bp_set_exec(addr);
    } else if (cmd == ICE_BRK_CLR) {
        if (len == 1 && payload[0] == 0xFF) bp_clear_all();
        else bp_clear_exec(addr);
    } else if (cmd == ICE_STEP) {
        int n = addr ? addr : 1;
        cpu.halted = false;
        if (exec_some(fd, n, 0, &st)) return -1;
        outn = reg_format((char *)out, ICE_MAX);
    } else if (cmd == ICE_GO) {
        cpu.halted = false;
        cpu.stop_requested = false;
        if (exec_some(fd, 0, 1, &st)) return -1;
#ifndef MV_TINY
        acia_end_run();
#endif
        outn = reg_format((char *)out, ICE_MAX);
    } else if (cmd == ICE_HALT) {
        cpu.halted = true;
        cpu.stop_code = 0;
        st = ICE_HALTED;
    } else if (cmd == ICE_RESET) {
        cpu_reset();
        outn = reg_format((char *)out, ICE_MAX);
    } else if (cmd == ICE_IRQ) {
        if (addr == 0) cpu_assert_irq();
        else if (addr == 1) cpu_assert_firq();
        else if (addr == 2) cpu_assert_nmi();
        else st = ICE_ERR;
#ifndef MV_TINY
    } else if (cmd == ICE_KILL) {
        cpu.halted = true;
        cpu.stop_code = 0;
        st = ICE_OK;
    } else if (ice_extra && (cmd == ICE_TARGETS || cmd == ICE_SELECT
                             || cmd == ICE_NAME || cmd == ICE_PANEL)) {
        if (ice_extra(cmd, addr, payload, len, out, &outn, &st)) st = ICE_ERR;
#endif
    } else {
        st = ICE_ERR;
    }
    if (outn < 0) outn = 0;
    if (reply(fd, cmd, st, addr, out, outn)) return -1;
#ifndef MV_TINY
    return cmd == ICE_KILL ? 1 : 0;
#else
    return 0;
#endif
}

static int serve_fd(int fd)
{
    for (;;) {
        uint8_t hdr[5];
        uint8_t payload[ICE_MAX];
        unsigned len;
#ifndef MV_TINY
        /* Keep the EXORterm glass alive while SuperMon is at the prompt. */
        if (ice_idle_hook) {
            struct pollfd pfd;
            int pr;
            pfd.fd = fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            pr = poll(&pfd, 1, 16);
            if (pr == 0) {
                ice_idle_hook();
                if (ice_quit_hook && ice_quit_hook()) return 1;
                continue;
            }
            if (pr < 0) {
                if (errno == EINTR) continue;
                return 0;
            }
        }
#endif
        if (read_full(fd, hdr, 5)) return 0;
        len = get16(hdr + 3);
        if (len > ICE_MAX) return 0;
        if (len && read_full(fd, payload, (int)len)) return 0;
        {
            int hr = handle(fd, hdr[0], (uint16_t)get16(hdr + 1), payload, (int)len);
            if (hr) return 1;
        }
    }
}

static int listen_socket(const char *spec)
{
    if (strncmp(spec, "unix:", 5) == 0) {
        struct sockaddr_un un;
        int fd;
        const char *path = spec + 5;
        if (!*path || strlen(path) >= sizeof(un.sun_path)) return -1;
        unlink(path);
        fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        memset(&un, 0, sizeof un);
        un.sun_family = AF_UNIX;
        memcpy(un.sun_path, path, strlen(path) + 1);
        if (bind(fd, (struct sockaddr *)&un, sizeof un) || listen(fd, 1)) {
            close(fd);
            return -1;
        }
        return fd;
    }
    if (strncmp(spec, "tcp:", 4) == 0) {
        struct sockaddr_in in;
        int fd, port, on = 1;
        const char *p = spec + 4;
        const char *colon = strrchr(p, ':');
        if (colon) port = atoi(colon + 1);
        else port = atoi(p);
        if (port <= 0 || port > 65535) return -1;
        fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
        memset(&in, 0, sizeof in);
        in.sin_family = AF_INET;
        in.sin_port = htons((uint16_t)port);
        in.sin_addr.s_addr = htonl(INADDR_ANY);
        if (bind(fd, (struct sockaddr *)&in, sizeof in) || listen(fd, 1)) {
            close(fd);
            return -1;
        }
        return fd;
    }
    return -1;
}

int ice_slave_serve(const char *spec)
{
    int fd;
    if (!spec) return -1;
    if (strcmp(spec, "stdio") == 0) return serve_fd(0);
    ice_listen = listen_socket(spec);
    if (ice_listen < 0) return -1;
    fd = accept(ice_listen, NULL, NULL);
    if (fd < 0) return -1;
    serve_fd(fd);
    close(fd);
    close(ice_listen);
    ice_listen = -1;
    return 0;
}

#ifndef MV_TINY
int ice_slave_listen(const char *spec)
{
    int flags;
    ice_listen = listen_socket(spec);
    if (ice_listen < 0) return -1;
    flags = fcntl(ice_listen, F_GETFL, 0);
    if (flags < 0 || fcntl(ice_listen, F_SETFL, flags | O_NONBLOCK) < 0) {
        close(ice_listen);
        ice_listen = -1;
        return -1;
    }
    return 0;
}

int ice_slave_accept(void)
{
    int fd, flags;
    if (ice_listen < 0) return -1;
    fd = accept(ice_listen, NULL, NULL);
    if (fd < 0) return -1;
    flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
    return fd;
}

int ice_slave_serve_fd(int fd)
{
    int rc;
    if (fd < 0) return 0;
    rc = serve_fd(fd);
    close(fd);
    return rc;
}

void ice_slave_unlisten(const char *path)
{
    if (ice_listen >= 0) close(ice_listen);
    ice_listen = -1;
    if (path && path[0]) unlink(path);
}
#endif

static int master_xchg(uint8_t cmd, uint16_t addr, const uint8_t *payload, int len,
                       uint8_t *st, uint8_t *out, int *outn)
{
    uint8_t hdr[5];
    uint8_t rh[6];
    uint8_t body[ICE_MAX];
    unsigned n;
    if (ice_fd < 0) return -1;
    if (len < 0) len = 0;
    if (len > ICE_MAX) return -1;
    hdr[0] = cmd;
    put16(hdr + 1, addr);
    put16(hdr + 3, (unsigned)len);
    if (write_full(ice_fd, hdr, 5)) return -1;
    if (len && write_full(ice_fd, payload, len)) return -1;
    if (read_full(ice_fd, rh, 6)) return -1;
    n = get16(rh + 4);
    if (n > ICE_MAX) return -1;
    if (n && read_full(ice_fd, body, (int)n)) return -1;
    if (out && n) memcpy(out, body, n);
    if (st) *st = rh[1];
    if (outn) *outn = (int)n;
    return rh[0] == cmd ? 0 : -1;
}

int ice_master_connect(const char *spec)
{
    if (!spec) return -1;
    if (strncmp(spec, "unix:", 5) == 0) {
        struct sockaddr_un un;
        const char *path = spec + 5;
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        memset(&un, 0, sizeof un);
        un.sun_family = AF_UNIX;
        if (strlen(path) >= sizeof un.sun_path) { close(fd); return -1; }
        memcpy(un.sun_path, path, strlen(path) + 1);
        if (connect(fd, (struct sockaddr *)&un, sizeof un)) { close(fd); return -1; }
        ice_fd = fd;
        ice_on = 1;
#ifndef MV_TINY
        ice_fds[0] = fd;
        ice_nfds = 1;
        ice_cur = 0;
        snprintf(ice_names[0], sizeof ice_names[0], "mimicVM");
        ice_master_rcvtimeo(400);
        if (ice_master_take_name(0)) {
            close(fd);
            ice_fds[0] = -1;
            ice_nfds = 0;
            ice_fd = -1;
            ice_on = 0;
            ice_names[0][0] = 0;
            return -1;
        }
        ice_master_rcvtimeo(0);
#endif
        return 0;
    }
    if (strncmp(spec, "tcp:", 4) == 0) {
        struct sockaddr_in in;
        const char *p = spec + 4;
        const char *colon = strrchr(p, ':');
        char host[128];
        int port, fd;
        if (colon) {
            size_t hn = (size_t)(colon - p);
            if (hn >= sizeof host) return -1;
            memcpy(host, p, hn);
            host[hn] = 0;
            port = atoi(colon + 1);
        } else {
            snprintf(host, sizeof host, "127.0.0.1");
            port = atoi(p);
        }
        fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        memset(&in, 0, sizeof in);
        in.sin_family = AF_INET;
        in.sin_port = htons((uint16_t)port);
        if (inet_pton(AF_INET, host, &in.sin_addr) != 1) { close(fd); return -1; }
        if (connect(fd, (struct sockaddr *)&in, sizeof in)) { close(fd); return -1; }
        ice_fd = fd;
        ice_on = 1;
#ifndef MV_TINY
        ice_fds[0] = fd;
        ice_nfds = 1;
        ice_cur = 0;
        snprintf(ice_names[0], sizeof ice_names[0], "mimicVM");
        ice_master_rcvtimeo(400);
        if (ice_master_take_name(0)) {
            close(fd);
            ice_fds[0] = -1;
            ice_nfds = 0;
            ice_fd = -1;
            ice_on = 0;
            ice_names[0][0] = 0;
            return -1;
        }
        ice_master_rcvtimeo(0);
#endif
        return 0;
    }
    return -1;
}

#ifndef MV_TINY
static int ice_master_take_name(int n)
{
    char list[256];
    char *p, *name;
    int idx;
    if (n < 0 || n >= ice_nfds) return -1;
    ice_cur = n;
    ice_fd = ice_fds[n];
    ice_on = 1;
    if (ice_targets(list, sizeof list)) return -1;
    p = list;
    idx = (int)strtol(p, &p, 10);
    (void)idx;
    while (*p == ' ') p++;
    while (*p && *p != ' ') p++;
    while (*p == ' ') p++;
    name = p;
    while (*p && *p != ' ' && *p != '\n' && *p != '\r') p++;
    *p = 0;
    if (name[0]) ice_master_set_name(n, name);
    return 0;
}
#endif

int ice_master_add(const char *spec)
{
#ifdef MV_TINY
    (void)spec;
    return -1;
#else
    int saved_fd = ice_fd;
    int saved_on = ice_on;
    int saved_n = ice_nfds;
    int saved_cur = ice_cur;
    int saved_fds[8];
    char saved_names[8][32];
    int rc, i;
    if (ice_nfds >= 8) return -1;
    for (i = 0; i < 8; i++) {
        saved_fds[i] = ice_fds[i];
        memcpy(saved_names[i], ice_names[i], sizeof saved_names[i]);
    }
    ice_fd = -1;
    ice_on = 0;
    rc = ice_master_connect(spec);
    if (rc) {
        ice_fd = saved_fd;
        ice_on = saved_on;
        ice_nfds = saved_n;
        ice_cur = saved_cur;
        for (i = 0; i < 8; i++) {
            ice_fds[i] = saved_fds[i];
            memcpy(ice_names[i], saved_names[i], sizeof ice_names[i]);
        }
        return -1;
    }
    for (i = 0; i < saved_n; i++) {
        ice_fds[i] = saved_fds[i];
        memcpy(ice_names[i], saved_names[i], sizeof ice_names[i]);
    }
    ice_fds[saved_n] = ice_fd;
    ice_nfds = saved_n + 1;
    ice_cur = saved_n;
    snprintf(ice_names[saved_n], sizeof ice_names[saved_n], "mimicVM%d", saved_n + 1);
    if (ice_master_take_name(saved_n)) {
        close(ice_fd);
        ice_fd = saved_fd;
        ice_on = saved_on;
        ice_nfds = saved_n;
        ice_cur = saved_cur;
        for (i = 0; i < 8; i++) {
            ice_fds[i] = saved_fds[i];
            memcpy(ice_names[i], saved_names[i], sizeof ice_names[i]);
        }
        return -1;
    }
    return 0;
#endif
}

int ice_master_select(int n)
{
#ifdef MV_TINY
    (void)n;
    return -1;
#else
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int got = 0;
    if (n < 0) return -1;
    if (n < ice_nfds) {
        ice_cur = n;
        ice_fd = ice_fds[n];
        ice_on = 1;
        /* Each attached mimicVM is one process with one core. */
        if (master_xchg(ICE_SELECT, 0, NULL, 0, &st, tmp, &got) == 0 && st == ICE_OK)
            return 0;
        return 0;
    }
    return -1;
#endif
}

void ice_master_set_name(int n, const char *name)
{
#ifdef MV_TINY
    (void)n;
    (void)name;
#else
    int i;
    if (n < 0 || n >= ice_nfds || !name || !*name) return;
    for (i = 0; name[i] && i < 31; i++) {
        unsigned char ch = (unsigned char)name[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= 'a' && ch <= 'z')))
            return;
        ice_names[n][i] = (char)ch;
    }
    ice_names[n][i] = 0;
#endif
}

const char *ice_master_name(int n)
{
#ifdef MV_TINY
    (void)n;
    return "mimicVM";
#else
    if (n < 0 || n >= ice_nfds || !ice_names[n][0]) return "mimicVM";
    return ice_names[n];
#endif
}

int ice_master_find(const char *name)
{
#ifdef MV_TINY
    (void)name;
    return -1;
#else
    int i;
    if (!name || !*name) return -1;
    for (i = 0; i < ice_nfds; i++) {
        if (strcasecmp(ice_names[i], name) == 0) return i;
    }
    return -1;
#endif
}

int ice_master_kill(int n)
{
#ifdef MV_TINY
    (void)n;
    return -1;
#else
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int got = 0;
    int i, keep;
    if (n < 0 || n >= ice_nfds) return -1;
    ice_fd = ice_fds[n];
    ice_on = 1;
    ice_cur = n;
    if (ice_fd >= 0)
        master_xchg(ICE_KILL, 0, NULL, 0, &st, tmp, &got);
    if (ice_fds[n] >= 0) close(ice_fds[n]);
    for (i = n; i + 1 < ice_nfds; i++) {
        ice_fds[i] = ice_fds[i + 1];
        memcpy(ice_names[i], ice_names[i + 1], sizeof ice_names[i]);
    }
    ice_nfds--;
    ice_fds[ice_nfds] = -1;
    ice_names[ice_nfds][0] = 0;
    if (ice_nfds < 1) {
        ice_fd = -1;
        ice_on = 0;
        ice_cur = 0;
        return 0;
    }
    keep = n < ice_nfds ? n : ice_nfds - 1;
    ice_cur = keep;
    ice_fd = ice_fds[keep];
    ice_on = 1;
    return 0;
#endif
}

int ice_master_drop(int n)
{
#ifdef MV_TINY
    (void)n;
    return -1;
#else
    int i, keep;
    if (n < 0 || n >= ice_nfds) return -1;
    if (ice_fds[n] >= 0) close(ice_fds[n]);
    for (i = n; i + 1 < ice_nfds; i++) {
        ice_fds[i] = ice_fds[i + 1];
        memcpy(ice_names[i], ice_names[i + 1], sizeof ice_names[i]);
    }
    ice_nfds--;
    ice_fds[ice_nfds] = -1;
    ice_names[ice_nfds][0] = 0;
    if (ice_nfds < 1) {
        ice_fd = -1;
        ice_on = 0;
        ice_cur = 0;
        return 0;
    }
    keep = n < ice_nfds ? n : ice_nfds - 1;
    ice_cur = keep;
    ice_fd = ice_fds[keep];
    ice_on = 1;
    return 0;
#endif
}

int ice_master_count(void)
{
#ifdef MV_TINY
    return ice_on ? 1 : 0;
#else
    return ice_nfds;
#endif
}

int ice_master_index(void)
{
#ifdef MV_TINY
    return 0;
#else
    return ice_cur;
#endif
}

void ice_master_rcvtimeo(int ms)
{
    struct timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
#ifdef MV_TINY
    if (ice_fd >= 0) setsockopt(ice_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
#else
    {
        int i;
        if (ice_fd >= 0) setsockopt(ice_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        for (i = 0; i < ice_nfds; i++) {
            if (ice_fds[i] >= 0)
                setsockopt(ice_fds[i], SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        }
    }
#endif
}

void ice_master_close(void)
{
#ifdef MV_TINY
    if (ice_fd >= 0) close(ice_fd);
    ice_fd = -1;
    ice_on = 0;
#else
    int i;
    for (i = 0; i < ice_nfds; i++) {
        if (ice_fds[i] >= 0) close(ice_fds[i]);
        ice_fds[i] = -1;
    }
    ice_nfds = 0;
    ice_fd = -1;
    ice_on = 0;
    for (i = 0; i < 8; i++) ice_names[i][0] = 0;
#endif
}

void ice_set_step_hook(void (*fn)(void))
{
#ifndef MV_TINY
    ice_step_hook = fn;
#else
    (void)fn;
#endif
}

void ice_set_idle_hook(void (*fn)(void))
{
#ifndef MV_TINY
    ice_idle_hook = fn;
#else
    (void)fn;
#endif
}

void ice_set_quit_hook(int (*fn)(void))
{
#ifndef MV_TINY
    ice_quit_hook = fn;
#else
    (void)fn;
#endif
}

void ice_set_go_hook(void (*fn)(void))
{
#ifndef MV_TINY
    ice_go_hook = fn;
#else
    (void)fn;
#endif
}

int ice_panel_xchg(const uint8_t *payload, int len, uint8_t *out, int *outn)
{
#ifdef MV_TINY
    (void)payload;
    (void)len;
    (void)out;
    (void)outn;
    return -1;
#else
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int got = 0;
    if (master_xchg(ICE_PANEL, 0, payload, len, &st, tmp, &got)) return -1;
    if (out && got > 0) memcpy(out, tmp, (size_t)got);
    if (outn) *outn = got;
    return st == ICE_OK ? 0 : -1;
#endif
}

void ice_set_extra(int (*fn)(uint8_t cmd, uint16_t addr, uint8_t *payload, int len,
                             uint8_t *out, int *outn, uint8_t *st))
{
#ifndef MV_TINY
    ice_extra = fn;
#else
    (void)fn;
#endif
}

int ice_master_on(void) { return ice_on; }

int ice_mem_read(uint16_t addr, uint8_t *buf, int n)
{
    int off = 0;
    while (off < n) {
        uint8_t st = ICE_ERR, tmp[ICE_MAX];
        int chunk = n - off;
        int got = 0;
        if (chunk > ICE_MAX) chunk = ICE_MAX;
        /* The request length is the byte count, and that many payload bytes follow. */
        {
            uint8_t zeros[ICE_MAX];
            memset(zeros, 0, (size_t)chunk);
            if (master_xchg(ICE_MEM_R, (uint16_t)(addr + off), zeros, chunk, &st, tmp, &got))
                return -1;
        }
        if (st != ICE_OK || got != chunk) return -1;
        memcpy(buf + off, tmp, (size_t)chunk);
        off += chunk;
    }
    return 0;
}

int ice_mem_write(uint16_t addr, const uint8_t *buf, int n)
{
    int off = 0;
    while (off < n) {
        uint8_t st = ICE_ERR, tmp[ICE_MAX];
        int chunk = n - off;
        int got = 0;
        if (chunk > ICE_MAX) chunk = ICE_MAX;
        if (master_xchg(ICE_MEM_W, (uint16_t)(addr + off), buf + off, chunk, &st, tmp, &got))
            return -1;
        if (st != ICE_OK) return -1;
        off += chunk;
    }
    return 0;
}

static void ice_note_cpu_text(const char *text)
{
    if (!text) return;
    if (strstr(text, "SP=") && !strstr(text, "DP="))
        cpu.model = CPU_6800;
    else if (strstr(text, "DP=") && cpu.model == CPU_6800)
        cpu.model = CPU_6809;
}

static void ice_sync_cpu(const char *regs)
{
    char list[256];
    char *line;
    char *save = NULL;
    if (ice_targets(list, (int)sizeof list) == 0) {
        for (line = strtok_r(list, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            int n = 0;
            char name[8];
            if (sscanf(line, "%d %7s", &n, name) != 2) continue;
            if (!strstr(line, "current")) continue;
            if (strcmp(name, "6800") == 0) cpu.model = CPU_6800;
            else if (strcmp(name, "6809") == 0) cpu.model = CPU_6809;
            else if (strcmp(name, "6309") == 0) cpu.model = CPU_6309;
            return;
        }
    }
    ice_note_cpu_text(regs);
}

int ice_regs_pull(void)
{
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int got = 0;
    if (master_xchg(ICE_REG_R, 0, NULL, 0, &st, tmp, &got)) return -1;
    if (st != ICE_OK) return -1;
    if (got < 0) got = 0;
    if (got >= ICE_MAX) got = ICE_MAX - 1;
    tmp[got] = 0;
    ice_sync_cpu((char *)tmp);
    reg_apply((char *)tmp, got);
    return 0;
}

int ice_regs_push(void)
{
    char text[ICE_MAX];
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int n = reg_format(text, ICE_MAX);
    int got = 0;
    if (n < 0) return -1;
    if (master_xchg(ICE_REG_W, 0, (uint8_t *)text, n, &st, tmp, &got)) return -1;
    if (st != ICE_OK) return -1;
    reg_apply((char *)tmp, got);
    return 0;
}

int ice_break_set(uint16_t addr)
{
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int got = 0;
    if (master_xchg(ICE_BRK_SET, addr, NULL, 0, &st, tmp, &got)) return -1;
    return st == ICE_OK ? 0 : -1;
}

int ice_break_clear(uint16_t addr)
{
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int got = 0;
    if (master_xchg(ICE_BRK_CLR, addr, NULL, 0, &st, tmp, &got)) return -1;
    return st == ICE_OK ? 0 : -1;
}

int ice_break_clear_all(void)
{
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int got = 0;
    /* Length 0xFFFF is clear-all. The request length is the hdr field. */
    if (master_xchg(ICE_BRK_CLR, 0, (const uint8_t *)"\xFF", 1, &st, tmp, &got)) return -1;
    return st == ICE_OK ? 0 : -1;
}

int ice_step(int count)
{
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int got = 0;
    if (count < 1) count = 1;
    if (master_xchg(ICE_STEP, (uint16_t)count, NULL, 0, &st, tmp, &got)) return -1;
    reg_apply((char *)tmp, got);
    return st;
}

#ifndef MV_TINY
static int send_frame(int fd, uint8_t cmd, uint16_t addr, const uint8_t *payload, int len)
{
    uint8_t hdr[5];
    if (fd < 0) return -1;
    if (len < 0) len = 0;
    if (len > ICE_MAX) return -1;
    hdr[0] = cmd;
    put16(hdr + 1, addr);
    put16(hdr + 3, (unsigned)len);
    if (write_full(fd, hdr, 5)) return -1;
    if (len && write_full(fd, payload, len)) return -1;
    return 0;
}

static int recv_any(int fd, uint8_t *cmd, uint8_t *st, uint8_t *out, int *outn)
{
    uint8_t rh[6];
    unsigned n;
    if (read_full(fd, rh, 6)) return -1;
    n = get16(rh + 4);
    if (n > ICE_MAX) return -1;
    if (n && read_full(fd, out, (int)n)) return -1;
    if (cmd) *cmd = rh[0];
    if (st) *st = rh[1];
    if (outn) *outn = (int)n;
    return 0;
}

static int recv_frame(int fd, uint8_t cmd, uint8_t *st, uint8_t *out, int *outn)
{
    uint8_t got = 0;
    if (recv_any(fd, &got, st, out, outn)) return -1;
    return got == cmd ? 0 : -1;
}
#endif

int ice_go(void)
{
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int got = 0;
#ifdef MV_TINY
    if (master_xchg(ICE_GO, 0, NULL, 0, &st, tmp, &got)) return -1;
    reg_apply((char *)tmp, got);
    return st;
#else
    int i, selected, pending;
    int running[8];
    uint8_t sel_st = ICE_ERR, sel_tmp[ICE_MAX];
    int sel_got = 0;
    void (*old)(int);

    /* One GO on the selected process is not enough when ACIAs are linked.
     * Every attached mimicVM has to run so the serial ports can exchange bytes. */
    if (ice_nfds < 1) {
        if (master_xchg(ICE_GO, 0, NULL, 0, &st, tmp, &got)) return -1;
        reg_apply((char *)tmp, got);
        return st;
    }
    selected = ice_cur;
    if (selected < 0 || selected >= ice_nfds) selected = 0;
    for (i = 0; i < ice_nfds; i++) {
        if (send_frame(ice_fds[i], ICE_GO, 0, NULL, 0)) return -1;
        running[i] = 1;
    }

    ice_sigint = 0;
    old = signal(SIGINT, ice_on_sigint);
    pending = ice_nfds;
    while (running[selected]) {
        struct pollfd pf[8];
        int map[8];
        int n = 0, pr;
        if (ice_sigint) {
            for (i = 0; i < ice_nfds; i++) {
                if (running[i]) send_frame(ice_fds[i], ICE_HALT, 0, NULL, 0);
            }
            ice_sigint = 0;
        }
        for (i = 0; i < ice_nfds; i++) {
            if (!running[i]) continue;
            pf[n].fd = ice_fds[i];
            pf[n].events = POLLIN;
            pf[n].revents = 0;
            map[n] = i;
            n++;
        }
        pr = poll(pf, (nfds_t)n, 50);
        if (pr < 0) {
            if (errno == EINTR) continue;
            signal(SIGINT, old);
            return -1;
        }
        /* Tick the panel only when no GO reply is waiting. A PANEL
         * exchange during a pending GO reply would steal that frame. */
        if (pr == 0 && ice_go_hook) ice_go_hook();
        for (i = 0; i < n; i++) {
            int idx = map[i];
            uint8_t rst = ICE_ERR, rtmp[ICE_MAX];
            int rgot = 0;
            if (!(pf[i].revents & POLLIN)) continue;
            if (recv_frame(ice_fds[idx], ICE_GO, &rst, rtmp, &rgot)) {
                signal(SIGINT, old);
                return -1;
            }
            running[idx] = 0;
            pending--;
            if (idx == selected) {
                sel_st = rst;
                sel_got = rgot;
                memcpy(sel_tmp, rtmp, (size_t)rgot);
            }
        }
    }
    for (i = 0; i < ice_nfds; i++) {
        if (running[i]) send_frame(ice_fds[i], ICE_HALT, 0, NULL, 0);
    }
    {
    int waits = 0;
    while (pending > 0) {
        struct pollfd pf[8];
        int map[8];
        int n = 0, pr;
        for (i = 0; i < ice_nfds; i++) {
            if (!running[i]) continue;
            pf[n].fd = ice_fds[i];
            pf[n].events = POLLIN;
            pf[n].revents = 0;
            map[n] = i;
            n++;
        }
        pr = poll(pf, (nfds_t)n, 200);
        if (pr < 0) {
            if (errno == EINTR) continue;
            signal(SIGINT, old);
            return -1;
        }
        if (pr == 0) {
            /* Keep HALT pending until every slave answers. Giving up
             * while one mimicVM is still in GO leaves a leftover reply
             * and the next SuperMon command reads the wrong frame. */
            if (++waits % 5 == 0) {
                for (i = 0; i < ice_nfds; i++) {
                    if (running[i]) send_frame(ice_fds[i], ICE_HALT, 0, NULL, 0);
                }
            }
            continue;
        }
        for (i = 0; i < n; i++) {
            int idx = map[i];
            uint8_t rcmd = 0, rst = ICE_ERR, rtmp[ICE_MAX];
            int rgot = 0;
            if (!(pf[i].revents & POLLIN)) continue;
            if (recv_any(ice_fds[idx], &rcmd, &rst, rtmp, &rgot)) {
                signal(SIGINT, old);
                return -1;
            }
            /* HALT during GO yields a GO reply. If GO already finished,
             * the GO reply is first and the HALT reply follows. */
            if (rcmd == ICE_GO) {
                running[idx] = 0;
                pending--;
            } else if (rcmd != ICE_HALT) {
                signal(SIGINT, old);
                return -1;
            }
        }
    }
    /* A GO or HALT reply can arrive after the wait loop. Leave the
     * stream empty so the next SELECT or REG_R is not a leftover frame. */
    for (i = 0; i < ice_nfds; i++) {
        int spins;
        for (spins = 0; spins < 10; spins++) {
            struct pollfd pf;
            pf.fd = ice_fds[i];
            pf.events = POLLIN;
            pf.revents = 0;
            if (poll(&pf, 1, spins == 0 ? 20 : 0) <= 0) break;
            if (pf.revents & POLLIN) {
                uint8_t rcmd = 0, rst = ICE_ERR, rtmp[ICE_MAX];
                int rgot = 0;
                if (recv_any(ice_fds[i], &rcmd, &rst, rtmp, &rgot)) {
                    signal(SIGINT, old);
                    return -1;
                }
            } else {
                break;
            }
        }
    }
    }
    signal(SIGINT, old);
    ice_fd = ice_fds[selected];
    ice_cur = selected;
    if (sel_got > 0) reg_apply((char *)sel_tmp, sel_got);
    return sel_st;
#endif
}

int ice_halt(void)
{
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int got = 0;
    if (master_xchg(ICE_HALT, 0, NULL, 0, &st, tmp, &got)) return -1;
    return 0;
}

int ice_reset(void)
{
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int got = 0;
    if (master_xchg(ICE_RESET, 0, NULL, 0, &st, tmp, &got)) return -1;
    reg_apply((char *)tmp, got);
    return st == ICE_OK ? 0 : -1;
}

int ice_irq(int which)
{
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int got = 0;
    if (which < 0 || which > 2) return -1;
    if (master_xchg(ICE_IRQ, (uint16_t)which, NULL, 0, &st, tmp, &got)) return -1;
    return st == ICE_OK ? 0 : -1;
}

int ice_targets(char *out, int cap)
{
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int got = 0;
    if (!out || cap < 1) return -1;
    out[0] = 0;
    if (master_xchg(ICE_TARGETS, 0, NULL, 0, &st, tmp, &got)) return -1;
    if (st != ICE_OK) return -1;
    if (got >= cap) got = cap - 1;
    memcpy(out, tmp, (size_t)got);
    out[got] = 0;
    return 0;
}

int ice_add_target(int model)
{
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    uint8_t payload = (uint8_t)model;
    int got = 0;
    if (master_xchg(ICE_ADD, 0, &payload, 1, &st, tmp, &got)) return -1;
    return st == ICE_OK ? 0 : -1;
}

int ice_set_name(const char *name)
{
#ifdef MV_TINY
    (void)name;
    return -1;
#else
    uint8_t st = ICE_ERR, tmp[ICE_MAX];
    int got = 0, n, i;
    if (!name || !*name) return -1;
    n = (int)strlen(name);
    if (n > 31) n = 31;
    for (i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)name[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= 'a' && ch <= 'z')))
            return -1;
    }
    if (master_xchg(ICE_NAME, 0, (const uint8_t *)name, n, &st, tmp, &got)) return -1;
    return st == ICE_OK ? 0 : -1;
#endif
}

int ice_load(uint16_t addr, const uint8_t *buf, int n)
{
    int off = 0;
    while (off < n) {
        uint8_t st = ICE_ERR, tmp[ICE_MAX];
        int chunk = n - off;
        int got = 0;
        if (chunk > ICE_MAX) chunk = ICE_MAX;
        if (master_xchg(ICE_LOAD, (uint16_t)(addr + off), buf + off, chunk, &st, tmp, &got))
            return -1;
        if (st != ICE_OK) return -1;
        off += chunk;
    }
    return 0;
}

static uint8_t hook_read(uint16_t addr)
{
    uint8_t b = 0;
    if (ice_mem_read(addr, &b, 1)) return 0;
    return b;
}

static void hook_write(uint16_t addr, uint8_t val)
{
    ice_mem_write(addr, &val, 1);
}

void ice_master_hooks(void)
{
    mem_read_hook = hook_read;
    mem_write_hook = hook_write;
}

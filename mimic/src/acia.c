/* acia.c — 6850 ACIA
 *
 * Control/Status at base+0, Data at base+1.
 * A terminal ACIA uses stdin/stdout. A linked ACIA uses a UNIX socket
 * or TCP so two mimicVM instances can wire their serial ports together.
 */

#include "acia.h"
#include "cpu.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <termios.h>
#include <unistd.h>

#define ACIA_MAX 2

enum { ACIA_TERM = 0, ACIA_LINK = 1 };

typedef struct {
    uint16_t base;
    uint8_t  ctrl;
    uint8_t  status;
    uint8_t  rxbuf;
    int      rx_full;
    int      tdre;
    int      kind;
    int      listen_fd;
    int      fd;
    int      used;
    char     spec[108];
    uint8_t  txq[1024];
    int      txn;
    int      esc;
} acia_t;

static acia_t acia[ACIA_MAX];
static int acia_n = 0;
static struct termios oldt;
static int term_raw = 0;
static int host_ready = 0;
static int host_tty = 0;
static int host_fd = STDIN_FILENO;
static int host_fd_owned = 0;
static int panel_on = 0;
static void (*panel_tx)(uint8_t);

static void set_raw(void)
{
    if (term_raw) return;
    if (!isatty(STDIN_FILENO)) return;
    struct termios t;
    tcgetattr(STDIN_FILENO, &oldt);
    t = oldt;
    cfmakeraw(&t);
    t.c_lflag &= ~(ECHO | ICANON);
    t.c_lflag |= ISIG;
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &t);
    term_raw = 1;
}

static void restore_term(void)
{
    /* A pipe is shared with SuperMon and the other mimicVM. Clearing
     * O_NONBLOCK here lets the still-running peer block in read()
     * and miss ICE HALT. SuperMon puts the pipe back to blocking
     * after every attached mimicVM has stopped. */
    host_ready = 0;
    if (host_fd_owned) {
        close(host_fd);
        host_fd = STDIN_FILENO;
        host_fd_owned = 0;
    }
    if (!term_raw) return;
    if (!isatty(STDIN_FILENO)) { term_raw = 0; return; }
    tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
    term_raw = 0;
}

static void set_nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static int link_listen_unix(const char *path)
{
    struct sockaddr_un un;
    int fd;
    if (!path || !*path || strlen(path) >= sizeof un.sun_path) return -1;
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    memset(&un, 0, sizeof un);
    un.sun_family = AF_UNIX;
    memcpy(un.sun_path, path, strlen(path) + 1);
    if (bind(fd, (struct sockaddr *)&un, sizeof un) || listen(fd, 1)) {
        close(fd);
        return -1;
    }
    set_nonblock(fd);
    return fd;
}

static int link_connect_unix(const char *path)
{
    struct sockaddr_un un;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    memset(&un, 0, sizeof un);
    un.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof un.sun_path) { close(fd); return -1; }
    memcpy(un.sun_path, path, strlen(path) + 1);
    if (connect(fd, (struct sockaddr *)&un, sizeof un)) {
        close(fd);
        return -1;
    }
    set_nonblock(fd);
    return fd;
}

static int link_listen_tcp(int port)
{
    struct sockaddr_in in;
    int fd, on = 1;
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
    set_nonblock(fd);
    return fd;
}

static int link_connect_tcp(const char *host, int port)
{
    struct sockaddr_in in;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    memset(&in, 0, sizeof in);
    in.sin_family = AF_INET;
    in.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &in.sin_addr) != 1) { close(fd); return -1; }
    if (connect(fd, (struct sockaddr *)&in, sizeof in)) { close(fd); return -1; }
    set_nonblock(fd);
    return fd;
}

static int link_open(acia_t *a)
{
    const char *spec = a->spec;
    if (strncmp(spec, "unix:", 5) == 0) {
        const char *path = spec + 5;
        a->listen_fd = link_listen_unix(path);
        if (a->listen_fd >= 0) return 0;
        a->fd = link_connect_unix(path);
        if (a->fd >= 0) return 0;
        /* A leftover socket from a crashed peer is not a live listener. */
        unlink(path);
        a->listen_fd = link_listen_unix(path);
        return a->listen_fd >= 0 ? 0 : -1;
    }
    if (strncmp(spec, "tcp:", 4) == 0) {
        const char *p = spec + 4;
        const char *colon = strrchr(p, ':');
        if (colon) {
            char host[128];
            size_t n = (size_t)(colon - p);
            int port;
            if (n >= sizeof host) return -1;
            memcpy(host, p, n);
            host[n] = 0;
            port = atoi(colon + 1);
            a->fd = link_connect_tcp(host, port);
            return a->fd >= 0 ? 0 : -1;
        } else {
            int port = atoi(p);
            a->listen_fd = link_listen_tcp(port);
            return a->listen_fd >= 0 ? 0 : -1;
        }
    }
    return -1;
}

static void link_accept(acia_t *a)
{
    int fd;
    if (a->fd >= 0 || a->listen_fd < 0) return;
    fd = accept(a->listen_fd, NULL, NULL);
    if (fd < 0) return;
    set_nonblock(fd);
    a->fd = fd;
}

static void link_flush(acia_t *a)
{
    while (a->fd >= 0 && a->txn > 0) {
        ssize_t n = write(a->fd, a->txq, (size_t)a->txn);
        if (n > 0) {
            if (n < a->txn) memmove(a->txq, a->txq + n, (size_t)(a->txn - n));
            a->txn -= (int)n;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return;
        } else {
            close(a->fd);
            a->fd = -1;
            return;
        }
    }
}

static void link_enqueue(acia_t *a, uint8_t val)
{
    if (a->txn < (int)sizeof a->txq) a->txq[a->txn++] = val;
}

/* Linked ACIAs keep a raw byte stream. 0xFF is escaped as FF FF.
 * FF 01 is a serial BREAK, which the peer reports as a framing error. */
static void link_queue(acia_t *a, uint8_t val)
{
    link_accept(a);
    if (val == 0xFF) {
        link_enqueue(a, 0xFF);
        link_enqueue(a, 0xFF);
    } else {
        link_enqueue(a, val);
    }
    link_flush(a);
}

static void link_deliver(acia_t *a, uint8_t ch)
{
    a->status &= (uint8_t)~0x10;
    if (a->rx_full) {
        a->status |= 0x20;
        return;
    }
    a->rxbuf = ch;
    a->rx_full = 1;
    a->status |= 0x01;
}

static void link_deliver_break(acia_t *a)
{
    a->status |= 0x10;
    if (!a->rx_full) {
        a->rxbuf = 0;
        a->rx_full = 1;
        a->status |= 0x01;
    }
}

static void link_poll(acia_t *a)
{
    unsigned char ch;
    ssize_t n;
    link_accept(a);
    link_flush(a);
    if (a->fd < 0) return;
    if (a->rx_full && !a->esc) return;
    n = read(a->fd, &ch, 1);
    if (n == 1) {
        if (a->esc) {
            a->esc = 0;
            if (ch == 0xFF) link_deliver(a, 0xFF);
            else if (ch == 0x01) link_deliver_break(a);
            else link_deliver(a, ch);
        } else if (ch == 0xFF) {
            a->esc = 1;
        } else {
            link_deliver(a, ch);
        }
    } else if (n == 0) {
        close(a->fd);
        a->fd = -1;
        a->esc = 0;
    }
}

static acia_t *acia_of(uint16_t off_base_unused)
{
    (void)off_base_unused;
    return acia_n ? &acia[0] : NULL;
}

static int acia_tx_irq_en(const acia_t *a)
{
    /* Control bits 5-6 = 01: RTS low, transmitter interrupt enabled. */
    return (a->ctrl & 0x60) == 0x20;
}

static int acia_irq_i(const acia_t *a)
{
    if ((a->ctrl & 0x80) && a->rx_full) return 1;
    if (acia_tx_irq_en(a) && a->tdre) return 1;
    return 0;
}

static uint8_t acia_read_i(acia_t *a, uint16_t off)
{
    if (!a) return 0xFF;
    if (off == 0) {
        uint8_t s = a->status;
        if (a->rx_full) s |= 0x01;
        if (a->tdre) s |= 0x02;
        else s &= (uint8_t)~0x02;
        if (acia_irq_i(a)) s |= 0x80;
        else s &= (uint8_t)~0x80;
        return s;
    }
    if (a->rx_full) {
        a->rx_full = 0;
        a->status &= (uint8_t)~0x01;
        return a->rxbuf;
    }
    return 0;
}

static void acia_write_i(acia_t *a, uint16_t off, uint8_t val)
{
    if (!a) return;
    if (off == 0) {
        a->ctrl = val;
        if ((val & 0x03) == 0x03) {
            a->rx_full = 0;
            a->tdre = 1;
            a->status = 0x02;
            a->esc = 0;
        }
    } else {
        if (a->kind == ACIA_LINK) {
            /* Hold bytes until the peer connects. EXBUG prints its banner
             * as soon as the EXORciser starts, which can be before the
             * EXORterm ACIA has opened the same UNIX path. */
            link_queue(a, val);
        } else if (panel_on && panel_tx) {
            panel_tx(val);
        } else {
            putchar(val);
            fflush(stdout);
        }
        /* TDRE drops until the next poll so a TX interrupt is an edge,
         * not a stuck level that would re-enter the handler forever. */
        a->tdre = 0;
        a->status &= (uint8_t)~0x02;
    }
}

static uint8_t read0(uint16_t off) { return acia_read_i(&acia[0], off); }
static void write0(uint16_t off, uint8_t val) { acia_write_i(&acia[0], off, val); }
static uint8_t read1(uint16_t off) { return acia_read_i(&acia[1], off); }
static void write1(uint16_t off, uint8_t val) { acia_write_i(&acia[1], off, val); }

int acia_attach(uint16_t base, const char *link)
{
    acia_t *a;
    int slot;
    if (acia_n >= ACIA_MAX) return -1;
    slot = acia_n++;
    a = &acia[slot];
    memset(a, 0, sizeof *a);
    a->base = base;
    a->status = 0x02;
    a->tdre = 1;
    a->listen_fd = -1;
    a->fd = -1;
    a->used = 1;
    if (!link || !*link || strcmp(link, "term") == 0) {
        a->kind = ACIA_TERM;
    } else {
        a->kind = ACIA_LINK;
        snprintf(a->spec, sizeof a->spec, "%s", link);
        if (link_open(a)) {
            acia_n--;
            return -1;
        }
    }
    if (slot == 0) cpu_register_device(base, read0, write0);
    else cpu_register_device(base, read1, write1);
    return 0;
}

void acia_init(uint16_t base)
{
    acia_n = 0;
    memset(acia, 0, sizeof acia);
    acia_attach(base, "term");
}

uint8_t acia_read(uint16_t off)
{
    return acia_read_i(acia_of(off), off);
}

void acia_write(uint16_t off, uint8_t val)
{
    acia_write_i(acia_of(off), off, val);
}

void acia_prep_host_input(void)
{
    if (!host_ready) {
        host_tty = isatty(STDIN_FILENO) ? 1 : 0;
        set_raw();
        host_fd = STDIN_FILENO;
        host_fd_owned = 0;
        /* A PTY shares one file description for stdin and stdout.
         * O_NONBLOCK on that description makes paint writes partial and
         * tears the host screen. Read keys from a second open instead. */
        if (host_tty) {
            const char *name = ttyname(STDIN_FILENO);
            int fd = name ? open(name, O_RDONLY | O_NOCTTY) : -1;
            if (fd < 0) fd = open("/dev/tty", O_RDONLY | O_NOCTTY);
            if (fd >= 0) {
                host_fd = fd;
                host_fd_owned = 1;
            }
        }
        host_ready = 1;
    }
    /* Re-assert nonblocking on every poll. A blocking keyboard read stalls
     * the machine loop, ICE attach, and a linked peer. Leave a shared TTY
     * stdout blocking so a paint frame is written whole. */
    if (host_fd_owned || !host_tty) set_nonblock(host_fd);
}

int acia_host_read(void)
{
    unsigned char ch;
    ssize_t n;

    acia_prep_host_input();
    n = read(host_fd, &ch, 1);
    if (n == 1) return ch;
    return -1;
}

void acia_stdin_block(void)
{
    int fl;
    if (isatty(STDIN_FILENO)) return;
    fl = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (fl >= 0) fcntl(STDIN_FILENO, F_SETFL, fl & ~O_NONBLOCK);
}

void acia_tx_ready(void)
{
    int i;
    for (i = 0; i < acia_n; i++) acia[i].tdre = 1;
}

void acia_poll_input(void)
{
    int i;
    int need_term = 0;
    for (i = 0; i < acia_n; i++) {
        acia[i].tdre = 1;
        if (acia[i].kind == ACIA_LINK) link_poll(&acia[i]);
        else need_term = 1;
    }
    if (!need_term) return;
    if (panel_on) return;
    /* Leave host bytes queued until the 6850 receive register is free.
     * A pipe can deliver a whole command at once; dropping the tail
     * would make EXBUG and MDOS see only the first character. */
    for (i = 0; i < acia_n; i++) {
        if (acia[i].kind == ACIA_TERM && acia[i].rx_full) return;
    }
    int got = acia_host_read();
    if (got >= 0) {
        unsigned char ch = (unsigned char)got;
        for (i = 0; i < acia_n; i++) {
            if (acia[i].kind == ACIA_TERM && !acia[i].rx_full) {
                acia[i].rxbuf = ch;
                acia[i].rx_full = 1;
                acia[i].status = (uint8_t)((acia[i].status | 0x01) & (uint8_t)~0x10);
                break;
            }
        }
    }
}

void acia_end_run(void)
{
    restore_term();
}

int acia_present(void)
{
    return acia_n > 0;
}

int acia_irq(void)
{
    int i;
    for (i = 0; i < acia_n; i++) {
        if (acia_irq_i(&acia[i])) return 1;
    }
    return 0;
}

int acia_is_term(void)
{
    int i;
    for (i = 0; i < acia_n; i++) {
        if (acia[i].kind == ACIA_TERM) return 1;
    }
    return 0;
}

int acia_rx_idle(void)
{
    if (acia_n < 1) return 0;
    return !acia[0].rx_full;
}

void acia_set_panel(int on, void (*tx)(uint8_t))
{
    panel_on = on ? 1 : 0;
    panel_tx = tx;
}

int acia_rx_push(uint8_t ch)
{
    if (acia_n < 1 || acia[0].rx_full) return 0;
    acia[0].rxbuf = ch;
    acia[0].rx_full = 1;
    acia[0].status = (uint8_t)((acia[0].status | 0x01) & (uint8_t)~0x10);
    return 1;
}

void acia_send_break(void)
{
    int i;
    for (i = 0; i < acia_n; i++) {
        if (acia[i].kind == ACIA_LINK) {
            link_accept(&acia[i]);
            link_enqueue(&acia[i], 0xFF);
            link_enqueue(&acia[i], 0x01);
            link_flush(&acia[i]);
            return;
        }
    }
}

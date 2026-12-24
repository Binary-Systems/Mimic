/* ice.h — mimicVM in-circuit emulator stream (SS-MV / SS-MON).
 * One framing for stdio, a UNIX socket, and TCP. See docs/ice.md.
 */

#ifndef MIMIC09_ICE_H
#define MIMIC09_ICE_H

#include <stdint.h>

enum {
    ICE_MEM_R = 1,
    ICE_MEM_W = 2,
    ICE_REG_R = 3,
    ICE_REG_W = 4,
    ICE_BRK_SET = 5,
    ICE_BRK_CLR = 6,
    ICE_STEP = 7,
    ICE_GO = 8,
    ICE_HALT = 9,
    ICE_RESET = 10,
    ICE_LOAD = 11,
    ICE_TARGETS = 12,
    ICE_SELECT = 13,
    ICE_ADD = 14,
    ICE_KILL = 15,
    ICE_NAME = 16,
    ICE_PANEL = 17,
    ICE_IRQ = 18
};

enum {
    ICE_OK = 0,
    ICE_ERR = 1,
    ICE_HALTED = 2,
    ICE_BREAK = 3
};

/* Slave. spec is "stdio", "unix:PATH", or "tcp:PORT" / "tcp:HOST:PORT".
 * Returns 0 when the master disconnects. */
int ice_slave_serve(const char *spec);
/* Standalone run: listen, accept without blocking, serve one master.
 * ice_slave_serve_fd returns 1 when the master sent KILL. */
int ice_slave_listen(const char *spec);
int ice_slave_accept(void);
int ice_slave_serve_fd(int fd);
void ice_slave_unlisten(const char *path);

/* Master, used by Mimic SuperMon. */
int ice_master_connect(const char *spec);
int ice_master_add(const char *spec);
void ice_master_rcvtimeo(int ms);
int ice_master_select(int n);
int ice_master_count(void);
int ice_master_index(void);
void ice_master_set_name(int n, const char *name);
const char *ice_master_name(int n);
int ice_master_find(const char *name);
int ice_master_kill(int n);
int ice_master_drop(int n);
int ice_master_on(void);
void ice_master_hooks(void);
void ice_master_close(void);

/* Slave hook run before each STEP/GO instruction. */
void ice_set_step_hook(void (*fn)(void));
/* Slave hook while waiting for the next ICE command. */
void ice_set_idle_hook(void (*fn)(void));
/* Slave hook after idle. Non-zero ends the ICE serve so the VM can exit. */
void ice_set_quit_hook(int (*fn)(void));
/* Master hook while GO is waiting. SuperMon uses this for the PIA panel. */
void ice_set_go_hook(void (*fn)(void));
int ice_panel_xchg(const uint8_t *payload, int len, uint8_t *out, int *outn);
/* Extra slave commands 12..16. Return 0 if handled. */
void ice_set_extra(int (*fn)(uint8_t cmd, uint16_t addr, uint8_t *payload, int len,
                             uint8_t *out, int *outn, uint8_t *st));

int ice_mem_read(uint16_t addr, uint8_t *buf, int n);
int ice_mem_write(uint16_t addr, const uint8_t *buf, int n);
int ice_regs_pull(void);
int ice_regs_push(void);
int ice_break_set(uint16_t addr);
int ice_break_clear(uint16_t addr);
int ice_break_clear_all(void);
int ice_step(int count);
int ice_go(void);
int ice_halt(void);
int ice_reset(void);
/* which: 0 IRQ, 1 FIRQ, 2 NMI. */
int ice_irq(int which);
int ice_load(uint16_t addr, const uint8_t *buf, int n);
int ice_targets(char *out, int cap);
int ice_add_target(int model);
int ice_set_name(const char *name);

#endif

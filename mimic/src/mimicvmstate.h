/* mimicvmstate.h — single-CPU mimicVM keeps writable state off the data segment.
 * The page is mapped at a fixed address so the binary has no __DATA.
 * Included from cpu.h only when MV_TINY is set.
 */
#ifndef MIMIC09_MVSTATE_H
#define MIMIC09_MVSTATE_H

#include <stdint.h>

typedef struct mv_state {
    uint32_t magic;
    cpu_t cpu_s;
    uint8_t *memory_s;
    uint8_t (*mem_read_hook_s)(uint16_t);
    void (*mem_write_hook_s)(uint16_t, uint8_t);
    uint8_t *bp_exec_s;
    uint8_t *bp_watch_s;
    uint8_t (*dev_read_s[4])(uint16_t);
    void (*dev_write_s[4])(uint16_t, uint8_t);
    uint16_t dev_base_s[4];
    int dev_count_s;
    int irq_line_s, firq_line_s, nmi_edge_s;
    int halt_line_s, sync_wait_s, sync_waiting_s;
    uint8_t dp_reg_s;
    int ea_do_indirect_s;
    uint8_t known_6309_s;
    int ice_fd_s, ice_listen_s, ice_on_s;
    int trap_code_s, ice_stdio_s;
} mv_state;

#define MV_STATE ((mv_state *)(uintptr_t)0x600000000ULL)
#define MV_MAGIC 0x4D565354u

void mv_state_map(void);

#endif

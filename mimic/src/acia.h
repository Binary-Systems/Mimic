/* acia.h — 6850 ACIA emulation */

#ifndef MIMIC09_ACIA_H
#define MIMIC09_ACIA_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void acia_init(uint16_t base);
/* link is NULL or "term" for the host terminal, otherwise
 * unix:PATH, tcp:PORT, or tcp:HOST:PORT. The first opener of a
 * unix path listens; the peer connects. Bytes written to one ACIA
 * arrive as receive data on the other. */
int acia_attach(uint16_t base, const char *link);
uint8_t acia_read(uint16_t off);
void acia_write(uint16_t off, uint8_t val);

/* Terminal / input helpers for use during G runs (safe to call even without ACIA) */
void acia_poll_input(void);
/* Restore TDRE after a transmit. Cheap enough to call every instruction. */
void acia_tx_ready(void);
void acia_prep_host_input(void);
/* Read one host key. Returns the byte, or -1 when none is ready. */
int acia_host_read(void);
void acia_stdin_block(void);
void acia_end_run(void);
int acia_present(void);
int acia_irq(void);
int acia_is_term(void);
/* Push one received byte into the console ACIA when its receive
 * register is empty. Used to boot MDOS without a typed command. */
int acia_rx_idle(void);
int acia_rx_push(uint8_t ch);
/* Send a serial BREAK on the linked ACIA. The peer sees a framing
 * error, which is what EXORterm BREAK and MDOS .CKBRK use. */
void acia_send_break(void);
/* Panel owns the host keyboard and display. Term TX goes to fn. */
void acia_set_panel(int on, void (*tx)(uint8_t));

#ifdef __cplusplus
}
#endif
#endif

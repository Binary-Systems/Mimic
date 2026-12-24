/* oki.h — optional OKI MSM5205 Real Voice board for full mimicVM. */

#ifndef MIMIC_OKI_H
#define MIMIC_OKI_H

#include <stdint.h>

/* Map the BSI Real Voice board. pia_base is PIA1, default $8400.
 * Digitized MSM5205 bytes are not Votrax phonemes. */
int oki_attach(uint16_t pia_base);
int oki_present(void);
void oki_poll(void);
void oki_done(void);
uint16_t oki_acia_base(void);
uint16_t oki_pia_base(void);
void oki_set_log(int on);
int oki_nport(void);
uint16_t oki_port_addr(int port);
void oki_port_state(int port, uint8_t *ddr, uint8_t *level, uint8_t *in);
void oki_pin_in(int port, int bit, int level);
void oki_pulse_ca1(int pia);
int oki_c2_out(int pia, int side, int *level);

#endif

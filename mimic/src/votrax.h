/* votrax.h — optional Votrax Speech-PAC / SC-01 board for full mimicVM. */

#ifndef MIMIC_VOTRAX_H
#define MIMIC_VOTRAX_H

#include <stdint.h>

/* Map the BSI speech board. pia_base is PIA1, default $8400.
 * Speech-PAC phonemes are PIA1B at pia_base+1. */
int votrax_attach(uint16_t pia_base);
int votrax_present(void);
void votrax_poll(void);
void votrax_done(void);
uint16_t votrax_acia_base(void);
uint16_t votrax_pia_base(void);
/* If $FFFE is empty, mirror a D000 or E800 PROM into the vector page. */
void votrax_map_rom(void);
void votrax_set_log(int on);
/* Panel access to the BSI PIAs. Port 0 is PIA1A. */
int votrax_nport(void);
uint16_t votrax_port_addr(int port);
void votrax_port_state(int port, uint8_t *ddr, uint8_t *level, uint8_t *in);
void votrax_pin_in(int port, int bit, int level);
void votrax_pulse_ca1(int pia);
int votrax_c2_out(int pia, int side, int *level);

#endif

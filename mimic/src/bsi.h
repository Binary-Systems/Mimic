/* bsi.h — Binary Systems PIA board pins for the SuperMon panel.
 * The TUI lives in SuperMon. This is the mimicVM hardware side. */

#ifndef MIMIC_BSI_H
#define MIMIC_BSI_H

#include <stdint.h>

/* Attach a BSI board when Votrax or OKI has not already mapped the PIAs.
 * pia_base defaults to $8400. WINTEK images use $1280. */
int bsi_attach(uint16_t pia_base);
int bsi_present(void);
void bsi_poll(void);
void bsi_done(void);
void bsi_map_rom(void);
uint16_t bsi_acia_base(void);
uint16_t bsi_pia_base(void);

int bsi_nport(void);
uint16_t bsi_port_addr(int port);
void bsi_port_state(int port, uint8_t *ddr, uint8_t *level, uint8_t *in);
void bsi_pin_in(int port, int bit, int level);
void bsi_pulse_ca1(int pia);
int bsi_c2_out(int pia, int side, int *level);

/* Capture ACIA display bytes for the SuperMon panel. */
void bsi_capture(int on);
int bsi_display(char *out, int cap);

/* ICE_PANEL payload. Returns 0 on success. */
int bsi_ice(uint8_t *payload, int len, uint8_t *out, int *outn);

#endif

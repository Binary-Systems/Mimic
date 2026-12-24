/* panel.h — SuperMon PIA panel for Mac Terminal, xterm, and GIGI. */

#ifndef MIMIC_PANEL_H
#define MIMIC_PANEL_H

/* Live panel while the selected mimicVM is in GO. Q or Ctrl-C returns. */
void panel_run(void);

/* Headless snapshot for a pipe or a script. */
void panel_dump(void);

/* Called from ice_go while the panel owns the glass. */
void panel_tick(void);

int panel_live(void);

#endif

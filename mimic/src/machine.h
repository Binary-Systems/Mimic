/* machine.h — optional mimicVM machines. Not linked into mimicVM-tiny. */

#ifndef MIMIC09_MACHINE_H
#define MIMIC09_MACHINE_H

#include "cpu.h"

enum {
    MACH_NONE = 0,
    MACH_EXORCISER,
    MACH_EXORTERM,
    MACH_COCO,   /* --CoCo: Color Computer 3, VM name CoCo3 */
    MACH_COCO1,
    MACH_COCO2,
    MACH_COCO3,
    MACH_DRAGON,
    MACH_APF
};

int machine_is_coco(int kind);

/* romdir NULL uses MIMIC_ROMS, ~/.mimic/roms, then ./roms.
 * disk is an EXORciser .dsk/.IMD or host directory, a CoCo or Dragon
 * .dsk image, or an APF APD image. */
int machine_config(int kind, const char *romdir, const char *disk);
int machine_kind(void);
uint16_t machine_acia_base(void);
void machine_before_step(void);
void machine_poll(void);
void machine_idle(void);
int machine_quit_requested(void);
void machine_paint(void);
void machine_done(void);
int machine_wants_console_acia(void);
/* After EXBUG is waiting for a console character, feed the MDOS boot
 * command. 6809 uses CR and MDOS. 6800 uses MAID then E800;G. */
void machine_set_boot_mdos(int on);

#endif

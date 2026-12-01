/*
 * runtime16.h - host surface the lifted Traders code calls into.
 *
 * The lifter emits three escape hatches: software interrupts (int_handler and
 * the named INT 10h/16h/21h/33h entries), port I/O, and address-indirect
 * calls (recomp_dispatch, generated in gen/recomp_dispatch.c). DOS, BIOS and
 * VGA come from pcrecomp's runtime/recomp16 (dos_compat.c, hal/, platform/);
 * src/host/ supplies the Traders-specific rest.
 */
#ifndef TRAD_RUNTIME16_H
#define TRAD_RUNTIME16_H

#include "recomp/cpu.h"
#include "recomp/dos_compat.h"   /* dos_int21, bios_int10/16, mouse_int33,
                                    int_handler, port_in8/out8 */

/* A word port access covers port and port+1. */
uint16_t port_in16(CPU *cpu, uint16_t port);
void     port_out16(CPU *cpu, uint16_t port, uint16_t val);

/* LAR/LSL in real mode are #UD; only reached by data decoded as code. */
int cpu_lar(CPU *cpu, uint16_t sel, uint32_t *out);

/* address-indirect call/jmp dispatch (generated). seg is a run-time segment
 * (includes LOAD_SEG); 1 = dispatched. */
int  recomp_dispatch(CPU *cpu, unsigned seg, unsigned off);
void dispatch_near(CPU *cpu, unsigned seg, unsigned off);   /* 2-byte frame */
void dispatch_far(CPU *cpu, unsigned seg, unsigned off);    /* 4-byte frame */
void recomp_dump_misses(const char *path);
/* A dispatch target that is not lifted code (host: src/host/main.c). Runs
 * known machine-code thunks -- Borland int86's `push bp; int nn; pop bp; retf`
 * built on the stack -- and returns 1, or 0 if it does not know the bytes. */
int  host_dispatch_fallback(CPU *cpu, unsigned seg, unsigned off);

/* divide-by-zero from lifted code */
void recomp_div0(const char *kind);

/* boot: load T.EXE at LOAD_SEG with relocations, build PSP + environment */
int trad_load_image(CPU *cpu, const char *path, uint16_t load_seg);

#endif

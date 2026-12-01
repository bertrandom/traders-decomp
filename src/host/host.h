/* host.h - pieces of the Traders host shared between its files.
 *
 * dos_host.c is the machine (DOS, interrupts, loader), shared by the front
 * ends: main.c (desktop, SDL) and the Analogue Pocket firmware
 * (../traders-pocket/firmware/pocket.c). A front end provides host_us() and
 * host_on_exit(), the VGA and audio port hooks, and calls host_poll_irqs()
 * from the RECOMP_TICK poll. */
#ifndef TRAD_HOST_H
#define TRAD_HOST_H

#include "recomp/cpu.h"
#include "recomp/dos_compat.h"

/* dos_host.c */
extern DosState g_dos;
extern CPU *g_cpu;
extern char g_cmdtail[128];          /* the DOS command tail, " VGA BEEPER" */
extern unsigned long g_spk_writes, g_int8_count, g_fx_ticks, g_fx_calls;
int  host_boot(CPU *cpu, const char *exe, const char *fx_exe);
/* SHOWFILM.EXE with EXEPACK removed, which T.EXE EXECs for the intro (its
 * lift is gen_sf/sf_*); NULL: the EXEC fails and the game goes on without. */
extern const char *g_showfilm_path;
/* asked at the EXEC: nonzero skips the film as if it had played (NULL: never) */
extern int (*g_film_skip)(void);
void host_poll_irqs(CPU *cpu);
void host_key(uint8_t sc, uint8_t ascii, int down);
void scancode_push(uint8_t sc);

/* the front end */
uint64_t host_us(void);              /* monotonic microseconds */
void host_on_exit(CPU *cpu);         /* the game quit to DOS */

/* vga.c: planar VGA (Mode X) */
int  vga_unchained(void);
int  vga_port_out(uint16_t port, uint8_t val);
int  vga_port_in(uint16_t port, uint8_t *val);
void vga_mode_set(uint8_t mode);
void vga_attr_set(uint8_t reg, uint8_t val);   /* INT 10h/1000h: attribute palette register */
void vga_compose(CPU *cpu, uint8_t *out);   /* 320x200 indices */
uint32_t *vga_planes(void);          /* the four planes interleaved: 64K words */
int  vga_plain_writes(void);         /* planar, write mode 0, Bit Mask FF: a write is a plain store */

/* crt_native.c */
uint32_t pp_decrunch(CPU *cpu, uint32_t end, uint32_t dst, uint32_t eff);   /* linear addresses */
#ifdef TRAD_NATIVE_CHECK
void native_check(CPU *cpu, void (*native)(CPU *), void (*lifted)(CPU *), const char *name);
void native_check_scratch(CPU *cpu, void (*native)(CPU *), void (*lifted)(CPU *), const char *name, int scratch_axdx);
#endif

/* audio.c: AdLib (OPL2) and output */
void audio_init(int want_device);
void audio_close(void);
void audio_pump(void);
void audio_set_mute(int on);          /* silence the output (desktop) */
int  audio_port_out(uint16_t port, uint8_t val);
int  audio_port_in(uint16_t port, uint8_t *val);

#endif

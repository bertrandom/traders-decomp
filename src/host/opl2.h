/* opl2.h - a YM3812 (OPL2 / AdLib) emulator for the Traders host. */
#ifndef TRAD_OPL2_H
#define TRAD_OPL2_H

#include <stdint.h>

#define OPL2_RATE 49716          /* the chip's own sample rate: 14.31818 MHz / 288 */

void    opl2_reset(void);
void    opl2_write_index(uint8_t reg);       /* port 388h */
void    opl2_write_data(uint8_t val);        /* port 389h */
uint8_t opl2_read_status(void);              /* port 388h */
/* Advance the chip's timers by `us` microseconds of guest time. */
void    opl2_tick_us(double us);
/* Render `n` mono samples at OPL2_RATE. */
void    opl2_render(int16_t *out, int n);

#endif

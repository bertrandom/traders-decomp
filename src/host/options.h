/*
 * options.h - the desktop build's Options panel (the backtick key, `).
 *
 * A panel drawn over the game in the window; while it is open the game is
 * stopped (its clock too: host_us leaves the time out) and every key goes to
 * the panel. The choices are kept in work/options.cfg (TRAD_OPTIONS=path).
 */
#ifndef TRAD_OPTIONS_H
#define TRAD_OPTIONS_H
#include <stdint.h>

void options_load(const char *gamedir);   /* the options file; FONTS.PP from gamedir */
int  options_is_open(void);
/* an XT make/break code (the window's keys and TRAD_KEYS both): 1 when the
 * panel took it, so the game must not see it */
int  options_key(uint8_t code);
/* the panel, over the picture: renderer an SDL_Renderer*, pic the
 * picture's SDL_Rect in the renderer's pixels */
void options_draw(void *renderer, const void *pic);

/* the options */
int  options_skip_intro(void);       /* dos_host.c g_film_skip */
/* Alternate Keys: a key's XT make/break code as the game should get it (in
 * play, with the option on: WASD, the Shifts); *ascii set when it changes */
uint8_t options_map_key(uint8_t code, uint8_t *ascii);
int  options_mute_paused(void);       /* silence while the game is paused (P) */

#endif

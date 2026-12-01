/*
 * sdl_platform.h - SDL2 Platform Layer
 *
 * Provides the window, rendering, input polling, and audio output
 * that connects the HAL to the actual display/input hardware.
 *
 * Part of the Civ Recomp project (sp00nznet/civ)
 */

#ifndef CIV_SDL_PLATFORM_H
#define CIV_SDL_PLATFORM_H

#include "recomp/cpu.h"
#include "recomp/dos_compat.h"

#define WINDOW_SCALE 3  /* 320x240 * 3 = 960x720: 4:3, as on a VGA monitor */

typedef struct {
    void *window;       /* SDL_Window* */
    void *renderer;     /* SDL_Renderer* */
    void *tex_vga;      /* SDL_Texture* for VGA mode 13h (320x200) */
    void *tex_text;     /* SDL_Texture* for text mode (640x200) */
    int   scale;
    int   running;
    int   fullscreen;
    int   last_mode;    /* Track mode changes for texture switching */
    void *tex_up;       /* SDL_Texture* target: the picture enlarged by whole numbers */
    int   up_w, up_h;   /* its size; 0 when the renderer has no target textures */
    int   square;       /* TRAD_SQUARE: square pixels (16:10) instead of 4:3 */
    char  shot[512];    /* non-empty: save the next frame as drawn in the window (BMP) */
    /* drawn over the picture (the front end's panels): the SDL_Renderer*, the
     * picture's SDL_Rect* in the renderer's pixels */
    void (*overlay)(void *renderer, const void *pic);
} Platform;

/* Initialize SDL2 window and renderer */
int platform_init(Platform *plat, int scale);

/* Shut down SDL2 */
void platform_shutdown(Platform *plat);

/* Process SDL events (keyboard, mouse, window) */
void platform_poll_events(Platform *plat, DosState *dos);

/* Render VGA framebuffer to screen */
void platform_render(Platform *plat, const CPU *cpu, const DosState *dos);

/* Get current time in milliseconds */
uint64_t platform_get_ticks(void);

/* SDL scancode -> XT set-1 make code (0 = none) */
uint8_t sdl_scancode_to_xt(int sc);

/* Delay for ms milliseconds */
void platform_delay(uint32_t ms);

#endif /* CIV_SDL_PLATFORM_H */

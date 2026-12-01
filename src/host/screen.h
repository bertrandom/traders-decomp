/*
 * screen.h - which of the game's menus is running.
 *
 * tools/lift_traders.py (SCREENS) wraps each menu's input loop so that it
 * calls host_screen_enter on the way in and host_screen_leave on the way
 * out; SCREEN_PLAY is everything else (the game itself, loading, pictures).
 * The Pocket front end sends different keys for its buttons on each screen.
 */
#ifndef TRAD_SCREEN_H
#define TRAD_SCREEN_H

enum {
    SCREEN_PLAY,
    SCREEN_MAIN,
    SCREEN_DIFFICULTY,
    SCREEN_PREFS,
    SCREEN_DISK,
    SCREEN_INFO,
    SCREEN_WARNING,
    SCREEN_CONTROL,
    SCREEN_CALIBRATE,
    SCREEN_COUNT
};

extern volatile int g_screen;

/* returns the screen that was running, for host_screen_leave */
static inline int host_screen_enter(int s) { int p = g_screen; g_screen = s; return p; }
static inline void host_screen_leave(int p) { g_screen = p; }

/* set while the game's pause routine runs (PAUSES in tools/lift_traders.py):
 * the game is paused, waiting for P (the desktop's "Mute sound when paused") */
extern volatile int g_game_paused;
static inline int host_pause_enter(void) { int p = g_game_paused; g_game_paused = 1; return p; }
static inline void host_pause_leave(int p) { g_game_paused = p; }

#endif

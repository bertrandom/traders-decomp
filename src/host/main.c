/*
 * main.c - host for the static recompilation of Traders (T.EXE, 1992, Linel).
 *
 * Loads T.EXE into the recomp16 flat 1 MB the way DOS would (PSP at
 * LOAD_SEG-0x10, image at LOAD_SEG:0000, relocations applied), seeds the
 * registers from the MZ header, and runs the lifted Borland c0 startup
 * (fn_00000), which calls the game's main().
 *
 * Hardware: DOS/BIOS/VGA come from pcrecomp's recomp16 (src/recomp); the
 * machine around it (loader, interrupts, resident driver) is dos_host.c,
 * shared with the Pocket firmware. This file is the desktop front end: SDL
 * window, keys, audio device, scripted input, screenshots, watchdog. Driven
 * from RECOMP_TICK on every lifted loop back-edge.
 *
 * Options: the ` key opens a panel over the game (options.c), kept in
 * work/options.cfg; while it is open the game is stopped.
 *
 * Environment:
 *   TRAD_HEADLESS=1     no window
 *   TRAD_WATCHDOG=N     exit after N seconds (dumps dispatch misses first)
 *   TRAD_GAMEDIR=path   game files (default original/Traders)
 *
 * Arguments are passed to the game as its DOS command tail, as TRADERS.BAT
 * does: VGA, EGA, TANDY, TANDY_EMU, BEEPER.
 */
#include "recomp/cpu.h"
#include "recomp/runtime16.h"
#include "recomp/platform/sdl_platform.h"
#include "gen/recomp_all.h"
#include "host.h"
#include "options.h"

#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void fx_dump_misses(const char *path);

static CPU g_cpu_storage;
static Platform g_plat;
static int g_have_window;
static void present_prepare(CPU *cpu);

/* ---- scripted input and screenshots (headless testing) ---------------------
 *
 * TRAD_KEYS="2000:Return,3500:F1,4000:Q"   key name (SDL's names) at ms: a
 *                                          make code, then the break 80 ms on
 * TRAD_SHOTS="1500:work/a.bmp,..."         screenshot at ms (and work/a.win.bmp:
 *                                           the window as drawn, with the 4:3 stretch)
 * TRAD_SQUARE=1                             square pixels (16:10) instead of 4:3
 */
typedef struct { uint64_t at; uint8_t sc; uint8_t ascii; const char *shot; } Script;
static Script g_script[256];
static int g_nscript, g_iscript;

static void script_parse(void)
{
    const char *k = getenv("TRAD_KEYS"), *sh = getenv("TRAD_SHOTS");
    char buf[4096];
    if (k) {
        snprintf(buf, sizeof buf, "%s", k);
        for (char *t = strtok(buf, ","); t && g_nscript < 254; t = strtok(NULL, ",")) {
            char *c = strchr(t, ':');
            if (!c) continue;
            *c = 0;
            uint64_t at = strtoull(t, NULL, 10);
            SDL_Scancode sc = SDL_GetScancodeFromName(c + 1);
            uint8_t xt = sdl_scancode_to_xt(sc);
            if (!xt) { fprintf(stderr, "[keys] unknown key '%s'\n", c + 1); continue; }
            SDL_Keycode kc = SDL_GetKeyFromScancode(sc);
            uint8_t ascii = (kc >= 32 && kc < 127) ? (uint8_t)kc : kc == SDLK_RETURN ? 13 : kc == SDLK_ESCAPE ? 27 : 0;
            g_script[g_nscript++] = (Script){at, xt, ascii, NULL};
            g_script[g_nscript++] = (Script){at + 80, (uint8_t)(xt | 0x80), 0, NULL};
        }
    }
    if (sh) {
        char *dup = strdup(sh);
        for (char *t = strtok(dup, ","); t && g_nscript < 256; t = strtok(NULL, ",")) {
            char *c = strchr(t, ':');
            if (!c) continue;
            *c = 0;
            g_script[g_nscript++] = (Script){strtoull(t, NULL, 10), 0, 0, c + 1};
        }
    }
    /* by time */
    for (int i = 1; i < g_nscript; i++)
        for (int j = i; j > 0 && g_script[j].at < g_script[j - 1].at; j--) {
            Script x = g_script[j]; g_script[j] = g_script[j - 1]; g_script[j - 1] = x;
        }
}

/* ---- time and exit ---------------------------------------------------------- */

/* the time the Options panel was open: left out of the game's clock, so that
 * its timers do not catch up in a rush when it closes */
static uint64_t g_paused;

uint64_t host_us(void)
{
    static uint64_t c0;
    if (!c0) c0 = SDL_GetPerformanceCounter();
    uint64_t c = SDL_GetPerformanceCounter() - c0 - g_paused, f = SDL_GetPerformanceFrequency();
    return c / f * 1000000ull + c % f * 1000000ull / f;
}

static double g_t_start;

void host_on_exit(CPU *cpu)
{
    (void)cpu;
    recomp_dump_misses("work/trad_misses.txt");
    fx_dump_misses("work/fx/trad_misses.txt");
}

/* ---- the poll every lifted loop makes -------------------------------------- */

int g_recomp_tick_budget = 1;

static void snapshot(CPU *cpu, const char *path);

/* TRAD_KEYS and TRAD_SHOTS due by now; keys go to the Options panel first */
static void run_script(CPU *cpu)
{
    uint64_t now = SDL_GetTicks64();
    while (g_iscript < g_nscript && g_script[g_iscript].at <= now) {
        Script *e = &g_script[g_iscript++];
        if (e->shot) { snapshot(cpu, e->shot); continue; }
        if (options_key(e->sc)) continue;
        uint8_t ascii = e->ascii, sc = options_map_key(e->sc, &ascii);
        if (getenv("TRAD_VERBOSE")) fprintf(stderr, "[keys] %llu ms: scancode %02X (the game gets %02X), screen %d\n",
                                            (unsigned long long)now, e->sc, sc, g_screen);
        host_key((uint8_t)(sc & 0x7F), ascii, !(sc & 0x80));
    }
}

/* the window: its keys, and a frame */
static void frame(CPU *cpu)
{
    /* Key events: raw make/break codes for the guest's INT 9, and the
     * BIOS buffer for INT 16h; the Options panel takes its own first. */
    SDL_Event ev;
    SDL_PumpEvents();
    while (SDL_PeepEvents(&ev, 1, SDL_GETEVENT, SDL_KEYDOWN, SDL_KEYUP) > 0) {
        uint8_t sc = sdl_scancode_to_xt(ev.key.keysym.scancode);
        if (sc && options_key(ev.type == SDL_KEYUP ? (uint8_t)(sc | 0x80) : sc)) continue;
        if (options_is_open()) continue;
        uint8_t ascii = 0;
        SDL_Keycode k = ev.key.keysym.sym;
        if (k >= 32 && k < 127) ascii = (uint8_t)k;
        else if (k == SDLK_RETURN) ascii = 13;
        else if (k == SDLK_ESCAPE) ascii = 27;
        else if (k == SDLK_BACKSPACE) ascii = 8;
        if (sc && !ev.key.repeat)       /* Alternate Keys: what the game gets */
            sc = (uint8_t)(options_map_key(ev.type == SDL_KEYUP ? (uint8_t)(sc | 0x80) : sc, &ascii) & 0x7F);
        else if (sc && ev.key.repeat)
            sc = (uint8_t)(options_map_key(sc, &ascii) & 0x7F);
        if (sc && !ev.key.repeat) scancode_push(ev.type == SDL_KEYUP ? (uint8_t)(sc | 0x80) : sc);
        if (ev.type == SDL_KEYDOWN) {   /* typematic repeats too, as the BIOS */
            if (sc || ascii) keyboard_push(&g_dos.keyboard, sc, ascii);
        }
    }
    platform_poll_events(&g_plat, &g_dos);
    if (!g_plat.running) { recomp_dump_misses("work/trad_misses.txt"); exit(0); }
    present_prepare(cpu);
    platform_render(&g_plat, cpu, &g_dos);
}

static void pump(CPU *cpu)
{
    static uint64_t last_frame;
    uint64_t now = SDL_GetTicks64();

    run_script(cpu);
    /* "Mute sound when paused": g_game_paused is set while the game's pause
     * routine waits for P (screen.h) */
    {
        static int muted;
        int m = g_game_paused && options_mute_paused();
        if (m != muted && getenv("TRAD_VERBOSE"))
            fprintf(stderr, "[options] %llu ms: sound %s\n", (unsigned long long)now, m ? "muted (paused)" : "back on");
        muted = m;
        audio_set_mute(m);
    }
    audio_pump();

    if (g_have_window && now - last_frame >= 16) {
        last_frame = now;
        frame(cpu);
    }

    /* the Options panel: the game stops here until it is closed (the
     * audio queue runs dry: silence) */
    if (options_is_open()) {
        uint64_t c0 = SDL_GetPerformanceCounter();
        while (options_is_open()) {
            SDL_Delay(16);
            run_script(cpu);
            if (g_have_window) frame(cpu);
        }
        g_paused += SDL_GetPerformanceCounter() - c0;
    }

    /* BIOS tick, the guest's INT 8 at its PIT rate, INT 9 per scancode */
    host_poll_irqs(cpu);
}

void recomp_tick(CPU *cpu)
{
    g_recomp_tick_budget = 2000;
    pump(cpu);
}

static void poll_cb(void *plat, void *dos, const void *cpu)
{
    (void)plat; (void)dos;
    pump((CPU *)cpu);
    SDL_Delay(1);
}

/* ---- screenshots ----------------------------------------------------------- */

/* pcrecomp's renderer and the snapshot read mode 13h linearly from A0000.
 * Unchained, that range is never written (the planes live in vga.c), so the
 * composed picture can be parked there for them. */
static void present_prepare(CPU *cpu)
{
    if (vga_unchained()) vga_compose(cpu, cpu->mem + 0xA0000);
}

/* The VGA picture as a 24-bit BMP: mode 13h read linearly from A000:0000. */
static void snapshot(CPU *cpu, const char *path)
{
    /* the window as drawn (scaled to 4:3) goes to <path>.win.bmp at the next frame */
    if (g_have_window) snprintf(g_plat.shot, sizeof g_plat.shot, "%.*s.win.bmp",
                                (int)(strlen(path) > 4 ? strlen(path) - 4 : strlen(path)), path);
    present_prepare(cpu);
    uint8_t mode = cpu->mem[0x449];
    uint32_t rgba[256];
    video_get_rgba_palette(&g_dos.video, rgba);
    const int W = 320, H = 200;
    FILE *f = fopen(path, "wb");
    if (!f) return;
    uint32_t img = W * H * 3, size = 54 + img;
    uint8_t h[54] = {'B', 'M'};
    memcpy(h + 2, &size, 4); h[10] = 54; h[14] = 40;
    int32_t w = W, hh = -H; memcpy(h + 18, &w, 4); memcpy(h + 22, &hh, 4);
    h[26] = 1; h[28] = 24; memcpy(h + 34, &img, 4);
    fwrite(h, 1, 54, f);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            uint32_t c = rgba[cpu->mem[0xA0000 + y * W + x]];
            uint8_t px[3] = {(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c};   /* B,G,R from ARGB */
            fwrite(px, 1, 3, f);
        }
    fclose(f);
    fprintf(stderr, "[shot] mode %02Xh -> %s\n", mode, path);
}

/* ---- watchdog -------------------------------------------------------------- */

static Uint32 watchdog(Uint32 interval, void *arg)
{
    (void)arg;
    fprintf(stderr, "[watchdog] %u ms elapsed, exiting\n", interval);
    snapshot(g_cpu, "work/screen.bmp");
#ifdef TRAD_SPCHECK
    {   extern unsigned g_stk[]; extern int g_stk_depth;
        fprintf(stderr, "[watchdog] live call stack, outermost first (%d deep):\n", g_stk_depth);
        for (int i = 0; i < g_stk_depth && i < 60; i++) fprintf(stderr, "    fn_%05X\n", g_stk[i]);
        call_hist_dump("work/trad_calls.txt"); }
#endif
    recomp_dump_misses("work/trad_misses.txt");
    fx_dump_misses("work/fx/trad_misses.txt");
    fprintf(stderr, "[watchdog] speaker port writes: %lu\n", g_spk_writes);
    for (int n = 0; n < 256; n++)
        if (g_dos.ivt[n]) fprintf(stderr, "[watchdog] vector %02Xh -> %04X:%04X\n", n,
                                  (unsigned)(g_dos.ivt[n] >> 16), (unsigned)(g_dos.ivt[n] & 0xFFFF));
    fprintf(stderr, "[watchdog] game timer callback %04X:%04X\n",
            mem_read16(g_cpu, 0x29BC, 0x41A), mem_read16(g_cpu, 0x29BC, 0x418));
    fprintf(stderr, "[watchdog] game timer chains to %04X:%04X, saved original %04X:%04X\n",
            mem_read16(g_cpu, 0x29BC, 0x416), mem_read16(g_cpu, 0x29BC, 0x414),
            mem_read16(g_cpu, 0x29BC, 0x412), mem_read16(g_cpu, 0x29BC, 0x410));
    fprintf(stderr, "[watchdog] FXDRIVER: %lu timer ticks, %lu other calls\n", g_fx_ticks, g_fx_calls);
    fprintf(stderr, "[watchdog] INT 8 raised %lu times in %.1f s\n", g_int8_count, host_us() / 1e6 - g_t_start);
    fprintf(stderr, "[watchdog] sound mode DGROUP:0910 = %d, graphics DGROUP:090E = %d\n",
            (int16_t)mem_read16(g_cpu, LOAD_SEG + 0x29D2, 0x910), (int16_t)mem_read16(g_cpu, LOAD_SEG + 0x29D2, 0x90E));
    fflush(stderr);
    audio_close();
    _Exit(3);
}

int main(int argc, char **argv)
{
    const char *gamedir = getenv("TRAD_GAMEDIR") ? getenv("TRAD_GAMEDIR") : "original/Traders";
    char exe[512];
    snprintf(exe, sizeof exe, "%s/T.EXE", gamedir);
    for (int i = 1; i < argc; i++) {          /* T.EXE [VGA|EGA|TANDY|TANDY_EMU] [BEEPER] */
        if (strlen(g_cmdtail) + strlen(argv[i]) + 2 >= sizeof g_cmdtail) break;
        strcat(g_cmdtail, " ");
        strcat(g_cmdtail, argv[i]);
    }

    g_cpu = &g_cpu_storage;
    cpu_init(g_cpu);
    if (cpu_alloc_mem(g_cpu) != 0) return 1;
    dos_init(&g_dos, g_cpu, gamedir);
    g_dos.poll_events = poll_cb;
    g_dos.platform_ctx = &g_plat;
    if (SDL_Init(SDL_INIT_TIMER) != 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    audio_init(!getenv("TRAD_HEADLESS"));
    atexit(audio_close);
    g_t_start = host_us() / 1e6;
    /* FXDRIVER, unpacked (LZEXE removed): see README */
    /* the intro film, which T.EXE EXECs (TRAD_NOFILM: skip it; the Options
     * panel's "Skip intro film": as if it had run) */
    options_load(gamedir);
    g_showfilm_path = getenv("TRAD_NOFILM") ? NULL : "work/unpacked/SHOWFILM.EXE";
    g_film_skip = options_skip_intro;
    if (host_boot(g_cpu, exe, getenv("TRAD_NOFX") ? NULL : "work/unpacked/FXDRIVER.EXE") != 0) return 1;

    if (!getenv("TRAD_HEADLESS")) {
        if (platform_init(&g_plat, WINDOW_SCALE) == 0) { g_have_window = 1; g_plat.running = 1; }
        g_plat.overlay = options_draw;
    }
    script_parse();
    if (getenv("TRAD_WATCHDOG"))
        SDL_AddTimer((Uint32)atoi(getenv("TRAD_WATCHDOG")) * 1000u, watchdog, NULL);

    fn_00000(g_cpu);

    printf("startup returned (halted=%d AX=%04X)\n", g_cpu->halted, g_cpu->ax);
    host_on_exit(g_cpu);
    return 0;
}

/*
 * options.c - the desktop build's Options panel (see options.h).
 *
 * Keys, as XT codes so that TRAD_KEYS can drive it too: ` opens and closes
 * it (Esc closes it too), Up/Down choose a line, Return, Space, Left or
 * Right change it. A change is written to the options file at once.
 *
 * Drawn in the game's own fonts (FONTS.PP, below) on the game's 320x200
 * grid (one font pixel is one game pixel), over the picture darkened.
 */
#include "options.h"
#include "host/screen.h"
#include "recomp/platform/font8x8.h"

#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *key;        /* in the file */
    const char *label;      /* on the panel */
    const char *note[2];    /* under it */
    int value;              /* 0 off, 1 on */
} Option;

enum { OPT_SKIP_INTRO, OPT_ALT_KEYS, OPT_MUTE_PAUSED, OPT_SHOW_PAUSED, OPT_COUNT };

static Option g_opt[OPT_COUNT] = {
    [OPT_SKIP_INTRO] = { "skip_intro", "SKIP INTRO FILM", { "FROM THE NEXT START" }, 0 },
    [OPT_ALT_KEYS]   = { "alternate_keys", "ALTERNATE KEYS",
                         { "RIGHT: ARROWS, SPACE, RIGHT SHIFT", "LEFT: W A S D, J, LEFT SHIFT" }, 0 },
    [OPT_MUTE_PAUSED] = { "mute_when_paused", "MUTE SOUND WHEN PAUSED", { "THE MUSIC PLAYS ON SILENTLY" }, 0 },
    [OPT_SHOW_PAUSED] = { "show_game_paused", "SHOW GAME PAUSED", { "GAME PAUSED OVER THE GAME (P)" }, 0 },
};
static int g_open, g_sel;

static const char *path(void)
{
    const char *p = getenv("TRAD_OPTIONS");
    return p && *p ? p : "work/options.cfg";
}

static void fonts_load(const char *gamedir);

void options_load(const char *gamedir)
{
    fonts_load(gamedir);
    FILE *f = fopen(path(), "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq || line[0] == '#') continue;
        *eq = 0;
        for (int i = 0; i < OPT_COUNT; i++)
            if (strcmp(line, g_opt[i].key) == 0) g_opt[i].value = atoi(eq + 1) != 0;
    }
    fclose(f);
}

static void save(void)
{
    FILE *f = fopen(path(), "w");
    if (!f) { fprintf(stderr, "[options] cannot write %s\n", path()); return; }
    fprintf(f, "# Traders recomp options (the ` key in the game window)\n");
    for (int i = 0; i < OPT_COUNT; i++) fprintf(f, "%s=%d\n", g_opt[i].key, g_opt[i].value);
    fclose(f);
}

int options_is_open(void) { return g_open; }
int options_skip_intro(void) { return g_opt[OPT_SKIP_INTRO].value; }
int options_mute_paused(void) { return g_opt[OPT_MUTE_PAUSED].value; }

/* Alternate Keys. The game's two keyboard sets (the players' input,
 * fn_0F85A, reads the INT 9 table): RIGHT KEYS the cursor keys, fire Ins
 * (keypad 0); LEFT KEYS Q up, A down, Z left, X right, fire Space. With the
 * option on, in play (not in the menus, where letters mean other things):
 * Space and Right Shift fire for the right keys (as Ins); W A S D become
 * Q Z A X, and J and Left Shift fire for the left keys (as Space; only the
 * players' input reads Space and Ins from the table, and a key keeps its
 * own character for INT 16h, so Space still answers "press a key").
 * A key's break goes out as the code its make was sent as, so that no key
 * is left down when the screen changes while it is held. */
static uint8_t g_sent_as[128];

uint8_t options_map_key(uint8_t code, uint8_t *ascii)
{
    uint8_t sc = code & 0x7F;
    if (code & 0x80) {
        uint8_t to = g_sent_as[sc] ? g_sent_as[sc] : sc;
        g_sent_as[sc] = 0;
        return (uint8_t)(to | 0x80);
    }
    uint8_t to = sc;
    /* Always, not an option: the "game in memory" warning says "O: CONTINUE
     * OLD GAME", but its loop (2A18:12AC) reads N, A and V, never O (A for
     * the German "Alt"). O is sent as A there, so the key it names works. */
    if (g_screen == SCREEN_WARNING && sc == 0x18) {
        to = 0x1E;
        if (ascii) *ascii = 'a';
    }
    if (g_opt[OPT_ALT_KEYS].value && g_screen == SCREEN_PLAY) {
        static const struct { uint8_t from, to, ascii; } map[] = {     /* ascii FF: its own */
            { 0x39, 0x52, 0xFF },   /* Space: Ins, the right keys' fire */
            { 0x36, 0x52, 0 },      /* Right Shift: Ins */
            { 0x11, 0x10, 'q' },    /* W: Q, up */
            { 0x1E, 0x2C, 'z' },    /* A: Z, left */
            { 0x1F, 0x1E, 'a' },    /* S: A, down */
            { 0x20, 0x2D, 'x' },    /* D: X, right */
            { 0x24, 0x39, 0xFF },   /* J: Space, the left keys' fire */
            { 0x2A, 0x39, ' ' },    /* Left Shift: Space */
        };
        for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
            if (map[i].from == sc) {
                to = map[i].to;
                if (ascii && map[i].ascii != 0xFF) *ascii = map[i].ascii;
                break;
            }
    }
    g_sent_as[sc] = to;
    return to;
}

int options_key(uint8_t code)
{
    uint8_t sc = code & 0x7F;
    int make = !(code & 0x80);
    if (sc == 0x29) {                       /* ` : open or close; its break too */
        if (make) g_open = !g_open;
        return 1;
    }
    if (!g_open) return 0;
    if (!make) return 1;
    switch (sc) {
    case 0x01: g_open = 0; break;                                   /* Esc */
    case 0x48: g_sel = (g_sel + OPT_COUNT - 1) % OPT_COUNT; break;  /* Up */
    case 0x50: g_sel = (g_sel + 1) % OPT_COUNT; break;              /* Down */
    case 0x1C: case 0x39: case 0x4B: case 0x4D:                     /* Return Space Left Right */
        g_opt[g_sel].value = !g_opt[g_sel].value;
        fprintf(stderr, "[options] %s = %d\n", g_opt[g_sel].key, g_opt[g_sel].value);
        save();
        break;
    }
    return 1;
}

/* ---- the game's fonts (FONTS.PP) -------------------------------------------
 *
 * FONTS.PP, PowerPacker (PP20) packed, unpacks to 2,150 bytes: the big font
 * of the menus' headings ("MAIN MENU"), ASCII 32-91, 12 rows of 16 bits a
 * glyph; then the small font of the menus' text, ASCII 32-102, 5 rows of a
 * 16-bit word a glyph (the high byte, 5 pixels used). Upper case, digits and
 * some punctuation only (the lower case codes draw other glyphs). Read from
 * the game's folder; without it the panel uses the 8x8 text-mode font. */

typedef struct {
    const uint8_t *data;
    int first, count;       /* the characters */
    int h, bpr;             /* rows a glyph, bytes a row */
    int adv;                /* pixels from one character to the next */
} Font;

static uint8_t g_fonts_raw[4096];
static Font g_big, g_small;

/* k bits of the stream, read backwards, lowest bit first */
static uint32_t rb(size_t *pos, uint32_t *buf, int *bits, const uint8_t *src, int k, int *bad)
{
    uint32_t v = 0;
    while (k-- > 0) {
        if (*bits == 0) {
            if (*pos < 4) { *bad = 1; return 0; }
            *pos -= 4;
            *buf = (uint32_t)src[*pos] << 24 | (uint32_t)src[*pos + 1] << 16 | (uint32_t)src[*pos + 2] << 8 | src[*pos + 3];
            *bits = 32;
        }
        v = v << 1 | (*buf & 1);
        *buf >>= 1;
        (*bits)--;
    }
    return v;
}

/* PP20: the packed stream is read backwards, bit by bit; the output is
 * written from its end. Returns the unpacked length, 0 on bad data. */
static size_t pp20_unpack(const uint8_t *in, size_t n, uint8_t *out, size_t cap)
{
    if (n < 12 || memcmp(in, "PP20", 4) != 0) return 0;
    const uint8_t *eff = in + 4;
    size_t len = (size_t)in[n - 4] << 16 | (size_t)in[n - 3] << 8 | in[n - 2];
    if (len > cap) return 0;
    const uint8_t *src = in + 8;
    size_t pos = n - 12;
    uint32_t buf = 0;
    int bits = 0, bad = 0;
#define RB(k) rb(&pos, &buf, &bits, src, (k), &bad)
    size_t o = len;
    RB(in[n - 1]);                      /* the bits to skip */
    while (o > 0 && !bad) {
        if (RB(1) == 0) {               /* literals */
            size_t k = 1, x;
            do { x = RB(2); k += x; } while (x == 3 && !bad);
            while (k-- && o > 0) out[--o] = (uint8_t)RB(8);
            if (o == 0) break;
        }
        uint32_t x = RB(2), off;        /* a copy from further on */
        size_t k = x + 2;
        if (x == 3) {
            off = RB(1) == 0 ? RB(7) : RB(eff[3]);
            uint32_t y;
            do { y = RB(3); k += y; } while (y == 7 && !bad);
        } else {
            off = RB(eff[x]);
        }
        while (k-- && o > 0) {
            if (o + off + 1 > len) return 0;
            o--; out[o] = out[o + off + 1];
        }
    }
#undef RB
    return bad ? 0 : len;
}

static void fonts_load(const char *gamedir)
{
    char p[600];
    snprintf(p, sizeof p, "%s/FONTS.PP", gamedir);
    FILE *f = fopen(p, "rb");
    if (!f) return;
    static uint8_t packed[4096];
    size_t n = fread(packed, 1, sizeof packed, f);
    fclose(f);
    size_t len = pp20_unpack(packed, n, g_fonts_raw, sizeof g_fonts_raw);
    if (len != 2150) { fprintf(stderr, "[options] %s: not the expected font data\n", p); return; }
    g_big   = (Font){ g_fonts_raw,        32, 60, 12, 2, 14 };
    g_small = (Font){ g_fonts_raw + 1440, 32, 71,  5, 2,  6 };
}

static const Font g_8x8 = { &font8x8_cp437[0][0], 0, 256, 8, 1, 8 };
static const Font *big(void)   { return g_big.data ? &g_big : &g_8x8; }
static const Font *small(void) { return g_small.data ? &g_small : &g_8x8; }

/* ---- drawing, in game pixels (gx, gy on the 320x200 grid) ------------------ */

static SDL_Renderer *g_ren;
static SDL_Rect g_pic;

static void fill(int gx, int gy, int gw, int gh, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    SDL_Rect q;
    q.x = g_pic.x + gx * g_pic.w / 320;
    q.y = g_pic.y + gy * g_pic.h / 200;
    q.w = g_pic.x + (gx + gw) * g_pic.w / 320 - q.x;
    q.h = g_pic.y + (gy + gh) * g_pic.h / 200 - q.y;
    SDL_SetRenderDrawColor(g_ren, r, g, b, a);
    SDL_RenderFillRect(g_ren, &q);
}

static int text_w(const Font *ft, const char *s) { return ft->adv * (int)strlen(s); }

/* with a shadow one pixel down and right, as the game's menus have */
static void text(const Font *ft, int gx, int gy, const char *s, uint8_t r, uint8_t g, uint8_t b)
{
    for (int pass = 0; pass < 2; pass++) {
        int x0 = gx + (pass == 0), y0 = gy + (pass == 0);
        for (const char *c = s; *c; c++, x0 += ft->adv) {
            int i = (uint8_t)*c - ft->first;
            if (i < 0 || i >= ft->count) continue;
            const uint8_t *d = ft->data + (size_t)i * ft->h * ft->bpr;
            for (int y = 0; y < ft->h; y++, d += ft->bpr) {
                uint32_t row = (uint32_t)d[0] << 8 | (ft->bpr > 1 ? d[1] : 0);
                for (int x = 0; x < 16; x++)
                    if (row & (0x8000u >> x)) {
                        if (pass == 0) fill(x0 + x, y0 + y, 1, 1, 0, 0, 0, 200);
                        else           fill(x0 + x, y0 + y, 1, 1, r, g, b, 255);
                    }
            }
        }
    }
}

static void text_c(const Font *ft, int gy, const char *s, uint8_t r, uint8_t g, uint8_t b)
{
    text(ft, (320 - text_w(ft, s)) / 2, gy, s, r, g, b);
}

static int nnotes(const Option *o) { return (o->note[0] != NULL) + (o->note[1] != NULL); }

/* "Show game paused": while the game's pause routine waits for P
 * (g_game_paused, screen.h), the picture under dark grey and GAME PAUSED in
 * the main menu's heading font */
static void draw_paused(void)
{
    fill(0, 0, 320, 200, 32, 32, 32, 176);
    const Font *ft = big();
    text_c(ft, (200 - ft->h) / 2, "GAME PAUSED", 255, 255, 255);
}

void options_draw(void *renderer, const void *pic)
{
    int paused = g_game_paused && g_opt[OPT_SHOW_PAUSED].value;
    if (!g_open && !paused) return;
    g_ren = (SDL_Renderer *)renderer;
    g_pic = *(const SDL_Rect *)pic;
    SDL_BlendMode old;
    SDL_GetRenderDrawBlendMode(g_ren, &old);
    SDL_SetRenderDrawBlendMode(g_ren, SDL_BLENDMODE_BLEND);
    if (paused) draw_paused();
    if (!g_open) { SDL_SetRenderDrawBlendMode(g_ren, old); return; }

    const Font *sm = small();
    const int lh = sm->h + 3;                           /* a line of the small font */
    fill(0, 0, 320, 200, 0, 0, 0, 160);                 /* the game, darkened */
    const int px = 48, pw = 224, py = 52;
    const int top = py + 10 + big()->h + 8;             /* the first option */
    int ph = top - py + lh + 10;
    for (int i = 0; i < OPT_COUNT; i++) ph += lh * (1 + nnotes(&g_opt[i])) + 6;
    fill(px, py, pw, ph, 200, 200, 200, 255);           /* the panel: light frame */
    fill(px + 2, py + 2, pw - 4, ph - 4, 24, 32, 72, 255);
    text_c(big(), py + 8, "OPTIONS", 255, 255, 255);
    fill(px + 12, top - 6, pw - 24, 1, 120, 130, 170, 255);

    for (int i = 0, y = top; i < OPT_COUNT; y += lh * (1 + nnotes(&g_opt[i])) + 6, i++) {
        int sel = i == g_sel;
        if (sel) fill(px + 6, y - 2, pw - 12, sm->h + 4, 60, 76, 150, 255);
        uint8_t c = sel ? 255 : 200;
        text(sm, px + 12, y, g_opt[i].label, c, c, sel ? 96 : c);
        const char *v = g_opt[i].value ? "ON" : "OFF";
        text(sm, px + pw - 12 - text_w(sm, v), y, v,
             g_opt[i].value ? 120 : 220, g_opt[i].value ? 230 : 120, 120);
        for (int k = 0; k < nnotes(&g_opt[i]); k++)
            text(sm, px + 12, y + lh * (k + 1), g_opt[i].note[k], 140, 150, 190);
    }
    text_c(sm, py + ph - lh - 5, "RETURN: CHANGE    ESC: CLOSE", 170, 180, 220);

    SDL_SetRenderDrawBlendMode(g_ren, old);
}

/*
 * gamefont.c - the game's own fonts, from FONTS.PP (see gamefont.h).
 * Shared by the desktop's Options panel and the Pocket firmware.
 */
#include "gamefont.h"
#include <string.h>

static uint8_t g_raw[4096];
static GameFont g_big, g_small;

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

int gamefont_load(const uint8_t *packed, size_t n)
{
    if (pp20_unpack(packed, n, g_raw, sizeof g_raw) != 2150) return 0;
    g_big   = (GameFont){ g_raw,        32, 60, 12, 2, 14 };
    g_small = (GameFont){ g_raw + 1440, 32, 71,  5, 2,  6 };
    return 1;
}

const GameFont *gamefont_big(void)   { return g_big.data ? &g_big : NULL; }
const GameFont *gamefont_small(void) { return g_small.data ? &g_small : NULL; }

int gamefont_width(const GameFont *f, const char *s) { return f->adv * (int)strlen(s); }

void gamefont_draw(const GameFont *f, int x, int y, const char *s,
                   void (*put)(int x, int y, void *ctx), void *ctx)
{
    for (; *s; s++, x += f->adv) {
        int i = (uint8_t)*s - f->first;
        if (i < 0 || i >= f->count) continue;
        const uint8_t *d = f->data + (size_t)i * (size_t)(f->h * f->bpr);
        for (int r = 0; r < f->h; r++, d += f->bpr) {
            uint32_t row = (uint32_t)d[0] << 8 | (f->bpr > 1 ? d[1] : 0);
            for (int c = 0; c < 16; c++)
                if (row & (0x8000u >> c)) put(x + c, y + r, ctx);
        }
    }
}

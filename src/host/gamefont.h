/*
 * gamefont.h - the game's own fonts, from FONTS.PP.
 *
 * FONTS.PP, PowerPacker (PP20) packed, unpacks to 2,150 bytes: the big font
 * of the menus' headings ("MAIN MENU"), ASCII 32-91, 12 rows of 16 bits a
 * glyph; then the small font of the menus' text, ASCII 32-102, 5 rows of a
 * 16-bit word a glyph (the high byte, 5 pixels used). Upper case, digits and
 * some punctuation only (the lower case codes draw other glyphs).
 */
#ifndef TRAD_GAMEFONT_H
#define TRAD_GAMEFONT_H
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const uint8_t *data;
    int first, count;       /* the characters */
    int h, bpr;             /* rows a glyph, bytes a row */
    int adv;                /* pixels from one character to the next */
} GameFont;

/* FONTS.PP as read from the game's files: 1 when it unpacked as expected */
int gamefont_load(const uint8_t *packed, size_t n);
const GameFont *gamefont_big(void);     /* NULL until loaded */
const GameFont *gamefont_small(void);
int  gamefont_width(const GameFont *f, const char *s);
/* put(x, y, ctx) for each pixel of s drawn with its top left at x, y */
void gamefont_draw(const GameFont *f, int x, int y, const char *s,
                   void (*put)(int x, int y, void *ctx), void *ctx);

#endif

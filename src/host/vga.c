/*
 * vga.c - planar VGA for Traders.
 *
 * Traders sets mode 13h and then unchains it (Sequencer 4 chain-4 off, CRTC
 * 0x14/0x17 to byte mode): Mode X, 320x200 in four planes of 80 bytes a row,
 * page-flipped through the CRTC start address. One byte address covers four
 * pixels, so video memory cannot be flat: with RECOMP_MEM_HOOK every byte
 * access to A000-AFFF goes through here while unchained.
 *
 * Model (after DinoPark's runtime16.c), on little-endian hosts: the Map Mask
 * picks the planes a write lands in; every read loads all four latches and answers from the Read Map
 * Select plane; write mode 1 stores the latches (Mode X's 4-pixel blit);
 * write mode 0 honours the Bit Mask against the latches.
 *
 * The palette stays in pcrecomp's VideoState (ports 3C7-3C9 and INT 10h/10xx).
 *
 * The intro film (SHOWFILM.EXE) draws in EGA mode 0Dh instead: 320x200 in
 * 16 colours, the same four planes but one bit per pixel in each (40 bytes a
 * row, leftmost pixel in bit 7), and the attribute controller's 16 palette
 * registers between a pixel's 4-bit value and the DAC. Writes go through the
 * same Map Mask path; vga_compose() turns the bits into DAC indices.
 */
#include "recomp/cpu.h"
#include "recomp/dos_compat.h"
#include "host.h"

#include <stdio.h>
#include <string.h>

#define VGA_LOW  0xA0000u
#define VGA_HIGH 0xB0000u

/* The four planes interleaved: g_vram[off] holds plane p's byte at `off` in
 * byte lane p. That is also chunky order -- pixel 4*off+p of a row is plane
 * p at `off` -- so the displayed picture is a row-by-row copy (vga_compose),
 * and a write is one masked word update whatever the Map Mask. */
static uint32_t g_vram[0x10000];
static uint32_t g_latch;
static uint8_t g_seq[8], g_seq_index;
static uint8_t g_gc[16], g_gc_index;
static uint8_t g_crtc[0x20], g_crtc_index;
static int     g_chain4 = 1;
static uint8_t g_mode = 3;                /* the BIOS mode last set */
static uint8_t g_attr[16];                /* attribute controller palette registers */
static uint32_t g_lanes = 0xFFFFFFFFu;    /* Map Mask as byte lanes */
static uint32_t g_bm4 = 0xFFFFFFFFu;      /* Bit Mask in every lane */
int g_vga_dirty = 1;                      /* planes or start address changed */

int vga_unchained(void) { return !g_chain4; }
uint32_t *vga_planes(void) { return g_vram; }
int vga_plain_writes(void) { return !g_chain4 && (g_gc[5] & 3) == 0 && g_bm4 == 0xFFFFFFFFu; }

static uint32_t lanes_of(uint8_t mask)
{
    return (mask & 1 ? 0x000000FFu : 0) | (mask & 2 ? 0x0000FF00u : 0) |
           (mask & 4 ? 0x00FF0000u : 0) | (mask & 8 ? 0xFF000000u : 0);
}

int recomp_mem_write8(CPU *cpu, uint32_t addr, uint8_t val)
{
    (void)cpu;
    if (addr - VGA_LOW >= VGA_HIGH - VGA_LOW || g_chain4) return 0;
    uint32_t *w = &g_vram[addr - VGA_LOW];
    uint32_t v;
    if ((g_gc[5] & 3) == 1) v = g_latch;                   /* latches -> planes */
    else {                                                 /* write mode 0 (2/3 not used) */
        uint32_t v4 = (uint32_t)val * 0x01010101u;
        v = (v4 & g_bm4) | (g_latch & ~g_bm4);
    }
    *w = (*w & ~g_lanes) | (v & g_lanes);
    g_vga_dirty = 1;
    return 1;
}

int recomp_mem_read8(CPU *cpu, uint32_t addr, uint8_t *out)
{
    (void)cpu;
    if (addr - VGA_LOW >= VGA_HIGH - VGA_LOW || g_chain4) return 0;
    g_latch = g_vram[addr - VGA_LOW];
    *out = (uint8_t)(g_latch >> (8 * (g_gc[4] & 3)));
    return 1;
}

/* Port writes this module owns; returns 1 if handled. */
int vga_port_out(uint16_t port, uint8_t val)
{
    switch (port) {
    case 0x3C4: g_seq_index = val & 7; return 1;
    case 0x3C5:
        g_seq[g_seq_index] = val;
        if (g_seq_index == 4) { g_chain4 = (val & 0x08) != 0; g_vga_dirty = 1; }
        if (g_seq_index == 2) g_lanes = lanes_of(val & 0x0F);
        return 1;
    case 0x3CE: g_gc_index = val & 15; return 1;
    case 0x3CF:
        g_gc[g_gc_index] = val;
        if (g_gc_index == 8) g_bm4 = (uint32_t)val * 0x01010101u;
        return 1;
    case 0x3D4: g_crtc_index = val & 0x1F; return 1;
    case 0x3D5: g_crtc[g_crtc_index] = val; g_vga_dirty = 1; return 1;
    }
    return 0;
}

int vga_port_in(uint16_t port, uint8_t *val)
{
    switch (port) {
    case 0x3DA: {
        /* Input Status 1, timed like a real 320x200 VGA frame: 70.086 Hz
         * (14.268 ms), vertical retrace (bit 3) for the first ~0.7 ms of it.
         * Games pace every frame by waiting for this bit; answering "now" to
         * each poll ran them flat out. Bit 0 (display disabled) toggles per
         * read, which is close enough for horizontal-retrace waits. */
        /* A frame whose retrace began while nobody was reading (the front
         * end presenting the picture at that moment, ~10 ms for mode 0Dh on
         * the Pocket) still shows its retrace to the next read, once: a
         * wait-for-retrace loop then waits for that frame, not the one after.
         * Without this the film's every 4-frame wait took 7 or 8 frames on
         * the Pocket. Never more than one retrace a frame. */
        static int h;
        static uint32_t seen = 0xFFFFFFFFu;     /* the last frame whose retrace was shown */
        uint32_t us = (uint32_t)host_us();       /* 32-bit: 64-bit division is a library call on RV32 */
        uint32_t frame = us / 14268u, phase = us - frame * 14268u;
        int vr = phase < 700 || frame != seen;
        if (vr) seen = frame;
        h ^= 1;
        *val = (uint8_t)(vr ? 0x08 | 0x01 : h);
        return 1;
    }
    case 0x3C4: *val = g_seq_index; return 1;
    case 0x3C5: *val = g_seq[g_seq_index]; return 1;
    case 0x3CE: *val = g_gc_index; return 1;
    case 0x3CF: *val = g_gc[g_gc_index]; return 1;
    case 0x3D4: *val = g_crtc_index; return 1;
    case 0x3D5: *val = g_crtc[g_crtc_index]; return 1;
    }
    return 0;
}

/* INT 10h/1000h (and 1002h through it): one attribute palette register. */
void vga_attr_set(uint8_t reg, uint8_t val)
{
    if (reg < 16) { g_attr[reg] = val & 0x3F; g_vga_dirty = 1; }
}

/* A mode set through the BIOS resets the planar state: plain 13h (chained),
 * or mode 0Dh's planes, 40 bytes a row, the EGA default palette registers. */
void vga_mode_set(uint8_t mode)
{
    static const uint8_t ega_attr[16] = {0, 1, 2, 3, 4, 5, 0x14, 7, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F};
    g_mode = mode;
    memcpy(g_attr, ega_attr, sizeof g_attr);
    g_chain4 = 1;
    memset(g_vram, 0, sizeof g_vram);
    g_seq[2] = 0x0F; g_seq[4] = 0x0E;
    g_lanes = 0xFFFFFFFFu; g_bm4 = 0xFFFFFFFFu;
    memset(g_gc, 0, sizeof g_gc); g_gc[8] = 0xFF;
    g_vga_dirty = 1;
    memset(g_crtc, 0, sizeof g_crtc); g_crtc[0x13] = 40;
    if (mode == 0x0D) { g_chain4 = 0; g_seq[4] = 0x06; g_crtc[0x13] = 20; }
}

/* Mode 0Dh: byte `off` of the four planes is 8 pixels, bit 7 leftmost, plane
 * p giving bit p of each pixel's colour, which the attribute registers turn
 * into a DAC index. spread[n] puts nibble n's bits in four byte lanes
 * (leftmost pixel in the lowest byte), so a nibble of each plane makes four
 * pixels with three shifts and ors. */
static void compose_0d(uint8_t *out)
{
    static uint32_t spread[16];
    if (!spread[15])
        for (unsigned n = 0; n < 16; n++)
            spread[n] = ((n >> 3) & 1) | ((n >> 2) & 1) << 8 | ((n >> 1) & 1) << 16 | (n & 1) << 24;
    unsigned start = ((unsigned)g_crtc[0x0C] << 8) | g_crtc[0x0D];
    unsigned row = g_crtc[0x13] ? (unsigned)g_crtc[0x13] * 2 : 40;
    for (int y = 0; y < 200; y++) {
        unsigned a = start + (unsigned)y * row;
        for (int x = 0; x < 40; x++, out += 8) {
            uint32_t w = g_vram[(a + (unsigned)x) & 0xFFFF];
            uint32_t b0 = w & 0xFF, b1 = (w >> 8) & 0xFF, b2 = (w >> 16) & 0xFF, b3 = w >> 24;
            uint32_t l = spread[b0 >> 4] | spread[b1 >> 4] << 1 | spread[b2 >> 4] << 2 | spread[b3 >> 4] << 3;
            uint32_t r = spread[b0 & 15] | spread[b1 & 15] << 1 | spread[b2 & 15] << 2 | spread[b3 & 15] << 3;
            out[0] = g_attr[l & 15]; out[1] = g_attr[(l >> 8) & 15]; out[2] = g_attr[(l >> 16) & 15]; out[3] = g_attr[l >> 24];
            out[4] = g_attr[r & 15]; out[5] = g_attr[(r >> 8) & 15]; out[6] = g_attr[(r >> 16) & 15]; out[7] = g_attr[r >> 24];
        }
    }
}

/* The displayed picture as 320x200 linear indices into `out`. Unchained, pixel
 * (x,y) is plane x&3 at start + y*rowbytes + x/4; the start address and the
 * row width (Offset register, words) come from the CRTC. */
void vga_compose(CPU *cpu, uint8_t *out)
{
    if (g_chain4) { if (out != cpu->mem + VGA_LOW) memmove(out, cpu->mem + VGA_LOW, 320 * 200); return; }
    if (g_mode == 0x0D) { compose_0d(out); return; }
    unsigned start = ((unsigned)g_crtc[0x0C] << 8) | g_crtc[0x0D];
    unsigned row = g_crtc[0x13] ? (unsigned)g_crtc[0x13] * 2 : 80;
    uint32_t *o = (uint32_t *)(void *)out;
    for (int y = 0; y < 200; y++, o += 80) {
        unsigned a = (start + (unsigned)y * row) & 0xFFFF;
        if (a + 80 <= 0x10000) memcpy(o, &g_vram[a], 320);
        else for (int x = 0; x < 80; x++) o[x] = g_vram[(a + (unsigned)x) & 0xFFFF];
    }
}

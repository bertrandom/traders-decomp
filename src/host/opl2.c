/*
 * opl2.c - a YM3812 (OPL2, the AdLib chip) emulator, written for Traders.
 *
 * Floating point and per-sample, aiming at "sounds like an AdLib", not bit
 * exactness. What it models:
 *   - 18 operators in 9 two-operator channels, FM (CON=0) or additive (CON=1),
 *     modulator self-feedback (FB) over its last two outputs;
 *   - phase generator: F-number, block, MULT, vibrato (6.1 Hz, 7 or 14 cents);
 *   - envelope generator: attack (exponential), decay to SL, sustain or (EGT=0)
 *     continued release, release; rates scaled by KSR; level in dB;
 *   - total level, key scale level (0 / 1.5 / 3 / 6 dB per octave), tremolo
 *     (3.7 Hz, 1 or 4.8 dB);
 *   - the four waveforms when WSE (reg 01h bit 5) is set;
 *   - rhythm mode (BDh bit 5): bass drum, snare, tom, cymbal, hi-hat;
 *   - timer 1 (80 us) and timer 2 (320 us) with the status register, which is
 *     what AdLib detection reads.
 *
 * Scale: an operator's output is in [-1, 1]. As on the chip, a modulator's
 * output of full scale moves its carrier's phase by 4 cycles.
 */
#include "opl2.h"

#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static FILE *keylog;   /* TRAD_KEYLOG=path: one line per key-on (channel fnum block ms) */
extern uint64_t host_us(void);
static double keylog_ms(void) { static uint64_t t0; uint64_t t = host_us(); if (!t0) t0 = t; return (t - t0) / 1000.0; }

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

enum { EG_OFF, EG_ATTACK, EG_DECAY, EG_SUSTAIN, EG_RELEASE };

typedef struct {
    /* registers */
    int am, vib, egt, ksr, mult;      /* 20h */
    int ksl, tl;                      /* 40h */
    int ar, dr;                       /* 60h */
    int sl, rr;                       /* 80h */
    int ws;                           /* E0h */
    /* state */
    double phase;                     /* cycles, [0,1) */
    double env;                       /* attenuation in dB, 0 (loud) .. 96 (silent) */
    int    state;
    int    key;                       /* key-on sources: bit0 channel, bit1 rhythm */
    double out1, out2;                /* last two outputs (feedback) */
} Op;

typedef struct {
    int fnum, block, keyon;
    int fb, con;
} Chan;

static Op   op[18];
static Chan ch[9];
static uint8_t reg_index;
static int  wse, rhythm, am_deep, vib_deep, nts;
static double trem_phase, vib_phase;
static uint32_t noise = 1;

/* timers */
static uint8_t t1_val, t2_val, t_ctrl, status;
static double t1_acc, t2_acc;

/* Operator slot for a register offset (0x00-0x15), or -1. */
static int slot_of(int off)
{
    static const int map[0x16] = {
        0, 1, 2, 3, 4, 5, -1, -1, 6, 7, 8, 9, 10, 11, -1, -1, 12, 13, 14, 15, 16, 17 };
    return off < 0x16 ? map[off] : -1;
}
/* Slot -> channel, and whether it is the carrier (second operator). */
static const int slot_chan[18] = { 0, 1, 2, 0, 1, 2, 3, 4, 5, 3, 4, 5, 6, 7, 8, 6, 7, 8 };
static const int slot_car[18]  = { 0, 0, 0, 1, 1, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 1, 1, 1 };
static int mod_slot(int c) { static const int m[9] = {0,1,2,6,7,8,12,13,14}; return m[c]; }
static int car_slot(int c) { return mod_slot(c) + 3; }

static const double mult_tab[16] = { 0.5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 10, 12, 12, 15, 15 };
/* Key scale level at block 7, dB, indexed by the top 4 bits of the F-number. */
static const double ksl_tab[16] = { 0, 9, 12, 13.875, 15, 16.125, 16.875, 17.625,
                                    18, 18.75, 19.125, 19.5, 19.875, 20.25, 20.625, 21 };

void opl2_reset(void)
{
    if (!keylog && getenv("TRAD_KEYLOG") && (keylog = fopen(getenv("TRAD_KEYLOG"), "w")) != NULL)
        setvbuf(keylog, NULL, _IOLBF, 0);   /* the watchdog exits with _Exit */
    memset(op, 0, sizeof op);
    memset(ch, 0, sizeof ch);
    for (int i = 0; i < 18; i++) { op[i].env = 96; op[i].state = EG_OFF; }
    wse = rhythm = am_deep = vib_deep = nts = 0;
    t1_val = t2_val = t_ctrl = status = 0;
    t1_acc = t2_acc = 0;
}

/* ---- envelope -------------------------------------------------------------- */

static int rate_offset(int s)
{
    Chan *c = &ch[slot_chan[s]];
    int rof = c->block * 2 + ((c->fnum >> (nts ? 8 : 9)) & 1);
    return op[s].ksr ? rof : rof >> 2;
}

/* Seconds for a decay/release at this 4-bit rate to fall 96 dB (datasheet:
 * 39.28 s at rate 1, halving per step; the KSR offset adds quarter steps). */
static double decay_seconds(int r4, int s)
{
    if (r4 == 0) return 0;
    int rate = r4 * 4 + rate_offset(s);
    if (rate > 63) rate = 63;
    if (rate >= 60) return 0.00051;
    return 39.28 / pow(2.0, (double)(rate / 4 - 1)) * 4.0 / (4 + (rate & 3));
}

/* Seconds for an attack at this rate (2826 ms at rate 1, halving per step). */
static double attack_seconds(int r4, int s)
{
    if (r4 == 0) return -1;
    int rate = r4 * 4 + rate_offset(s);
    if (rate > 63) rate = 63;
    if (rate >= 60) return 0;
    return 2.826 / pow(2.0, (double)(rate / 4 - 1)) * 4.0 / (4 + (rate & 3));
}

static void eg_step(int s)
{
    Op *o = &op[s];
    const double fs = OPL2_RATE;
    switch (o->state) {
    case EG_ATTACK: {
        double t = attack_seconds(o->ar, s);
        if (t < 0) break;                         /* AR=0: never rises */
        if (t == 0) { o->env = 0; o->state = EG_DECAY; break; }
        /* exponential approach toward 0 dB: about 8 time constants in t */
        double k = 1.0 - exp(-8.0 / (t * fs));
        o->env -= (o->env + 0.5) * k;
        if (o->env <= 0.05) { o->env = 0; o->state = EG_DECAY; }
        break;
    }
    case EG_DECAY: {
        double sl = o->sl == 15 ? 93 : o->sl * 3.0;
        double t = decay_seconds(o->dr, s);
        if (t > 0) o->env += 96.0 / (t * fs);
        if (o->env >= sl) { o->env = sl; o->state = EG_SUSTAIN; }
        break;
    }
    case EG_SUSTAIN:
        if (!o->egt) {                            /* percussive: keeps falling */
            double t = decay_seconds(o->rr, s);
            if (t > 0) o->env += 96.0 / (t * fs);
        }
        break;
    case EG_RELEASE: {
        double t = decay_seconds(o->rr, s);
        if (t > 0) o->env += 96.0 / (t * fs);
        break;
    }
    }
    if (o->env >= 96) { o->env = 96; if (o->state == EG_RELEASE) o->state = EG_OFF; }
}

static void key_on(int s, int src)
{
    Op *o = &op[s];
    if (!o->key) { o->state = EG_ATTACK; o->phase = 0; }
    o->key |= src;
}

static void key_off(int s, int src)
{
    Op *o = &op[s];
    if (!o->key) return;
    o->key &= ~src;
    if (!o->key && o->state != EG_OFF) o->state = EG_RELEASE;
}

/* ---- registers ------------------------------------------------------------- */

void opl2_write_index(uint8_t r) { reg_index = r; }

void opl2_write_data(uint8_t v)
{
    int r = reg_index;
    if (r == 0x01) { wse = (v >> 5) & 1; return; }
    if (r == 0x02) { t1_val = v; return; }
    if (r == 0x03) { t2_val = v; return; }
    if (r == 0x04) {
        if (v & 0x80) { status = 0; return; }          /* reset IRQ flags */
        t_ctrl = v;
        if (v & 1) t1_acc = 0;
        if (v & 2) t2_acc = 0;
        return;
    }
    if (r == 0x08) { nts = (v >> 6) & 1; return; }
    if (r >= 0x20 && r <= 0xF5) {
        int grp = r & 0xE0, off = r & 0x1F, s = slot_of(off);
        if (grp != 0xA0 && grp != 0xC0 && s >= 0) {
            Op *o = &op[s];
            switch (grp) {
            case 0x20: o->am = v >> 7; o->vib = (v >> 6) & 1; o->egt = (v >> 5) & 1;
                       o->ksr = (v >> 4) & 1; o->mult = v & 15; break;
            case 0x40: o->ksl = v >> 6; o->tl = v & 63; break;
            case 0x60: o->ar = v >> 4; o->dr = v & 15; break;
            case 0x80: o->sl = v >> 4; o->rr = v & 15; break;
            case 0xE0: o->ws = v & 3; break;
            }
            return;
        }
    }
    if (r >= 0xA0 && r <= 0xA8) { ch[r - 0xA0].fnum = (ch[r - 0xA0].fnum & 0x300) | v; return; }
    if (r >= 0xB0 && r <= 0xB8) {
        int c = r - 0xB0;
        ch[c].fnum = (ch[c].fnum & 0xFF) | ((v & 3) << 8);
        ch[c].block = (v >> 2) & 7;
        int k = (v >> 5) & 1;
        if (k && !ch[c].keyon) {
            key_on(mod_slot(c), 1); key_on(car_slot(c), 1);
            if (keylog) fprintf(keylog, "%d %d %d %.2f\n", c, ch[c].fnum, ch[c].block, keylog_ms());
        }
        if (!k && ch[c].keyon) { key_off(mod_slot(c), 1); key_off(car_slot(c), 1); }
        ch[c].keyon = k;
        return;
    }
    if (r == 0xBD) {
        am_deep = v >> 7; vib_deep = (v >> 6) & 1;
        rhythm = (v >> 5) & 1;
        if (rhythm) {
            /* BD: ch6 both ops; SD: ch7 car; TT: ch8 mod; CY: ch8 car; HH: ch7 mod */
            struct { int bit, s1, s2; } rk[5] = {
                {0x10, 12, 15}, {0x08, 16, -1}, {0x04, 14, -1}, {0x02, 17, -1}, {0x01, 13, -1} };
            for (int i = 0; i < 5; i++) {
                if (v & rk[i].bit) { key_on(rk[i].s1, 2); if (rk[i].s2 >= 0) key_on(rk[i].s2, 2); }
                else { key_off(rk[i].s1, 2); if (rk[i].s2 >= 0) key_off(rk[i].s2, 2); }
            }
        }
        return;
    }
    if (r >= 0xC0 && r <= 0xC8) { ch[r - 0xC0].fb = (v >> 1) & 7; ch[r - 0xC0].con = v & 1; return; }
}

uint8_t opl2_read_status(void)
{
    return status;
}

void opl2_tick_us(double us)
{
    if (t_ctrl & 1) {
        t1_acc += us;
        double period = 80.0 * (256 - t1_val);
        while (t1_acc >= period) {
            t1_acc -= period;
            if (!(t_ctrl & 0x40)) status |= 0xC0;
        }
    }
    if (t_ctrl & 2) {
        t2_acc += us;
        double period = 320.0 * (256 - t2_val);
        while (t2_acc >= period) {
            t2_acc -= period;
            if (!(t_ctrl & 0x20)) status |= 0xA0;
        }
    }
}

/* ---- synthesis ------------------------------------------------------------- */

static double wave(int ws, double ph)        /* ph in cycles, any value */
{
    ph -= floor(ph);
    double s = sin(2 * M_PI * ph);
    if (!wse) return s;
    switch (ws) {
    case 1: return s > 0 ? s : 0;                          /* half sine */
    case 2: return fabs(s);                                /* abs sine */
    case 3: return (fmod(ph, 0.5) < 0.25) ? fabs(s) : 0;   /* quarter pulses */
    }
    return s;
}

static double op_gain(int s, int c, double trem_db)
{
    Op *o = &op[s];
    double att = o->env + o->tl * 0.75;
    if (o->ksl) {
        double k = ksl_tab[ch[c].fnum >> 6] - 6.0 * (7 - ch[c].block);
        if (k > 0) {
            static const double sc[4] = { 0, 0.5, 0.25, 1.0 };   /* 3, 1.5, 6 dB/oct */
            att += k * sc[o->ksl];
        }
    }
    if (o->am) att += trem_db;
    if (att >= 96) return 0;
    return pow(10.0, -att / 20.0);
}

static void advance_phase(int s, int c, double vib_cents)
{
    Op *o = &op[s];
    double f = ch[c].fnum * pow(2.0, ch[c].block - 20) * mult_tab[o->mult];   /* cycles per sample */
    if (o->vib) f *= pow(2.0, vib_cents / 1200.0);
    o->phase += f;
    o->phase -= floor(o->phase);
}

/* One operator's output, with `pm` cycles of phase modulation. */
static double op_out(int s, int c, double pm, double trem_db)
{
    Op *o = &op[s];
    if (o->state == EG_OFF) return 0;
    double g = op_gain(s, c, trem_db);
    return g ? g * wave(o->ws, o->phase + pm) : 0;
}

static double channel(int c, double trem_db)
{
    int m = mod_slot(c), k = car_slot(c);
    Op *mo = &op[m];
    double fbm = ch[c].fb ? (mo->out1 + mo->out2) * 0.5 * pow(2.0, ch[c].fb - 7) * 4.0 : 0;
    double mv = op_out(m, c, fbm, trem_db);
    mo->out2 = mo->out1; mo->out1 = mv;
    if (ch[c].con) return mv + op_out(k, c, 0, trem_db);
    return op_out(k, c, mv * 4.0, trem_db);
}

void opl2_render(int16_t *out, int n)
{
    for (int i = 0; i < n; i++) {
        trem_phase += 3.7 / OPL2_RATE; if (trem_phase >= 1) trem_phase -= 1;
        vib_phase  += 6.1 / OPL2_RATE; if (vib_phase >= 1) vib_phase -= 1;
        double trem_db = (am_deep ? 4.8 : 1.0) * 0.5 * (1 - cos(2 * M_PI * trem_phase));
        double vib_cents = (vib_deep ? 14.0 : 7.0) * sin(2 * M_PI * vib_phase);

        for (int s = 0; s < 18; s++) {
            eg_step(s);
            advance_phase(s, slot_chan[s], vib_cents);
        }

        double mix = 0;
        int melodic = rhythm ? 6 : 9;
        for (int c = 0; c < melodic; c++) mix += channel(c, trem_db);

        if (rhythm) {
            /* noise: 23-bit LFSR */
            noise = (noise >> 1) | (((noise ^ (noise >> 14)) & 1) << 22);
            int nb = noise & 1;
            mix += 2.0 * channel(6, trem_db);                            /* bass drum */
            /* hi-hat (ch7 mod) and cymbal (ch8 car) share a phase-derived square */
            double p7 = op[13].phase, p8 = op[17].phase;
            int b = ((p7 * 1024) > 512) ^ ((p8 * 1024) > 512);
            double hh = (b ^ nb) ? 1 : -1, cy = b ? 1 : -1;
            mix += 2.0 * op_gain(13, 7, trem_db) * hh * (op[13].state != EG_OFF) * 0.5;
            mix += 2.0 * op_gain(17, 8, trem_db) * cy * (op[17].state != EG_OFF) * 0.5;
            /* snare (ch7 car): tone flipped by noise */
            double sd = wave(op[16].ws, op[16].phase) * (nb ? 1 : -1);
            mix += 2.0 * op_gain(16, 7, trem_db) * sd * (op[16].state != EG_OFF);
            /* tom-tom (ch8 mod) */
            mix += 2.0 * op_out(14, 8, 0, trem_db);
        }

        double v = mix * 0.12 * 32767;
        if (v > 32767) v = 32767;
        if (v < -32768) v = -32768;
        out[i] = (int16_t)v;
    }
}

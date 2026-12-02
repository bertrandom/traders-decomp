/*
 * crt_native.c - Borland C runtime routines Traders runs natively instead of
 * lifted (see OVERRIDES in tools/lift_traders.py for why each one).
 *
 * Each keeps its fn_XXXXX name (image offset) and the guest-visible effect of
 * the original: registers, DGROUP globals and the guest stack.
 */
#include "recomp/cpu.h"
#include "recomp/runtime16.h"
#include "gen/recomp_all.h"
#include "host.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* Where c0's globals sit in DGROUP; the same _setargv is linked into both
 * programs (Turbo C++ 1.0 in T.EXE, Borland C++ 2.0 in FXDRIVER.EXE). */
typedef struct {
    uint16_t argc, argv_off, argv_seg;
    uint16_t envlng;            /* offset of the env's terminating NUL pair, from c0 */
    uint16_t envseg, psp, osmajor;
    uint16_t sa_argc, sa_argv, sa_ss;   /* _setargv's own copies */
} C0Layout;

static const C0Layout T_C0  = { 0x69, 0x6B, 0x6D, 0x73, 0x75, 0x79, 0x7B, 0x1594, 0x1596, 0x1598 };
static const C0Layout FX_C0 = { 0x6B, 0x6D, 0x6F, 0x75, 0x77, 0x7B, 0x7D, 0x055E, 0x0560, 0x0562 };

/* _setargv (image 0x05F73).
 *
 * The original is entered by a near call from the startup's init walker with
 * two of the walker's words above the return address. It pops all three,
 * copies argv[0] (the program path after the environment, DOS 3+) and the
 * command tail onto the stack, NUL-splits the tail on blanks (`"` quoting and
 * `\"` escapes as Borland does), allocates argv[] below that, pushes the two
 * words back and jumps to the return address. Net: SP lowered by the strings
 * and the array, the two words on top, argc/argv set. */
static void setargv(CPU *cpu, const C0Layout *L)
{
    uint16_t ds = cpu->ds;
    (void)pop16(cpu);                       /* return address (0xFFFF: lifted) */
    uint16_t w1 = pop16(cpu), w2 = pop16(cpu);

    /* argv[0] */
    char prog[128] = "";
    if (mem_read8(cpu, ds, L->osmajor) >= 3) {
        uint16_t es = mem_read16(cpu, ds, L->envseg);
        uint16_t o = (uint16_t)(mem_read16(cpu, ds, L->envlng) + 2);
        int n = 0;
        while (n < 127 && (prog[n] = (char)mem_read8(cpu, es, (uint16_t)(o + n))) != 0) n++;
        prog[n] = 0;
    }

    /* the command tail, split as Borland's parser does */
    uint16_t psp = mem_read16(cpu, ds, L->psp);
    int tl = mem_read8(cpu, psp, 0x80);
    char tail[130], args[260];
    for (int i = 0; i < tl && i < 127; i++) tail[i] = (char)mem_read8(cpu, psp, (uint16_t)(0x81 + i));
    if (tl > 127) tl = 127;
    int na = 0, alen = 0, i = 0;
    while (i < tl) {
        while (i < tl && (tail[i] == ' ' || tail[i] == '\t')) i++;
        if (i >= tl || tail[i] == '\r') break;
        int quoted = 0;
        while (i < tl && tail[i] != '\r' && (quoted || (tail[i] != ' ' && tail[i] != '\t'))) {
            if (tail[i] == '\\' && i + 1 < tl && tail[i + 1] == '"') { args[alen++] = '"'; i += 2; continue; }
            if (tail[i] == '"') { quoted = !quoted; i++; continue; }
            args[alen++] = tail[i++];
        }
        args[alen++] = 0;
        na++;
    }

    /* strings block: argv[0] then the arguments, rounded to a word */
    int plen = (int)strlen(prog) + 1;
    int blk = (plen + alen + 1) & ~1;
    uint16_t sp = (uint16_t)(cpu->sp - blk);
    uint16_t ss = cpu->ss;
    for (int k = 0; k < plen; k++) mem_write8(cpu, ss, (uint16_t)(sp + k), (uint8_t)prog[k]);
    for (int k = 0; k < alen; k++) mem_write8(cpu, ss, (uint16_t)(sp + plen + k), (uint8_t)args[k]);

    /* argv[]: argc far pointers and a NULL */
    int argc = 1 + na;
    uint16_t arr = (uint16_t)(sp - (argc + 1) * 4);
    uint16_t s = sp;
    for (int k = 0; k < argc; k++) {
        mem_write16(cpu, ss, (uint16_t)(arr + k * 4), s);
        mem_write16(cpu, ss, (uint16_t)(arr + k * 4 + 2), ss);
        while (mem_read8(cpu, ss, s)) s++;
        s++;
    }
    mem_write16(cpu, ss, (uint16_t)(arr + argc * 4), 0);
    mem_write16(cpu, ss, (uint16_t)(arr + argc * 4 + 2), 0);

    mem_write16(cpu, ds, L->sa_argc, (uint16_t)argc);
    mem_write16(cpu, ds, L->sa_argv, arr);
    mem_write16(cpu, ds, L->sa_ss, ss);
    mem_write16(cpu, ds, L->argc, (uint16_t)argc);
    mem_write16(cpu, ds, L->argv_off, arr);
    mem_write16(cpu, ds, L->argv_seg, ss);

    cpu->sp = arr;
    push16(cpu, w2);
    push16(cpu, w1);
}

void fn_05F73(CPU *cpu) { cpu->cs = SEG_0000; setargv(cpu, &T_C0); }    /* T.EXE */
void fx_02803(CPU *cpu) { cpu->cs = 0x9000;  setargv(cpu, &FX_C0); }   /* FXDRIVER, loaded at 9000 */

/* Borland 32-bit divide and modulo (image 0x05D19-0x05DB6).
 *
 * Arguments on the stack above the return frame: dividend (lo, hi), divisor
 * (lo, hi). Result in DX:AX; the routine pops its 8 bytes of arguments
 * (`retf 8`). op: bit 0 unsigned, bit 1 remainder. Signed results truncate
 * toward zero and a remainder takes the dividend's sign, as x86 IDIV and C do. */
static void long_divide(CPU *cpu, int op, int near)
{
    uint16_t ss = cpu->ss, sp = cpu->sp;
    int frame = near ? 2 : 4;
    uint32_t a = (uint32_t)mem_read16(cpu, ss, (uint16_t)(sp + frame)) |
                 ((uint32_t)mem_read16(cpu, ss, (uint16_t)(sp + frame + 2)) << 16);
    uint32_t b = (uint32_t)mem_read16(cpu, ss, (uint16_t)(sp + frame + 4)) |
                 ((uint32_t)mem_read16(cpu, ss, (uint16_t)(sp + frame + 6)) << 16);
    uint32_t r;
    if (b == 0) {
        recomp_div0("long");
        r = 0;
    } else if (op & 1) {
        r = (op & 2) ? a % b : a / b;
    } else {
        int32_t sa = (int32_t)a, sb = (int32_t)b;
        if (sb == -1) r = (op & 2) ? 0 : (uint32_t)(-(int64_t)sa);   /* no INT_MIN trap */
        else r = (uint32_t)((op & 2) ? sa % sb : sa / sb);
    }
    cpu->ax = (uint16_t)r;
    cpu->dx = (uint16_t)(r >> 16);
    cpu->sp = (uint16_t)(sp + frame + 8);
}

void fn_05D19(CPU *cpu) { cpu->cs = SEG_0000; long_divide(cpu, 0, 0); }   /* LDIV@    */
void fn_05D1D(CPU *cpu) { cpu->cs = SEG_0000; long_divide(cpu, 0, 1); }   /* N_LDIV@  */
void fn_05D20(CPU *cpu) { cpu->cs = SEG_0000; long_divide(cpu, 1, 0); }   /* LUDIV@   */
void fn_05D25(CPU *cpu) { cpu->cs = SEG_0000; long_divide(cpu, 1, 1); }   /* N_LUDIV@ */
void fn_05D28(CPU *cpu) { cpu->cs = SEG_0000; long_divide(cpu, 2, 0); }   /* LMOD@    */
void fn_05D2D(CPU *cpu) { cpu->cs = SEG_0000; long_divide(cpu, 2, 1); }   /* N_LMOD@  */
void fn_05D30(CPU *cpu) { cpu->cs = SEG_0000; long_divide(cpu, 3, 0); }   /* LUMOD@   */
/* The shared body, if something jumps to it directly: far frame, op in CX. */
void fn_05D33(CPU *cpu) { cpu->cs = SEG_0000; long_divide(cpu, cpu->cx & 3, 0); }

/* ---- the game's own asm helpers, native for speed --------------------------
 *
 * Both are byte loops over huge pointers (a segment step at each offset
 * wrap). Lifted, every byte costs the flags of each add and sbb and a
 * pointer normalisation: loading a picture took over ten seconds on the
 * Pocket's 49 MHz CPU. Natively each is a few cycles a byte. Checked against
 * the lifted versions on every call with TRAD_NATIVE_CHECK (CMake option of
 * the same name: work/native_check/). */

/* A far pointer on the stack, as a linear address. */
static uint32_t far_lin(CPU *cpu, uint16_t at)
{
    uint16_t off = mem_read16(cpu, cpu->ss, at), seg = mem_read16(cpu, cpu->ss, (uint16_t)(at + 2));
    return ((uint32_t)seg << 4) + off;
}

static int plain_range(uint32_t a, uint32_t n)   /* no video memory, in bounds */
{
    if (a + n > MEM_SIZE || a + n < a) return 0;
#ifdef RECOMP_MEM_HOOK
    if (a < RECOMP_HOOK_HI && a + n > RECOMP_HOOK_LO) return 0;
#endif
    return 1;
}
static uint8_t lin_rd(CPU *cpu, uint32_t a) { return mem_read8(cpu, (uint16_t)(a >> 4), (uint16_t)(a & 15)); }
static void lin_wr(CPU *cpu, uint32_t a, uint8_t v) { mem_write8(cpu, (uint16_t)(a >> 4), (uint16_t)(a & 15), v); }

#ifdef TRAD_NATIVE_CHECK
#define fn_29090 native_29090
#define fn_2917A native_2917A
#define fn_27CAB native_27CAB
#endif

/* huge memcpy (image 0x29090, 28BC:04D0): (src far, dst far, long count),
 * byte by byte forward, so an overlapping copy upward repeats like the
 * original. AL is the last byte; the count on the stack ends at 0. retf. */
void fn_29090(CPU *cpu)
{
    uint16_t sp = cpu->sp;
    uint32_t src = far_lin(cpu, (uint16_t)(sp + 4)), dst = far_lin(cpu, (uint16_t)(sp + 8));
    uint32_t n = (uint32_t)mem_read16(cpu, cpu->ss, (uint16_t)(sp + 12)) |
                 ((uint32_t)mem_read16(cpu, cpu->ss, (uint16_t)(sp + 14)) << 16);
    if (n) {      /* (a count of 0 would run 4 G times in the original) */
        if (plain_range(src, n) && plain_range(dst, n) && (dst <= src || dst >= src + n))
            memmove(cpu->mem + dst, cpu->mem + src, n);
        else
            for (uint32_t i = 0; i < n; i++) lin_wr(cpu, dst + i, lin_rd(cpu, src + i));
        cpu->al = lin_rd(cpu, src + n - 1);
    }
    mem_write16(cpu, cpu->ss, (uint16_t)(sp + 12), 0);
    mem_write16(cpu, cpu->ss, (uint16_t)(sp + 14), 0);
    cpu->cs = IMGSEG(0x28BC);
    cpu->sp = (uint16_t)(sp + 4);            /* retf */
}

/* PowerPacker 2.0 decrunch (image 0x2917A, 2917:000A): (src_end far, dst far,
 * efficiency far). src_end is the end of the packed file, whose last four
 * bytes are the unpacked length (24 bits, big endian) and the bits to skip;
 * the stream is read backwards from there, the output written backwards from
 * dst + length. Returns the length in DX:AX. Same byte order as the asm, so
 * an in-place decrunch overlaps the same way. */
/* The PowerPacker decrunch itself, shared with SHOWFILM's own copy of it
 * (sf_native.c): end, dst and eff linear. Returns the length. */
uint32_t pp_decrunch(CPU *cpu, uint32_t end, uint32_t dst, uint32_t eff)
{
    uint32_t len = ((uint32_t)lin_rd(cpu, end - 4) << 16) | ((uint32_t)lin_rd(cpu, end - 3) << 8) | lin_rd(cpu, end - 2);
    unsigned skip = lin_rd(cpu, end - 1);
    uint8_t offbits[4];
    for (int i = 0; i < 4; i++) offbits[i] = lin_rd(cpu, eff + (uint32_t)i);

    uint32_t in = end - 4, out = dst + len;
    uint32_t bitbuf = 0;
    unsigned bits = 0;
#define NEED(n) while (bits < (n)) { bitbuf |= (uint32_t)lin_rd(cpu, --in) << bits; bits += 8; }
#define GET(n, v) do { unsigned _n = (n); NEED(_n); (v) = 0; bits -= _n; \
        while (_n--) { (v) = ((v) << 1) | (bitbuf & 1); bitbuf >>= 1; } } while (0)
    uint32_t x, written = 0;
    GET(skip, x);
    while (written < len) {
        GET(1, x);
        if (x == 0) {
            uint32_t todo = 1;
            do { GET(2, x); todo += x; } while (x == 3);
            while (todo-- && written < len) { GET(8, x); lin_wr(cpu, --out, (uint8_t)x); written++; }
            if (written >= len) break;
        }
        GET(2, x);
        uint32_t todo = x + 2, off;
        unsigned ob = offbits[x];
        if (x == 3) {
            GET(1, x);
            if (x == 0) ob = 7;
            GET(ob, off);
            do { GET(3, x); todo += x; } while (x == 7);
        } else {
            GET(ob, off);
        }
        while (todo-- && written < len) { lin_wr(cpu, out - 1, lin_rd(cpu, out + off)); out--; written++; }
    }
#undef GET
#undef NEED
    return len;
}

/* The trading screens' sign, "FAT-MIKE'S PREIS:$", is painted into both of
 * their VGA sheets (V-AHANDG.PP, V-BHANDG.PP: 768 palette bytes, height,
 * width, then 320x256 chunky pixels); the English release kept the German
 * PREIS. It becomes PRICE as the sheet is unpacked, as Linel lettered it in
 * a later English edition (its V-AHANDE.PP and V-BHANDE.PP: the same sheets
 * but for these 53 pixels, which this reproduces exactly): P and R one
 * pixel to the right, I and E moved from PREIS, a C 3 wide, the colon and
 * the $ where they were. The letters come from the sheet itself; the sheets are
 * recognised by where their sign is and a hash of its 20x5 letter mask (one
 * colour: the pixel at P's top left), so no other picture is touched. */
static void sign_price(CPU *cpu, uint32_t dst, uint32_t len)
{
    static const struct { uint16_t x, y; } at[] = { { 10, 183 }, { 251, 32 } };
    static const char *const c_glyph[5] = { ".##", "#..", "#..", "#..", ".##" };
    if (len != 768 + 4 + 320 * 256 ||
        lin_rd(cpu, dst + 768) + 256 * lin_rd(cpu, dst + 769) != 256 ||
        lin_rd(cpu, dst + 770) + 256 * lin_rd(cpu, dst + 771) != 320) return;
    for (unsigned i = 0; i < sizeof at / sizeof at[0]; i++) {
        uint32_t base = dst + 772 + (uint32_t)at[i].y * 320 + at[i].x;
        uint8_t ink = lin_rd(cpu, base), m[5][20];
        uint32_t h = 2166136261u;
        for (int y = 0; y < 5; y++)
            for (int x = 0; x < 20; x++) {
                m[y][x] = lin_rd(cpu, base + (uint32_t)y * 320 + (uint32_t)x) == ink;
                h = (h ^ m[y][x]) * 16777619u;
            }
        if (h != 0x586CD757u) continue;
        uint8_t bg = lin_rd(cpu, base + 3);            /* P's top row is ###. */
        /* PREIS: P 0-3, R 5-8, E 10-12, I 14, S 16-19;
         * PRICE: P 1-4, R 6-9, I 11, C 13-15, E 17-19 */
        uint8_t n[5][20];
        for (int y = 0; y < 5; y++) {
            memset(n[y], 0, sizeof n[y]);
            for (int x = 0; x < 4; x++) { n[y][1 + x] = m[y][x]; n[y][6 + x] = m[y][5 + x]; }
            n[y][11] = m[y][14];
            for (int x = 0; x < 3; x++) { n[y][13 + x] = c_glyph[y][x] == '#'; n[y][17 + x] = m[y][10 + x]; }
        }
        for (int y = 0; y < 5; y++)
            for (int x = 0; x < 20; x++)
                if (n[y][x] != m[y][x])
                    lin_wr(cpu, base + (uint32_t)y * 320 + (uint32_t)x, n[y][x] ? ink : bg);
        fprintf(stderr, "[pp] the trading sheet's sign: PREIS -> PRICE\n");
    }
}

void fn_2917A(CPU *cpu)
{
    uint16_t sp = cpu->sp;
    uint32_t end = far_lin(cpu, (uint16_t)(sp + 4)), dst = far_lin(cpu, (uint16_t)(sp + 8));
    uint32_t eff = far_lin(cpu, (uint16_t)(sp + 12));
    uint32_t len = pp_decrunch(cpu, end, dst, eff);
#ifndef TRAD_NATIVE_CHECK   /* (that build compares this routine with its lifted body) */
    sign_price(cpu, dst, len);
#endif
    cpu->ax = (uint16_t)len;
    cpu->dx = (uint16_t)(len >> 16);
    cpu->es = (uint16_t)(dst >> 4);   /* (les di: an approximation; ES is scratch) */
    cpu->cs = IMGSEG(0x2917);
    cpu->sp = (uint16_t)(sp + 4);            /* retf */
}

/* chunky rows to Mode X planes, in place (image 0x27CAB, 24C3:307B):
 * (buffer far, width, rows). Instruction for instruction, without the flags:
 *
 *     les di, ds:[2BDA]          ; the temp buffer (DS = DGROUP)
 *     lds si, [bp+6]             ; the picture
 *     mov dx, [bp+A]             ; width
 * row: push di / push si
 *     rep movsw (width/2)        ; the row to the temp buffer
 *     sub di, dx / sub si, dx    ; both back at the start
 *     mov bl, 4
 * plane: push di
 *     cx = width/4: mov al, es:[di] / mov ds:[si], al / inc si / add di, 4 / loop
 *     pop di / inc di / dec bl / jne plane
 *     pop si / pop di
 *     ds += width/16             ; mov ax, ds / add ax, bx / mov ds, ax
 *     dec word [bp+C] / jne row
 */
void fn_27CAB(CPU *cpu)
{
    uint16_t sp = cpu->sp, dg = IMGSEG(0x29D2);
    uint16_t di = mem_read16(cpu, dg, 0x2BDA), es = mem_read16(cpu, dg, 0x2BDC);
    uint16_t si = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 4)), ds = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 6));
    uint16_t dx = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 8));
    uint16_t rows = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 10));
    uint16_t bx = 0, ax = cpu->ax;
    do {
        uint16_t di0 = di, si0 = si;
        uint32_t words = (uint32_t)(dx >> 1);              /* rep movsw (CX = 0: none) */
        uint32_t src = ((uint32_t)ds << 4) + si, dst = ((uint32_t)es << 4) + di;
        if ((uint32_t)si + words * 2 <= 0x10000u && (uint32_t)di + words * 2 <= 0x10000u &&
            plain_range(src, words * 2) && plain_range(dst, words * 2) && (dst + words * 2 <= src || src + words * 2 <= dst)) {
            memcpy(cpu->mem + dst, cpu->mem + src, words * 2);
            si = (uint16_t)(si + words * 2); di = (uint16_t)(di + words * 2);
        } else {
            for (uint32_t i = 0; i < words; i++) {
                mem_write16(cpu, es, di, mem_read16(cpu, ds, si));
                si = (uint16_t)(si + 2); di = (uint16_t)(di + 2);
            }
        }
        di = (uint16_t)(di - dx); si = (uint16_t)(si - dx);
        for (int bl = 4; bl; bl--) {
            uint16_t dip = di;
            uint32_t cx = (uint32_t)(dx >> 2) ? (uint32_t)(dx >> 2) : 0x10000u;
            uint32_t sbase = (uint32_t)ds << 4, ebase = (uint32_t)es << 4;
            if ((uint32_t)si + cx <= 0x10000u && (uint32_t)di + 4 * cx <= 0x10000u &&
                plain_range(sbase + si, cx) && plain_range(ebase + di, 4 * cx)) {
                uint8_t *o = cpu->mem + sbase + si;
                const uint8_t *in = cpu->mem + ebase + di;
                for (uint32_t k = 0; k < cx; k++) o[k] = in[4 * k];
                ax = (uint16_t)((ax & 0xFF00) | in[4 * (cx - 1)]);
                si = (uint16_t)(si + cx); di = (uint16_t)(di + 4 * cx);
            } else {
                for (uint32_t k = 0; k < cx; k++) {
                    uint8_t v = mem_read8(cpu, es, di);
                    mem_write8(cpu, ds, si, v);
                    ax = (uint16_t)((ax & 0xFF00) | v);
                    si++; di = (uint16_t)(di + 4);
                }
            }
            di = (uint16_t)(dip + 1);
        }
        si = si0; di = di0;
        bx = (uint16_t)(dx >> 4);
        ax = (uint16_t)(ds + bx);
        ds = ax;
    } while (--rows);
    mem_write16(cpu, cpu->ss, (uint16_t)(sp + 10), 0);
    cpu->ax = ax;
    cpu->bx = bx;
    cpu->cx = 0;
    cpu->dx = dx;
    cpu->es = es;
    cpu->cs = SEG_24C3;
    cpu->sp = (uint16_t)(sp + 4);            /* retf: DS, SI, DI were pushed and popped */
}

#ifdef TRAD_NATIVE_CHECK
/* Each call runs twice from the same state: the lifted body (the original,
 * tools/native_check/lifted.c) on a copy of the machine, the native one on
 * the real machine; the registers and the whole 1 MB must agree. */
#undef fn_29090
#undef fn_2917A
#undef fn_27CAB
#include <stdio.h>
#include <stdlib.h>
void fn_29090_lifted(CPU *cpu);
void fn_2917A_lifted(CPU *cpu);
void fn_27CAB_lifted(CPU *cpu);

void native_check(CPU *cpu, void (*native)(CPU *), void (*lifted)(CPU *), const char *name)
{
    native_check_scratch(cpu, native, lifted, name, 0);
}

/* scratch_axdx: AX and DX are the routine's leftovers, which its caller
 * overwrites (SHOWFILM's decrunch leaves its bit reader's state in them) */
void native_check_scratch(CPU *cpu, void (*native)(CPU *), void (*lifted)(CPU *), const char *name, int scratch_axdx)
{
    static uint8_t *copy, *before;
    static uint32_t *planes0, *planes_ref;
    static unsigned long calls, bad;
    if (!copy) { copy = malloc(MEM_SIZE); before = malloc(MEM_SIZE); }
    /* the VGA planes live in vga.c: the lifted run's go aside, then the
     * planes as they were for the native run */
    size_t pbytes = 0x10000 * sizeof(uint32_t);
    if (!planes0) { planes0 = malloc(pbytes); planes_ref = malloc(pbytes); }
    memcpy(planes0, vga_planes(), pbytes);
    memcpy(copy, cpu->mem, MEM_SIZE);
    memcpy(before, cpu->mem, MEM_SIZE);
    CPU ref = *cpu;
    ref.mem = copy;
    /* no polls (timer interrupts, keys) inside the reference run: they would
     * run the game's handlers on the copy only */
    extern int g_recomp_tick_budget;
    int budget = g_recomp_tick_budget;
    g_recomp_tick_budget = 0x7FFFFFFF;
    lifted(&ref);
    g_recomp_tick_budget = budget;
    memcpy(planes_ref, vga_planes(), pbytes);
    memcpy(vga_planes(), planes0, pbytes);
    native(cpu);
    calls++;
    uint32_t pdiff = 0;
    for (uint32_t i = 0; i < 0x10000; i++) pdiff += vga_planes()[i] != planes_ref[i];
    int regs = (!scratch_axdx && (cpu->ax != ref.ax || cpu->dx != ref.dx)) || cpu->sp != ref.sp || cpu->bp != ref.bp ||
               cpu->si != ref.si || cpu->di != ref.di || cpu->ds != ref.ds || cpu->ss != ref.ss;
    /* below SS:SP is dead: the lifted body's pushes leave bytes there */
    uint32_t dead_lo = (uint32_t)cpu->ss << 4, dead_hi = dead_lo + cpu->sp;
    uint32_t first = MEM_SIZE, ndiff = 0;
    for (uint32_t i = 0; i < MEM_SIZE; i++)
        if (cpu->mem[i] != copy[i] && (i < dead_lo || i >= dead_hi)) { if (first == MEM_SIZE) first = i; ndiff++; }
    if (pdiff) fprintf(stderr, "[native-check] %s call %lu: %u plane words differ\n", name, calls + 0, (unsigned)pdiff);
    if (regs || ndiff || pdiff) {
        bad++;
        fprintf(stderr, "[native-check] %s call %lu MISMATCH: ax %04X/%04X dx %04X/%04X sp %04X/%04X "
                "si %04X/%04X di %04X/%04X ds %04X/%04X; %u bytes differ from %05X\n", name, calls,
                cpu->ax, ref.ax, cpu->dx, ref.dx, cpu->sp, ref.sp, cpu->si, ref.si, cpu->di, ref.di,
                cpu->ds, ref.ds, (unsigned)ndiff, (unsigned)first);
        if (getenv("TRAD_CHECK_DUMP")) {
            int shown = 0;
            for (uint32_t i = first; i < MEM_SIZE && shown < 24; i++)
                if (cpu->mem[i] != copy[i] && (i < dead_lo || i >= dead_hi)) {
                    fprintf(stderr, "    %05X native %02X lifted %02X (was %02X)\n", (unsigned)i, cpu->mem[i], copy[i], before[i]);
                    shown++;
                }
        }
    } else if (calls <= 4 || calls % 50 == 0)
        fprintf(stderr, "[native-check] %s call %lu ok (%lu calls checked, %lu mismatches)\n", name, calls, calls, bad);
}

void fn_29090(CPU *cpu) { native_check(cpu, native_29090, fn_29090_lifted, "huge memcpy"); }
void fn_2917A(CPU *cpu) { native_check(cpu, native_2917A, fn_2917A_lifted, "PP decrunch"); }
void fn_27CAB(CPU *cpu) { native_check(cpu, native_27CAB, fn_27CAB_lifted, "chunky to planar"); }
#endif

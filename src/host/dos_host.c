/*
 * dos_host.c - the machine Traders runs on, shared by every front end.
 *
 * Moved out of main.c so that the desktop (SDL, main.c) and the Analogue
 * Pocket firmware (../traders-pocket/firmware) run the same DOS: the loader
 * (PSP, environment, relocations), the PIT, interrupt delivery to the
 * guest's own handlers, the BIOS stub vectors, the dispatcher fallback
 * (int86 thunks, the T.EXE <-> FXDRIVER hand-off), resident drivers, and the
 * delivery of INT 8 / INT 9 from the poll every lifted loop makes.
 *
 * A front end supplies (host.h): host_us(), host_on_exit(), and calls
 * host_poll_irqs() from its pump. Keys come in with host_key().
 */
#include "recomp/cpu.h"
#include "recomp/runtime16.h"
#include "gen/recomp_all.h"
#include "host.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

DosState g_dos;
CPU *g_cpu;

static void host_service(CPU *cpu, uint8_t num);
static void host_int21(CPU *cpu);
static int guest_vector(uint8_t n, uint16_t *seg, uint16_t *off);

/* ---- loader --------------------------------------------------------------- */

char g_cmdtail[128];   /* " VGA BEEPER" -- what DOS puts at PSP:81 */

static uint16_t g_top_seg = 0x9000;   /* PSP:[2] of the program being loaded */

int trad_load_image(CPU *cpu, const char *path, uint16_t load_seg)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); return -1; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *file = malloc((size_t)sz);
    if (!file || fread(file, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); return -1; }
    fclose(f);

#define W(o) ((uint16_t)(file[(o)] | (file[(o) + 1] << 8)))
    uint16_t cblp = W(2), cp = W(4), nrel = W(6), hdrp = W(8);
    uint16_t ss = W(0x0E), sp = W(0x10), ip = W(0x14), cs = W(0x16), lfarlc = W(0x18);
    uint32_t hdr = (uint32_t)hdrp * 16;
    uint32_t img = (uint32_t)(cp - 1) * 512 + (cblp ? cblp : 512) - hdr;
    uint32_t base = (uint32_t)load_seg << 4;

    memcpy(cpu->mem + base, file + hdr, img);
    for (unsigned i = 0; i < nrel; i++) {
        uint16_t ro = W(lfarlc + 4 * i), rs = W(lfarlc + 4 * i + 2);
        uint32_t a = base + ((uint32_t)rs << 4) + ro;
        uint16_t w = (uint16_t)(cpu->mem[a] | (cpu->mem[a + 1] << 8)) + load_seg;
        cpu->mem[a] = (uint8_t)w; cpu->mem[a + 1] = (uint8_t)(w >> 8);
    }
#undef W
    free(file);

    /* PSP right below the image, environment above conventional memory's
     * reserved top. Borland's c0 reads PSP:[2] (top of memory), PSP:[2C]
     * (environment) and the command tail at PSP:80. */
    const uint16_t psp_seg = (uint16_t)(load_seg - 0x10);
    const uint16_t top_seg = g_top_seg;
    const uint16_t env_seg = 0x9F00;
    uint8_t *psp = cpu->mem + ((uint32_t)psp_seg << 4);
    memset(psp, 0, 0x100);
    psp[0] = 0xCD; psp[1] = 0x20;
    psp[2] = (uint8_t)top_seg; psp[3] = top_seg >> 8;
    psp[0x2C] = (uint8_t)env_seg; psp[0x2D] = env_seg >> 8;
    size_t tl = strlen(g_cmdtail);
    psp[0x80] = (uint8_t)tl;
    memcpy(psp + 0x81, g_cmdtail, tl);
    psp[0x81 + tl] = 0x0D;

    uint8_t *env = cpu->mem + ((uint32_t)env_seg << 4);
    memset(env, 0, 0x200);
    static const char envs[] = "COMSPEC=C:\\COMMAND.COM\0PATH=C:\\DOS\0BLASTER=A220 I5 D1 T3\0\0";
    memcpy(env, envs, sizeof envs - 1);
    uint8_t *e = env + sizeof envs - 1;
    e[0] = 1; e[1] = 0;                         /* one string follows: our path */
    strcpy((char *)e + 2, "C:\\TRADERS\\T.EXE");

    cpu->cs = (uint16_t)(cs + load_seg); cpu->ip = ip;
    cpu->ss = (uint16_t)(ss + load_seg); cpu->sp = sp;
    cpu->ds = cpu->es = psp_seg;
    g_dos.psp_seg = psp_seg;
    if (g_dos.mem_top < 0x9E00) g_dos.mem_top = 0x9E00;   /* DOS 48h pool: 9E00-9F00 */
    printf("[load] %s: image %u bytes at %04X:0000, %u relocs, CS:IP=%04X:%04X SS:SP=%04X:%04X\n",
           path, (unsigned)img, load_seg, nrel, cpu->cs, cpu->ip, cpu->ss, cpu->sp);
    return 0;
}

/* ---- odds and ends the lifted code calls ----------------------------------- */

void recomp_div0(const char *kind)
{
    fprintf(stderr, "[cpu] divide by zero (%s) at %04X:%04X\n", kind,
            g_cpu ? g_cpu->cs : 0, g_cpu ? g_cpu->ip : 0);
}

int cpu_lar(CPU *cpu, uint16_t sel, uint32_t *out)
{
    (void)cpu; (void)sel; *out = 0;
    return 0;
}

/* ---- keyboard: raw scancodes for the guest's INT 9 ------------------------- */

static uint8_t g_scq[64];
static int g_sch, g_sct;
static uint8_t g_port60;

void scancode_push(uint8_t sc)
{
    int n = (g_sct + 1) % (int)sizeof g_scq;
    if (n != g_sch) { g_scq[g_sct] = sc; g_sct = n; }
}

/* A key going down or up: the raw code for INT 9, and on a press the BIOS
 * buffer for INT 16h (scan code high, ASCII low). */
void host_key(uint8_t sc, uint8_t ascii, int down)
{
    if (sc) scancode_push(down ? sc : (uint8_t)(sc | 0x80));
    if (down && (sc || ascii)) keyboard_push(&g_dos.keyboard, sc, ascii);
}

/* ---- ports ----------------------------------------------------------------- */

static unsigned g_pit_div = 65536;   /* INT 8 runs at 1193182 / divisor Hz */
static int g_pit_phase;               /* lo/hi flip-flop */
static int g_pit_access;              /* 1 lo, 2 hi, 3 lo then hi */
static uint8_t g_pit_lo;

uint8_t port_in8(CPU *cpu, uint16_t port)
{
    switch (port) {
    case 0x60: return g_port60;
    case 0x64: return 0x14;              /* output buffer empty, system flag */
    }
    uint8_t v;
    if (vga_port_in(port, &v)) return v;
    if (audio_port_in(port, &v)) return v;
    return dos_port_in8(cpu, port);
}

unsigned long g_spk_writes;
void port_out8(CPU *cpu, uint16_t port, uint8_t val)
{
    if (port == 0x42 || port == 0x61) g_spk_writes++;
    static int verbose = -1;
    if (verbose < 0) verbose = getenv("TRAD_PORTLOG") != NULL;
    if (verbose) {
        /* each distinct (port, value) once; allocated only when logging (a
         * static table would be 1 MB of every Pocket save state) */
        static uint8_t (*seen)[256];
        if (!seen) seen = calloc(0x400, sizeof *seen);
        if (seen && port < 0x400 && !seen[port][val]) {
            seen[port][val] = 1;
            fprintf(stderr, "[port] out %03X <- %02X\n", port, val);
        }
    }
    if (vga_port_out(port, val)) return;
    if (audio_port_out(port, val)) return;
    /* PIT channel 0: the rate the guest's INT 8 handler expects to run at.
     * Like the chip: a control word sets the access mode (lo, hi, lo/hi) and
     * resets the byte flip-flop; after that every write to 40h is a counter
     * byte, so a program can change the rate with two `out 40h` alone. */
    if (port == 0x43 && (val >> 6) == 0) {
        int access = (val >> 4) & 3;
        if (access) { g_pit_access = access; g_pit_phase = 0; }    /* 0 = latch command */
    }
    if (port == 0x40 && g_pit_access) {
        unsigned d = g_pit_div & 0xFFFF;
        if (g_pit_access == 1) d = (d & 0xFF00) | val;
        else if (g_pit_access == 2) d = (d & 0x00FF) | (val << 8);
        else if (g_pit_phase == 0) { g_pit_lo = val; g_pit_phase = 1; return; }
        else { d = g_pit_lo | (val << 8); g_pit_phase = 0; }
        unsigned nd = d ? d : 65536;
        if (nd != g_pit_div && getenv("TRAD_VERBOSE"))
            fprintf(stderr, "[pit] channel 0 divisor %u\n", nd);
        g_pit_div = nd;
    }
    dos_port_out8(cpu, port, val);
}

uint16_t port_in16(CPU *cpu, uint16_t port)
{
    return (uint16_t)(port_in8(cpu, port) | (port_in8(cpu, (uint16_t)(port + 1)) << 8));
}

void port_out16(CPU *cpu, uint16_t port, uint16_t val)
{
    port_out8(cpu, port, (uint8_t)val);
    port_out8(cpu, (uint16_t)(port + 1), (uint8_t)(val >> 8));
}

/* ---- interrupts ------------------------------------------------------------ */

/* A vector the guest pointed into its own code (INT 21h/25h). */
static int guest_vector(uint8_t n, uint16_t *seg, uint16_t *off)
{
    uint32_t v = g_dos.ivt[n];
    *seg = (uint16_t)(v >> 16); *off = (uint16_t)v;
    return *seg >= LOAD_SEG && *seg < 0x9E00;    /* T.EXE, or a resident driver up to 9E00 */
}

/* Run a guest interrupt handler as the hardware would: FLAGS, CS, IP pushed,
 * IF cleared, every register preserved around it (iret restores what the
 * handler pushed; we restore the rest so the interrupted C frame is intact). */
static int g_in_irq;
unsigned long g_int8_count, g_fx_ticks, g_fx_calls;
static void raise_guest_irq(CPU *cpu, uint8_t n)
{
    uint16_t seg, off;
    if (g_in_irq || !guest_vector(n, &seg, &off)) return;
    CPU save = *cpu;
    g_in_irq = 1;
    push16(cpu, cpu->flags);
    push16(cpu, cpu->cs);
    push16(cpu, 0xFFFF);
    cpu->flags &= (uint16_t)~FLAG_IF;
    recomp_dispatch(cpu, seg, off);
    uint8_t *mem = cpu->mem;
    *cpu = save;
    cpu->mem = mem;
    g_in_irq = 0;
}

/* Run a guest interrupt handler for a software INT. lift16 compiles `iret` as
 * a bare return that leaves FLAGS/CS/IP on the stack, so unwind it here as
 * the CPU would, with FLAGS from the stacked copy (handlers return status
 * there). If the handler chained to the BIOS/DOS stub, that already
 * returned (retf 2) and SP is back: keep the flags it set. */
static void guest_int(CPU *cpu, uint16_t seg, uint16_t off)
{
    uint16_t sp0 = cpu->sp, ss0 = cpu->ss;
    push16(cpu, cpu->flags);
    push16(cpu, cpu->cs);
    push16(cpu, 0xFFFF);
    recomp_dispatch(cpu, seg, off);
    if (cpu->sp != sp0)
        cpu->flags = mem_read16(cpu, ss0, (uint16_t)(sp0 - 2));
    cpu->ss = ss0;
    cpu->sp = sp0;
}

/* INT 21h from any program: a resident hook sees it first, as under DOS.
 * Traders hooks it to keep its timer in front -- a driver's setvect(8) is
 * turned into "chain behind me" -- so this decides the music's tempo. */
void dos_int21(CPU *cpu)
{
    uint16_t seg, off;
    if (guest_vector(0x21, &seg, &off)) guest_int(cpu, seg, off);
    else host_int21(cpu);
}

void int_handler(CPU *cpu, uint8_t num)
{
    uint16_t seg, off;
    if (num == 0x64 && getenv("TRAD_VERBOSE"))
        fprintf(stderr, "[int64] ax=%04X bx=%04X cx=%04X dx=%04X\n", cpu->ax, cpu->bx, cpu->cx, cpu->dx);
    /* A software INT to a vector the game installed itself goes to the game. */
    if (num == 0x21) { dos_int21(cpu); return; }
    if (guest_vector(num, &seg, &off)) { guest_int(cpu, seg, off); return; }
    host_service(cpu, num);
}

/* The host's own BIOS/DOS services, for a vector no program has hooked. */
static void host_service(CPU *cpu, uint8_t num)
{
    switch (num) {
    case 0x10: bios_int10(cpu); return;
    case 0x16: bios_int16(cpu); return;
    case 0x21: host_int21(cpu); return;
    case 0x33: mouse_int33(cpu); return;
    case 0x1A:                                 /* BIOS time: CX:DX ticks */
        if (cpu->ah == 0) {
            uint32_t t = (uint32_t)(host_us() / 1000u * 182u / 10000u);
            cpu->cx = (uint16_t)(t >> 16); cpu->dx = (uint16_t)t; cpu->al = 0;
        }
        return;
    }
    dos_int_handler(cpu, num);
}

/* ---- code the program writes into data and calls ------------------------- */

/* Where the IVT points before any program hooks a vector: BIOS_SEG:BIOS_ISR+4n. */
#define BIOS_SEG 0xF000u
#define BIOS_ISR 0xE000u

/* A real PC boots with every vector pointing somewhere. Programs read them
 * and decide by what they find: FXDRIVER hooks INT 8 at install only when
 * the vector it reads is not null, and that decides the order of the timer
 * chain -- the game's 72.8 Hz handler in front, passing every 4th tick down
 * to the music driver at 18.2 Hz. With an empty table the driver hooked in
 * front instead and played four times too fast. */
static void bios_vectors(void)
{
    for (int n = 0; n < 256; n++)
        if (!g_dos.ivt[n]) g_dos.ivt[n] = (BIOS_SEG << 16) | (BIOS_ISR + 4 * n);
}

/* FXDRIVER lives at FX_SEG (see host_boot): its code is lifted as gen_fx/fx_*. */
#define FX_SEG   0x9000u
#define FX_TOP   0x9E00u
int  fx_dispatch(CPU *cpu, unsigned seg, unsigned off);
void fx_00000(CPU *cpu);

/* SHOWFILM, while T.EXE has it running (dos_exec below): gen_sf/sf_*. */
#define SF_SEG   0x7290u     /* tools/lift_showfilm.py LOAD_SEG */
#define SF_TOP   0x8FF0u     /* its memory ends below the music driver's PSP (image + minalloc: 8FEDh) */
int  sf_dispatch(CPU *cpu, unsigned seg, unsigned off);
void sf_00001(CPU *cpu);
static int g_in_exec;

int host_dispatch_fallback(CPU *cpu, unsigned seg, unsigned off)
{
    /* Into the other program: T.EXE calls FXDRIVER through INT 64h, and the
     * timer ISRs chain from one to the other (T.EXE -> FXDRIVER -> T.EXE ...).
     * Each dispatcher sends what it does not own here. Calls nest freely; the
     * only thing refused is routing an address that is already being routed,
     * which is a miss bouncing between the two dispatchers. */
    static uint32_t inflight[32];
    static int ninflight;
    uint32_t lin = ((uint32_t)seg << 4) + off;
    int owner = (g_in_exec && lin >= (SF_SEG << 4) && lin < (SF_TOP << 4)) ? 3
              : (lin >= (FX_SEG << 4) && lin < (FX_TOP << 4)) ? 2
              : (lin >= ((uint32_t)LOAD_SEG << 4) && lin < (FX_SEG << 4)) ? 1 : 0;
    int busy = 0;
    for (int i = 0; i < ninflight; i++) if (inflight[i] == lin) busy = 1;
    if (owner && !busy && ninflight < 32) {
        inflight[ninflight++] = lin;
        int r = owner == 3 ? sf_dispatch(cpu, seg, off)
              : owner == 2 ? fx_dispatch(cpu, seg, off) : recomp_dispatch(cpu, seg, off);
        if (owner == 2) { if (off == 0x1262) g_fx_ticks++; else g_fx_calls++; }
        ninflight--;
        if (r) return 1;
    }
    /* The BIOS's own interrupt handlers (see bios_vectors): a program that
     * chains to the vector it found there lands here. Do what the BIOS would
     * -- INT 8 also runs the user tick, INT 1Ch -- and iret. */
    if (seg == BIOS_SEG && off >= BIOS_ISR && off < BIOS_ISR + 0x400) {
        int n = (off - BIOS_ISR) / 4;
        uint16_t s1, o1;
        if (n == 0x08) {
            if (guest_vector(0x1C, &s1, &o1)) {           /* BIOS INT 8 runs INT 1Ch */
                uint16_t sp0 = cpu->sp;
                push16(cpu, cpu->flags); push16(cpu, cpu->cs); push16(cpu, 0xFFFF);
                recomp_dispatch(cpu, s1, o1);
                cpu->sp = sp0;
            }
            cpu->flags = mem_read16(cpu, cpu->ss, (uint16_t)(cpu->sp + 4));
            cpu->sp += 6;                                   /* iret */
            return 1;
        }
        /* A software service reached by a hook chaining to the original
         * vector: do it, and return as DOS/BIOS do (retf 2), keeping the
         * flags the service set -- CF is how they report errors. */
        if (n == 0x21) host_int21(cpu);
        else host_service(cpu, (uint8_t)n);
        cpu->sp += 6;
        return 1;
    }

    uint8_t b[8];
    for (int i = 0; i < 8; i++) b[i] = mem_read8(cpu, (uint16_t)seg, (uint16_t)(off + i));
    /* Borland int86x/intdosx: 55 CD nn 5D CB -- push bp; int nn; pop bp; retf.
     * Entered by a far call, so the frame on the stack is CS + IP. */
    if (b[0] == 0x55 && b[1] == 0xCD && b[3] == 0x5D && b[4] == 0xCB) {
        int_handler(cpu, b[2]);
        cpu->sp += 4;                         /* retf */
        return 1;
    }
    /* INT 25h/26h variant: 55 CD nn 36 8F 06 xx xx 5D CB (absolute disk I/O
     * leaves FLAGS on the stack); Traders never reads sectors. */
    return 0;
}

/* ---- resident programs ---------------------------------------------------- */

static jmp_buf g_tsr_jmp;
static int g_installing;              /* running a TSR's startup */

void host_tsr(CPU *cpu)
{
    if (g_installing) {
        fprintf(stderr, "[dos] TSR resident: %u paragraphs\n", cpu->dx);
        longjmp(g_tsr_jmp, 1);
    }
}

static jmp_buf g_exec_jmp;
static uint8_t g_exec_code;           /* the child's exit code, for INT 21h/4Dh */

void host_exit(CPU *cpu)
{
    if (g_in_exec) {                   /* the film ended: back into T.EXE's EXEC */
        g_exec_code = cpu->al;
        longjmp(g_exec_jmp, 1);
    }
    if (g_installing) {                /* the driver refused to install */
        fprintf(stderr, "[dos] driver exited (code %u) instead of staying resident\n", cpu->al);
        longjmp(g_tsr_jmp, 2);
    }
    host_on_exit(cpu);
}

/* Load FXDRIVER.EXE (LZEXE removed) at FX_SEG and run its startup until it
 * goes resident, as TRADERS.BAT does before starting T.EXE. */
static void install_fxdriver(CPU *cpu, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "[fx] %s missing: no music (see README)\n", path); return; }
    fclose(f);
    g_top_seg = FX_TOP;
    if (trad_load_image(cpu, path, FX_SEG) != 0) return;
    g_installing = 1;
    int r = setjmp(g_tsr_jmp);
    if (r == 0) fx_00000(cpu);
    g_installing = 0;
    g_top_seg = FX_SEG - 0x10;            /* T.EXE's memory ends below the TSR */
    for (int n = 0; n < 256; n++)
        if (g_dos.ivt[n] && getenv("TRAD_VERBOSE"))
            fprintf(stderr, "[fx] vector %02Xh -> %04X:%04X\n", n, (unsigned)(g_dos.ivt[n] >> 16), (unsigned)(g_dos.ivt[n] & 0xFFFF));
    uint32_t v = g_dos.ivt[0x64];
    fprintf(stderr, "[fx] %s; INT 64h -> %04X:%04X\n", r == 1 ? "resident" : "not installed",
            (unsigned)(v >> 16), (unsigned)(v & 0xFFFF));
}

/* ---- EXEC: the intro film ------------------------------------------------- */

/* the running menu (screen.h): set by the wrappers around the lifted menu loops */
volatile int g_screen;
volatile int g_game_paused;     /* screen.h: the game's pause routine is running */

const char *g_showfilm_path;
int (*g_film_skip)(void);

/* INT 21h/4B00h: T.EXE runs SHOWFILM.EXE (spawnl, P_WAIT) and waits. The one
 * child this DOS can run is the lifted film player, so the call is answered
 * for that name only. DOS would load the child into free memory; here the
 * game's far heap owns everything up to the music driver (4Ah always
 * succeeds), so the child's place is fixed (SF_SEG, as lifted) and what was
 * there is put back afterwards: whatever the game keeps in that range is
 * untouched when spawnl returns. Interrupts go on meanwhile as under DOS --
 * the game's INT 8 (its timer and the music driver's) and INT 9 -- from the
 * polls in the film's own loops. Its INT 21h/4Ch comes back here through
 * host_exit. */
static void dos_exec(CPU *cpu)
{
    char path[80];
    unsigned n = 0;
    for (; n < sizeof path - 1; n++) {
        char c = (char)mem_read8(cpu, cpu->ds, (uint16_t)(cpu->dx + n));
        if (!c) break;
        path[n] = c;
    }
    path[n] = 0;
    const char *base = path;
    for (const char *p = path; *p; p++) if (*p == '\\' || *p == '/' || *p == ':') base = p + 1;
    char up[16] = {0};
    for (int i = 0; i < 15 && base[i]; i++) up[i] = (char)(base[i] >= 'a' && base[i] <= 'z' ? base[i] - 32 : base[i]);
    /* skipped by the front end's choice (the Pocket's "Skip intro film"):
     * answer as if the film had run and ended, exit code 1 as it gives */
    if (cpu->al == 0 && !g_in_exec && strcmp(up, "SHOWFILM.EXE") == 0 && g_film_skip && g_film_skip()) {
        fprintf(stderr, "[dos] EXEC %s: skipped\n", path);
        g_exec_code = 1;
        cpu->flags &= (uint16_t)~FLAG_CF;
        return;
    }
    if (cpu->al != 0 || g_in_exec || !g_showfilm_path || strcmp(up, "SHOWFILM.EXE") != 0) {
        fprintf(stderr, "[dos] EXEC %s: not run\n", path);
        cpu->ax = 2; cpu->flags |= FLAG_CF;           /* file not found */
        return;
    }

    /* the command tail from the parameter block (ES:BX+2 -> length, text, CR) */
    uint16_t toff = mem_read16(cpu, cpu->es, (uint16_t)(cpu->bx + 2));
    uint16_t tseg = mem_read16(cpu, cpu->es, (uint16_t)(cpu->bx + 4));
    unsigned tl = mem_read8(cpu, tseg, toff);
    if (tl > 126) tl = 126;
    char tail[128];
    for (unsigned i = 0; i < tl; i++) tail[i] = (char)mem_read8(cpu, tseg, (uint16_t)(toff + 1 + i));
    tail[tl] = 0;

    /* what the child's load overwrites: its PSP and image, the environment */
    const uint32_t lo = (uint32_t)(SF_SEG - 0x10) << 4, hi = (uint32_t)SF_TOP << 4;
    uint8_t *saved = malloc(hi - lo);
    static uint8_t saved_env[0x200];
    if (!saved) { cpu->ax = 8; cpu->flags |= FLAG_CF; return; }
    memcpy(saved, cpu->mem + lo, hi - lo);
    if (getenv("TRAD_VERBOSE")) {
        unsigned nz = 0;
        for (uint32_t i = 0; i < hi - lo; i++) nz += saved[i] != 0;
        fprintf(stderr, "[dos] EXEC: %u of %u bytes in use at %05X-%05X (put back after)\n",
                nz, (unsigned)(hi - lo), (unsigned)lo, (unsigned)hi);
    }
    memcpy(saved_env, cpu->mem + 0x9F000, sizeof saved_env);
    char saved_tail[sizeof g_cmdtail];
    memcpy(saved_tail, g_cmdtail, sizeof g_cmdtail);
    uint16_t saved_psp = g_dos.psp_seg, saved_top = g_top_seg;
    CPU parent = *cpu;

    snprintf(g_cmdtail, sizeof g_cmdtail, "%s", tail);
    g_top_seg = SF_TOP;
    int ok = trad_load_image(cpu, g_showfilm_path, SF_SEG) == 0;
    if (ok) {
        fprintf(stderr, "[dos] EXEC %s \"%s\"\n", path, tail);
        g_exec_code = 0;
        g_in_exec = 1;
        if (setjmp(g_exec_jmp) == 0) sf_00001(cpu);   /* returns only by INT 21h/4Ch */
        g_in_exec = 0;
        fprintf(stderr, "[dos] %s exited (code %u)\n", base, g_exec_code);
    }

    memcpy(cpu->mem + lo, saved, hi - lo);
    memcpy(cpu->mem + 0x9F000, saved_env, sizeof saved_env);
    free(saved);
    memcpy(g_cmdtail, saved_tail, sizeof g_cmdtail);
    g_dos.psp_seg = saved_psp;
    g_top_seg = saved_top;
    uint8_t *mem = cpu->mem;
    *cpu = parent;
    cpu->mem = mem;
    if (ok) cpu->flags &= (uint16_t)~FLAG_CF;
    else { cpu->ax = 2; cpu->flags |= FLAG_CF; }
}

/* DOS for every program: EXEC and its exit code here, the rest pcrecomp's. */
static void host_int21(CPU *cpu)
{
    switch (cpu->ah) {
    case 0x4B: dos_exec(cpu); return;
    case 0x4D: cpu->ax = g_exec_code; cpu->flags &= (uint16_t)~FLAG_CF; return;
    case 0x29:      /* parse a filename into an FCB: Borland's spawn fills the
                     * EXEC block's two FCBs from the arguments; no child here
                     * reads them, so they are left blank (drive 0, spaces) */
        mem_write8(cpu, cpu->es, cpu->di, 0);
        for (int i = 1; i <= 11; i++) mem_write8(cpu, cpu->es, (uint16_t)(cpu->di + i), ' ');
        cpu->al = 0;
        return;
    }
    dos_int21_impl(cpu);
}

/* Everything up to the game's first instruction: the IVT's BIOS stubs, the
 * music driver resident (fx_exe NULL: none), T.EXE loaded with a clean
 * register file, the BIOS data area the game reads. The caller then runs
 * fn_00000. cpu->mem must be allocated and dos_init done. */
int host_boot(CPU *cpu, const char *exe, const char *fx_exe)
{
    g_cpu = cpu;
    bios_vectors();
    if (fx_exe) install_fxdriver(cpu, fx_exe);
    {   /* T.EXE starts with a clean register file, as from COMMAND.COM */
        uint8_t *mem = cpu->mem; cpu_init(cpu); cpu->mem = mem; }
    if (trad_load_image(cpu, exe, LOAD_SEG) != 0) return -1;
    /* BIOS data area: CRTC base port (the game reads it to page-flip). */
    mem_write16(cpu, 0x0040, 0x0063, 0x03D4);
    mem_write8(cpu, 0x0040, 0x0084, 24);      /* rows - 1 */
    mem_write16(cpu, 0x0040, 0x0085, 8);      /* char height */
    vga_mode_set(3);
    return 0;
}

/* ---- timer and keyboard interrupts, from the front end's pump -------------- */

/* The BIOS tick counter, INT 8 at the rate the guest programmed into the PIT,
 * INT 9 for each queued scancode. */
void host_poll_irqs(CPU *cpu)
{
    uint64_t now_u = host_us();

    /* BIOS tick counter at 0040:006C, 18.2 Hz (65536 / 1193182 s = 54925.4
     * us). Kept up by steps, not divided out of the time at every poll: a
     * 64-bit division is a library call on the Pocket's CPU. */
    static uint64_t tick_at;
    static uint32_t ticks, tick_frac;
    while (now_u >= tick_at) {
        ticks++;
        tick_at += 54925;
        if ((tick_frac += 4) >= 10) { tick_frac -= 10; tick_at++; }   /* the .4 us */
    }
    cpu->mem[0x46C] = (uint8_t)ticks;         cpu->mem[0x46D] = (uint8_t)(ticks >> 8);
    cpu->mem[0x46E] = (uint8_t)(ticks >> 16); cpu->mem[0x46F] = (uint8_t)(ticks >> 24);

    if (g_in_irq) return;
    /* INT 8 at the rate the guest programmed into the PIT. A few catch-up
     * ticks at most: a stall must not become a burst. */
    static uint64_t next_us;
    static unsigned period_div;
    static uint32_t period;
    if (period_div != g_pit_div) { period_div = g_pit_div; period = (uint32_t)((uint64_t)g_pit_div * 1000000ull / 1193182ull); }
    if (!next_us) next_us = now_u + period;
    for (int k = 0; k < 4 && now_u >= next_us; k++) { next_us += period; g_int8_count++; raise_guest_irq(cpu, 0x08); }
    if (now_u >= next_us) next_us = now_u + period;
    if (g_sch != g_sct) {
        uint16_t s, o;
        if (guest_vector(0x09, &s, &o)) {
            g_port60 = g_scq[g_sch]; g_sch = (g_sch + 1) % (int)sizeof g_scq;
            raise_guest_irq(cpu, 0x09);
            if (getenv("TRAD_VERBOSE"))
                fprintf(stderr, "[kbd] INT 9 scancode %02X -> key table[%02X]=%u\n", g_port60,
                        g_port60 & 0x7F, mem_read8(cpu, LOAD_SEG + 0x29D2, (uint16_t)(0x3D75 + (g_port60 & 0x7F))));
        }
    }
}

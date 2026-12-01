/*
 * dos_compat.c - DOS API Compatibility Layer
 *
 * Implements INT 21h DOS services, INT 10h video BIOS, INT 16h keyboard,
 * and INT 33h mouse driver for the Civilization static recompilation.
 *
 * DOS API functions used by CIV.EXE (from binary analysis):
 *   File I/O: 3Ch create, 3Dh open, 3Eh close, 3Fh read, 40h write,
 *             42h seek, 41h delete
 *   Memory:   48h alloc, 49h free, 4Ah resize
 *   Console:  02h char out, 08h char in, 09h print, 0Bh check input
 *   System:   19h get drive, 25h set vector, 2Ah date, 2Ch time,
 *             30h DOS version, 35h get vector, 47h get dir
 *   Exit:     00h/4Ch terminate
 *
 * Part of the Civ Recomp project (sp00nznet/civ)
 */

#include "recomp/dos_compat.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <fnmatch.h>

/* Global DOS state - accessible from interrupt handlers */
static DosState *g_dos = NULL;

DosState *get_dos_state(CPU *cpu)
{
    (void)cpu;
    return g_dos;
}

/* ─── File path translation ─── */

/* Traders: DOS names are case-blind; a host file system may not be. Find the
 * entry in `dir` whose name matches `name` ignoring case, else keep `name`. */
static void match_case(const char *dir, char *name)
{
    DIR *d = opendir(dir[0] ? dir : ".");
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL)
        if (strcasecmp(e->d_name, name) == 0) { strcpy(name, e->d_name); break; }
    closedir(d);
}

static void dos_path_to_native(const CPU *cpu, uint16_t seg, uint16_t off,
                                char *out, int out_size)
{
    /* Read DOS path string from memory */
    char dos_path[260];
    int i = 0;
    while (i < 259) {
        uint8_t c = cpu->mem[seg_off(seg, (uint16_t)(off + i))];
        if (c == 0) break;
        /* Convert backslash to forward slash */
        dos_path[i] = (c == '\\') ? '/' : (char)c;
        i++;
    }
    dos_path[i] = 0;

    /* Traders: the program lives in C:\TRADERS (the host's environment says
     * so), and the game directory stands in for it. Drop a drive letter, the
     * root, and that directory; anything else is relative to the game dir. */
    const char *p = dos_path;
    if (p[0] && p[1] == ':') p += 2;
    while (*p == '/') p++;
    if (strncasecmp(p, "TRADERS/", 8) == 0) p += 8;

    /* Resolve each component case-insensitively. */
    snprintf(out, out_size, "%s", g_dos->game_dir);
    char comp[260];
    while (*p) {
        int n = 0;
        while (p[n] && p[n] != '/' && n < 259) { comp[n] = p[n]; n++; }
        comp[n] = 0;
        p += n;
        while (*p == '/') p++;
        if (n == 0 || strcmp(comp, ".") == 0) continue;
        match_case(out, comp);
        size_t L = strlen(out);
        snprintf(out + L, out_size - (int)L, "/%s", comp);
    }
}

/* ─── DOS File Handle Management ─── */

static int dos_alloc_handle(FILE *f)
{
    DosFileTable *ft = &g_dos->file_table;
    for (int i = 5; i < DOS_MAX_HANDLES; i++) {  /* 0-4 reserved for stdin/out/err/aux/prn */
        if (ft->files[i] == NULL) {
            ft->files[i] = f;
            return i;
        }
    }
    return -1;
}

static FILE *dos_get_file(int handle)
{
    if (handle < 0 || handle >= DOS_MAX_HANDLES) return NULL;
    return g_dos->file_table.files[handle];
}

static void dos_close_handle(int handle)
{
    if (handle >= 5 && handle < DOS_MAX_HANDLES) {
        if (g_dos->file_table.files[handle]) {
            fclose(g_dos->file_table.files[handle]);
            g_dos->file_table.files[handle] = NULL;
        }
    }
}

/* ─── Initialization ─── */

void dos_init(DosState *ds, CPU *cpu, const char *game_dir)
{
    memset(ds, 0, sizeof(*ds));
    strncpy(ds->game_dir, game_dir, sizeof(ds->game_dir) - 1);
    g_dos = ds;

    /* Initialize subsystems */
    video_init(&ds->video);
    keyboard_init(&ds->keyboard);
    mouse_init(&ds->mouse);
    timer_init(&ds->timer);

    /* Set up standard file handles */
    ds->file_table.files[0] = stdin;
    ds->file_table.files[1] = stdout;
    ds->file_table.files[2] = stderr;
    ds->file_table.files[3] = NULL;  /* AUX */
    ds->file_table.files[4] = NULL;  /* PRN */

    /* Set up BIOS data area */
    /* Equipment word at 0040:0010 */
    mem_write16(cpu, 0x0040, 0x0010, 0x0021);  /* Color, 1 floppy */
    /* Memory size at 0040:0013 (in KB) */
    mem_write16(cpu, 0x0040, 0x0013, 640);
    /* Video mode at 0040:0049 - start in text mode (game switches to 13h) */
    mem_write8(cpu, 0x0040, 0x0049, 0x03);  /* Mode 3: 80x25 text */
    /* Screen columns at 0040:004A */
    mem_write16(cpu, 0x0040, 0x004A, 80);

    ds->mem_top = 0x9000;  /* Top of available conventional memory */

    printf("[DOS] Initialized with game dir: %s\n", game_dir);
}

/* ─── INT 21h - DOS API ─── */

/* The DOS services themselves. dos_int21 (the host) routes through a guest
 * INT 21h hook first, when one is installed. */
void dos_int21_impl(CPU *cpu)
{
    uint8_t ah = cpu->ah;

    switch (ah) {
    case 0x00: /* Terminate program */
        printf("[DOS] Program terminated (INT 21h/00)\n");
        cpu->halted = 1;
        break;

    case 0x01: /* Character input with echo (blocking) */ {
        KeyboardState *ks = &g_dos->keyboard;
        /* Block until a key is available, pumping the event loop */
        while (!keyboard_available(ks)) {
            if (g_dos->poll_events)
                g_dos->poll_events(g_dos->platform_ctx, g_dos, cpu);
        }
        uint16_t key = keyboard_read(ks);
        cpu->al = (uint8_t)(key & 0xFF);
        break;
    }

    case 0x02: /* Character output */
        /* Silently consume - game text goes via INT 10h to VGA memory */
        break;

    case 0x08: /* Character input without echo */
    case 0x07: {
        KeyboardState *ks = &g_dos->keyboard;
        /* Block until a key is available, pumping the event loop */
        while (!keyboard_available(ks)) {
            if (g_dos->poll_events)
                g_dos->poll_events(g_dos->platform_ctx, g_dos, cpu);
        }
        uint16_t key = keyboard_read(ks);
        cpu->al = (uint8_t)(key & 0xFF);
        break;
    }

    case 0x09: { /* Print string (terminated by '$') */
        /* Output to text mode video memory via INT 10h teletype */
        uint32_t addr = seg_off(cpu->ds, cpu->dx);
        while (addr < MEM_SIZE && cpu->mem[addr] != '$') {
            cpu->al = cpu->mem[addr];
            uint8_t save_ah = cpu->ah;
            cpu->ah = 0x0E;
            bios_int10(cpu);
            cpu->ah = save_ah;
            addr++;
        }
        break;
    }

    case 0x0A: { /* Buffered input */
        /* Read a line into buffer at DS:DX */
        uint8_t max_len = ds_read8(cpu, cpu->dx);
        char buf[256];
        if (fgets(buf, max_len, stdin)) {
            int len = (int)strlen(buf);
            if (len > 0 && buf[len-1] == '\n') buf[--len] = '\r';
            ds_write8(cpu, (uint16_t)(cpu->dx + 1), (uint8_t)len);
            for (int i = 0; i < len; i++)
                ds_write8(cpu, (uint16_t)(cpu->dx + 2 + i), (uint8_t)buf[i]);
            ds_write8(cpu, (uint16_t)(cpu->dx + 2 + len), 0x0D);
        }
        break;
    }

    case 0x0B: /* Check keyboard input status */
        if (g_dos->poll_events)
            g_dos->poll_events(g_dos->platform_ctx, g_dos, cpu);
        cpu->al = keyboard_available(&g_dos->keyboard) ? 0xFF : 0x00;
        break;

    case 0x0E: /* Select disk */
        cpu->al = 5;  /* Return 5 logical drives */
        break;

    case 0x11: /* Find first (FCB) */
    case 0x12: /* Find next (FCB) */
        cpu->al = 0xFF;  /* Not found */
        break;

    case 0x19: /* Get current disk */
        cpu->al = 2;  /* C: drive */
        break;

    case 0x1A: /* Set DTA address */
        g_dos->dta_seg = cpu->ds; g_dos->dta_off = cpu->dx;
        break;

    case 0x2F: /* Get DTA address */
        cpu->es = g_dos->dta_seg; cpu->bx = g_dos->dta_off;
        break;

    case 0x4E:   /* Find first: DS:DX pattern, CX attributes */
    case 0x4F: { /* Find next */
        if (ah == 0x4E) {
            char full[512];
            dos_path_to_native(cpu, cpu->ds, cpu->dx, full, sizeof full);
            char *slash = strrchr(full, '/');
            snprintf(g_dos->find_pat, sizeof g_dos->find_pat, "%s", slash ? slash + 1 : full);
            if (slash) *slash = 0;
            snprintf(g_dos->find_path, sizeof g_dos->find_path, "%s", full);
            for (char *c = g_dos->find_pat; *c; c++) if (*c >= 'a' && *c <= 'z') *c -= 32;
            if (g_dos->find_dir) closedir((DIR *)g_dos->find_dir);
            g_dos->find_dir = opendir(g_dos->find_path);
        }
        struct dirent *e = NULL;
        while (g_dos->find_dir && (e = readdir((DIR *)g_dos->find_dir)) != NULL) {
            char up[260];
            snprintf(up, sizeof up, "%s", e->d_name);
            for (char *c = up; *c; c++) if (*c >= 'a' && *c <= 'z') *c -= 32;
            if (up[0] == '.' || strlen(up) > 12) continue;
            if (fnmatch(g_dos->find_pat, up, 0) == 0 ||
                (strcmp(g_dos->find_pat, "*.*") == 0)) {
                char np[600]; struct stat st;
                snprintf(np, sizeof np, "%s/%s", g_dos->find_path, e->d_name);
                if (stat(np, &st) != 0 || !S_ISREG(st.st_mode)) continue;
                uint16_t s0 = g_dos->dta_seg, o0 = g_dos->dta_off;
                mem_write8(cpu, s0, (uint16_t)(o0 + 0x15), 0x20);           /* attr: archive */
                mem_write16(cpu, s0, (uint16_t)(o0 + 0x16), 0);             /* time */
                mem_write16(cpu, s0, (uint16_t)(o0 + 0x18), (12 << 9) | (1 << 5) | 24); /* 1992-01-24 */
                mem_write16(cpu, s0, (uint16_t)(o0 + 0x1A), (uint16_t)st.st_size);
                mem_write16(cpu, s0, (uint16_t)(o0 + 0x1C), (uint16_t)(st.st_size >> 16));
                int k = 0;
                for (; up[k] && k < 12; k++) mem_write8(cpu, s0, (uint16_t)(o0 + 0x1E + k), (uint8_t)up[k]);
                mem_write8(cpu, s0, (uint16_t)(o0 + 0x1E + k), 0);
                cpu->ax = 0;
                cpu->flags &= ~FLAG_CF;
                break;
            }
        }
        if (!e) {
            cpu->ax = 0x12;    /* no more files */
            cpu->flags |= FLAG_CF;
        }
        break;
    }

    case 0x44: /* IOCTL */
        if (cpu->al == 0x00) {          /* get device information */
            if (cpu->bx <= 4) cpu->dx = 0x80D3 & (cpu->bx == 0 ? 0xFFFF : 0xFFFE);
            else              cpu->dx = 0x0002;   /* disk file on C: */
            cpu->flags &= ~FLAG_CF;
        } else {
            cpu->ax = 1;
            cpu->flags |= FLAG_CF;
        }
        break;

    case 0x25: /* Set interrupt vector */
        /* AL = interrupt number, DS:DX = handler */
        if (getenv("TRAD_VECLOG") && (cpu->al == 8 || cpu->al == 0x1C))
            fprintf(stderr, "[vec] set %02Xh = %04X:%04X (caller CS %04X)\n", cpu->al, cpu->ds, cpu->dx, cpu->cs);
        g_dos->ivt[cpu->al] = ((uint32_t)cpu->ds << 16) | cpu->dx;
        break;

    case 0x2A: { /* Get date */
        time_t t = time(NULL);
        struct tm *tm = localtime(&t);
        cpu->cx = (uint16_t)(tm->tm_year + 1900);
        cpu->dh = (uint8_t)(tm->tm_mon + 1);
        cpu->dl = (uint8_t)tm->tm_mday;
        cpu->al = (uint8_t)tm->tm_wday;
        break;
    }

    case 0x2C: { /* Get time */
        time_t t = time(NULL);
        struct tm *tm = localtime(&t);
        cpu->ch = (uint8_t)tm->tm_hour;
        cpu->cl = (uint8_t)tm->tm_min;
        cpu->dh = (uint8_t)tm->tm_sec;
        cpu->dl = 0;  /* hundredths */
        break;
    }

    case 0x30: /* Get DOS version */
        cpu->al = 5;   /* DOS 5.0 */
        cpu->ah = 0;
        cpu->bx = 0;
        cpu->cx = 0;
        break;

    case 0x35: { /* Get interrupt vector */
        uint32_t vec = g_dos->ivt[cpu->al];
        if (getenv("TRAD_VECLOG") && (cpu->al == 8 || cpu->al == 0x1C))
            fprintf(stderr, "[vec] get %02Xh -> %04X:%04X (caller CS %04X)\n", cpu->al, (unsigned)(vec >> 16), (unsigned)(vec & 0xFFFF), cpu->cs);
        cpu->es = (uint16_t)(vec >> 16);
        cpu->bx = (uint16_t)(vec & 0xFFFF);
        break;
    }

    case 0x3C: { /* Create file */
        char path[512];
        dos_path_to_native(cpu, cpu->ds, cpu->dx, path, sizeof(path));
        FILE *f = fopen(path, "wb");
        if (f) {
            int handle = dos_alloc_handle(f);
            if (handle >= 0) {
                cpu->ax = (uint16_t)handle;
                cpu->flags &= ~FLAG_CF;  /* Success */
            } else {
                fclose(f);
                cpu->ax = 4;  /* Too many open files */
                cpu->flags |= FLAG_CF;
            }
        } else {
            cpu->ax = 3;  /* Path not found */
            cpu->flags |= FLAG_CF;
        }
        break;
    }

    case 0x3D: { /* Open file */
        char path[512];
        dos_path_to_native(cpu, cpu->ds, cpu->dx, path, sizeof(path));
        if (getenv("TRAD_VERBOSE")) fprintf(stderr, "[DOS] open %s\n", path);
        const char *mode;
        switch (cpu->al & 3) {
            case 0: mode = "rb"; break;     /* Read only */
            case 1: mode = "r+b"; break;    /* Write only */
            case 2: mode = "r+b"; break;    /* Read/write */
            default: mode = "rb"; break;
        }
        FILE *f = fopen(path, mode);
        if (f) {
            int handle = dos_alloc_handle(f);
            if (handle >= 0) {
                cpu->ax = (uint16_t)handle;
                cpu->flags &= ~FLAG_CF;
            } else {
                fclose(f);
                cpu->ax = 4;
                cpu->flags |= FLAG_CF;
            }
        } else {
            cpu->ax = 2;  /* File not found */
            cpu->flags |= FLAG_CF;
        }
        break;
    }

    case 0x3E: { /* Close file */
        dos_close_handle(cpu->bx);
        cpu->flags &= ~FLAG_CF;
        break;
    }

    case 0x3F: { /* Read file */
        FILE *f = dos_get_file(cpu->bx);
        if (f) {
            uint32_t dest = seg_off(cpu->ds, cpu->dx);
            size_t n = fread(cpu->mem + dest, 1, cpu->cx, f);
            cpu->ax = (uint16_t)n;
            cpu->flags &= ~FLAG_CF;
        } else {
            cpu->ax = 6;  /* Invalid handle */
            cpu->flags |= FLAG_CF;
        }
        break;
    }

    case 0x40: { /* Write file */
        FILE *f = dos_get_file(cpu->bx);
        if (f) {
            uint32_t src = seg_off(cpu->ds, cpu->dx);
            size_t n = fwrite(cpu->mem + src, 1, cpu->cx, f);
            cpu->ax = (uint16_t)n;
            cpu->flags &= ~FLAG_CF;
        } else if (cpu->bx == 1 || cpu->bx == 2) {
            /* stdout/stderr */
            uint32_t src = seg_off(cpu->ds, cpu->dx);
            fwrite(cpu->mem + src, 1, cpu->cx, cpu->bx == 1 ? stdout : stderr);
            cpu->ax = cpu->cx;
            cpu->flags &= ~FLAG_CF;
        } else {
            cpu->ax = 6;
            cpu->flags |= FLAG_CF;
        }
        break;
    }

    case 0x41: { /* Delete file */
        char path[512];
        dos_path_to_native(cpu, cpu->ds, cpu->dx, path, sizeof(path));
        if (remove(path) == 0) {
            cpu->flags &= ~FLAG_CF;
        } else {
            cpu->ax = 2;
            cpu->flags |= FLAG_CF;
        }
        break;
    }

    case 0x43: { /* Get (AL=0) / set (AL=1) file attributes. Turbo C's open()
                  * with O_CREAT asks first: "not found" makes it create the
                  * file (3Ch), success makes it open the existing one (3Dh). */
        char path[512];
        dos_path_to_native(cpu, cpu->ds, cpu->dx, path, sizeof(path));
        FILE *f = fopen(path, "rb");
        if (f) {
            fclose(f);
            if (cpu->al == 0) cpu->cx = 0x20;   /* archive */
            cpu->flags &= ~FLAG_CF;
        } else {
            cpu->ax = 2;  /* File not found */
            cpu->flags |= FLAG_CF;
        }
        break;
    }

    case 0x42: { /* Move file pointer (seek) */
        FILE *f = dos_get_file(cpu->bx);
        if (f) {
            /* signed 32-bit: lseek(fd, -4L, SEEK_END) must go backwards on a
             * 64-bit host too, where (long)0xFFFFFFFC is +4 GB */
            long offset = (long)(int32_t)(((uint32_t)cpu->cx << 16) | cpu->dx);
            int whence;
            switch (cpu->al) {
                case 0: whence = SEEK_SET; break;
                case 1: whence = SEEK_CUR; break;
                case 2: whence = SEEK_END; break;
                default: whence = SEEK_SET; break;
            }
            fseek(f, offset, whence);
            long pos = ftell(f);
            cpu->ax = (uint16_t)(pos & 0xFFFF);
            cpu->dx = (uint16_t)((pos >> 16) & 0xFFFF);
            cpu->flags &= ~FLAG_CF;
        } else {
            cpu->ax = 6;
            cpu->flags |= FLAG_CF;
        }
        break;
    }

    case 0x47: { /* Get current directory */
        /* DS:SI = buffer for path, DL = drive (0=default) */
        uint32_t dest = seg_off(cpu->ds, cpu->si);
        cpu->mem[dest] = 0;  /* Root directory */
        cpu->flags &= ~FLAG_CF;
        break;
    }

    case 0x48: { /* Allocate memory */
        /* BX = paragraphs requested */
        uint16_t paras = cpu->bx;
        if (g_dos->mem_top + paras < 0xA000) {
            cpu->ax = g_dos->mem_top;
            g_dos->mem_top += paras;
            cpu->flags &= ~FLAG_CF;
        } else {
            cpu->ax = 8;  /* Insufficient memory */
            cpu->bx = (uint16_t)(0xA000 - g_dos->mem_top);
            cpu->flags |= FLAG_CF;
        }
        break;
    }

    case 0x49: /* Free memory */
        /* ES = segment to free - simplified, just succeed */
        cpu->flags &= ~FLAG_CF;
        break;

    case 0x4A: /* Resize memory block */
        /* ES = segment, BX = new size in paragraphs */
        cpu->flags &= ~FLAG_CF;  /* Always succeed */
        break;

    case 0x31: /* Terminate and stay resident: the host decides what that means */
        { extern void host_tsr(CPU *cpu); host_tsr(cpu); }
        break;

    case 0x4C: /* Terminate with return code */
        { extern void host_exit(CPU *cpu); host_exit(cpu); }   /* may not return */
        printf("[DOS] Program exit with code %d\n", cpu->al);
        cpu->halted = 1;
        /* Lifted code does not unwind on halt; leave the way DOS would. */
        exit(cpu->al);
        break;

    case 0x62: /* Get PSP segment */
        cpu->bx = g_dos->psp_seg;
        break;

    default:
        fprintf(stderr, "[DOS] Unhandled INT 21h AH=%02Xh\n", ah);
        break;
    }
}

/* ─── INT 10h - Video BIOS ─── */

/* Text mode video memory at 0xB8000, 80x25, 2 bytes per cell (char + attr) */
#define TEXT_MODE_BASE  0xB8000
#define TEXT_COLS       80
#define TEXT_ROWS       25

void bios_int10(CPU *cpu)
{
    switch (cpu->ah) {
    case 0x00: /* Set video mode */
        /* Store current mode in BIOS data area */
        if (getenv("TRAD_VERBOSE")) fprintf(stderr, "[BIOS] set video mode %02Xh\n", cpu->al);
        mem_write8(cpu, 0x0040, 0x0049, cpu->al);
        { extern void vga_mode_set(uint8_t mode); vga_mode_set(cpu->al & 0x7F); }
        if (cpu->al == 0x13) {
            /* Mode 13h: 320x200x256 - clear VGA framebuffer */
            memset(&cpu->mem[0xA0000], 0, 64000);
        } else if (cpu->al == 0x03) {
            /* Mode 3: 80x25 text - clear text mode buffer */
            memset(&cpu->mem[TEXT_MODE_BASE], 0, TEXT_COLS * TEXT_ROWS * 2);
        }
        break;

    case 0x02: /* Set cursor position */
        /* BH = page, DH = row, DL = column */
        mem_write8(cpu, 0x0040, 0x0050, cpu->dl);
        mem_write8(cpu, 0x0040, 0x0051, cpu->dh);
        break;

    case 0x03: /* Get cursor position */
        /* BH = page → returns DH=row, DL=column, CH/CL=cursor shape */
        cpu->dl = mem_read8(cpu, 0x0040, 0x0050);
        cpu->dh = mem_read8(cpu, 0x0040, 0x0051);
        cpu->ch = 0;
        cpu->cl = 0;
        break;

    case 0x09: /* Write character and attribute at cursor */
        /* AL = character, BL = attribute, CX = count */
        /* Write to text mode video memory (no cursor advance) */ {
        uint8_t col = mem_read8(cpu, 0x0040, 0x0050);
        uint8_t row = mem_read8(cpu, 0x0040, 0x0051);
        for (int i = 0; i < cpu->cx; i++) {
            int pos = (row * TEXT_COLS + col + i) % (TEXT_COLS * TEXT_ROWS);
            uint32_t addr = TEXT_MODE_BASE + pos * 2;
            if (addr + 1 < MEM_SIZE) {
                cpu->mem[addr] = cpu->al;
                cpu->mem[addr + 1] = (uint8_t)cpu->bl;
            }
        }
        break;
        }

    case 0x0E: /* Teletype output */
        /* Write character and advance cursor */ {
        uint8_t col = mem_read8(cpu, 0x0040, 0x0050);
        uint8_t row = mem_read8(cpu, 0x0040, 0x0051);
        if (cpu->al == 0x0D) {
            col = 0;  /* Carriage return */
        } else if (cpu->al == 0x0A) {
            row++;    /* Line feed */
        } else if (cpu->al == 0x08) {
            if (col > 0) col--;  /* Backspace */
        } else {
            int pos = row * TEXT_COLS + col;
            uint32_t addr = TEXT_MODE_BASE + pos * 2;
            if (addr + 1 < MEM_SIZE) {
                cpu->mem[addr] = cpu->al;
                cpu->mem[addr + 1] = 0x07; /* Default attribute */
            }
            col++;
            if (col >= TEXT_COLS) { col = 0; row++; }
        }
        if (row >= TEXT_ROWS) row = TEXT_ROWS - 1;
        mem_write8(cpu, 0x0040, 0x0050, col);
        mem_write8(cpu, 0x0040, 0x0051, row);
        break;
        }

    case 0x0F: /* Get video mode */
        cpu->al = mem_read8(cpu, 0x0040, 0x0049);
        if (cpu->al == 0) cpu->al = 0x03; /* Default to mode 3 */
        cpu->ah = (cpu->al == 0x13) ? 40 : TEXT_COLS;
        cpu->bh = 0;     /* Page */
        break;

    /* Traders: adapter identification and the DAC, which a program probing
     * for VGA (Borland's detectgraph, Traders' own probe) asks the BIOS for. */
    case 0x10: { /* Palette / DAC */
        VideoState *vs = &g_dos->video;
        switch (cpu->al) {
        case 0x00: /* set attribute palette register BL to BH (SHOWFILM, mode 0Dh) */
            { extern void vga_attr_set(uint8_t reg, uint8_t val); vga_attr_set(cpu->bl, cpu->bh); }
            break;
        case 0x02: /* all 16 palette registers (and the overscan) from ES:DX */
            { extern void vga_attr_set(uint8_t reg, uint8_t val);
              for (int i = 0; i < 16; i++) vga_attr_set((uint8_t)i, mem_read8(cpu, cpu->es, (uint16_t)(cpu->dx + i))); }
            break;
        case 0x10: /* set one DAC register BX to DH,CH,CL */
            vs->palette[cpu->bl][0] = cpu->dh & 63;
            vs->palette[cpu->bl][1] = cpu->ch & 63;
            vs->palette[cpu->bl][2] = cpu->cl & 63;
            vs->dirty = 1;
            break;
        case 0x12: /* set CX DAC registers from BX, table at ES:DX */
            for (unsigned i = 0; i < cpu->cx; i++)
                for (int c = 0; c < 3; c++)
                    vs->palette[(cpu->bx + i) & 0xFF][c] =
                        mem_read8(cpu, cpu->es, (uint16_t)(cpu->dx + i * 3 + c)) & 63;
            vs->dirty = 1;
            break;
        case 0x15: /* read one DAC register BL */
            cpu->dh = vs->palette[cpu->bl][0];
            cpu->ch = vs->palette[cpu->bl][1];
            cpu->cl = vs->palette[cpu->bl][2];
            break;
        case 0x17: /* read CX DAC registers from BX into ES:DX */
            for (unsigned i = 0; i < cpu->cx; i++)
                for (int c = 0; c < 3; c++)
                    mem_write8(cpu, cpu->es, (uint16_t)(cpu->dx + i * 3 + c),
                               vs->palette[(cpu->bx + i) & 0xFF][c]);
            break;
        }
        break;
    }

    case 0x12: /* Alternate select */
        if (cpu->bl == 0x10) {         /* EGA/VGA information */
            cpu->bh = 0;               /* colour */
            cpu->bl = 3;               /* 256 KB */
            cpu->cx = 0x0009;          /* feature bits / switch settings */
        }
        break;

    case 0x1A: /* Display combination code */
        if (cpu->al == 0x00) {
            cpu->al = 0x1A;            /* supported */
            cpu->bx = 0x0008;          /* VGA with analog colour display */
        }
        break;

    default:
        break;
    }
}

/* ─── INT 16h - Keyboard BIOS ─── */

void bios_int16(CPU *cpu)
{
    KeyboardState *ks = &g_dos->keyboard;

    switch (cpu->ah) {
    case 0x00: /* Read key (blocking) */
    case 0x10: /* Extended read key */
        /* Block until a key is available, pumping the event loop */
        while (!keyboard_available(ks)) {
            if (g_dos->poll_events)
                g_dos->poll_events(g_dos->platform_ctx, g_dos, cpu);
        }
        cpu->ax = keyboard_read(ks);
        break;

    case 0x01: /* Check for key */
    case 0x11:
        /* Pump events before checking */
        if (g_dos->poll_events)
            g_dos->poll_events(g_dos->platform_ctx, g_dos, cpu);
        if (keyboard_available(ks)) {
            cpu->ax = ks->keybuf[ks->head];
            cpu->flags &= ~FLAG_ZF;  /* Key available */
        } else {
            cpu->flags |= FLAG_ZF;   /* No key */
        }
        break;

    case 0x02: /* Get shift flags */
        cpu->al = 0;  /* No shift keys */
        break;

    default:
        break;
    }
}

/* ─── INT 33h - Mouse Driver ─── */

void mouse_int33(CPU *cpu)
{
    MouseState *ms = &g_dos->mouse;

    switch (cpu->ax) {
    case 0x0000: /* Reset / detect mouse */
        mouse_init(ms);
        cpu->ax = 0xFFFF;  /* Mouse installed */
        cpu->bx = 3;       /* 3 buttons */
        break;

    case 0x0001: /* Show cursor */
        ms->visible = 1;
        break;

    case 0x0002: /* Hide cursor */
        ms->visible = 0;
        break;

    case 0x0003: /* Get position and button status */
        cpu->bx = ms->buttons;
        cpu->cx = (uint16_t)ms->x;
        cpu->dx = (uint16_t)ms->y;
        break;

    case 0x0004: /* Set position */
        ms->x = (int16_t)cpu->cx;
        ms->y = (int16_t)cpu->dx;
        break;

    case 0x0007: /* Set horizontal range */
        ms->min_x = (int16_t)cpu->cx;
        ms->max_x = (int16_t)cpu->dx;
        break;

    case 0x0008: /* Set vertical range */
        ms->min_y = (int16_t)cpu->cx;
        ms->max_y = (int16_t)cpu->dx;
        break;

    case 0x000C: /* Set event handler */
        /* CX = event mask, ES:DX = handler
         * We don't call the handler directly in recomp;
         * instead we poll in the main loop */
        break;

    default:
        break;
    }
}

/* ─── Generic interrupt handler ─── */

void dos_int_handler(CPU *cpu, uint8_t num)
{
    switch (num) {
    case 0x08: /* Timer tick - update timer state */
        timer_update(&g_dos->timer, 0);  /* Will use SDL tick in main loop */
        break;

    case 0x20: /* Terminate */
        cpu->halted = 1;
        break;

    default:
        /* Most other interrupts are safe to ignore */
        break;
    }
}

/* ─── Port I/O ─── */

void dos_port_out8(CPU *cpu, uint16_t port, uint8_t value)
{
    DosState *ds = g_dos;

    /* VGA DAC palette ports */
    if (port >= 0x3C7 && port <= 0x3C9) {
        video_port_write(&ds->video, port, value);
        return;
    }

    /* PIT timer ports */
    if (port == 0x40 || port == 0x43) {
        timer_port_write(&ds->timer, port, value);
        return;
    }

    /* PIC - acknowledge interrupt */
    if (port == 0x20) {
        return;  /* EOI - ignore */
    }

    /* All other ports: silently ignore */
    (void)cpu;
}

uint8_t dos_port_in8(CPU *cpu, uint16_t port)
{
    DosState *ds = g_dos;

    /* VGA status register */
    if (port == 0x3DA) {
        return video_port_read(&ds->video, port);
    }

    /* VGA DAC read */
    if (port == 0x3C9) {
        return video_port_read(&ds->video, port);
    }

    /* PIT timer read */
    if (port == 0x40) {
        return timer_port_read(&ds->timer, port);
    }

    /* Keyboard data port */
    if (port == 0x60) {
        return 0;  /* No key */
    }

    (void)cpu;
    return 0;
}

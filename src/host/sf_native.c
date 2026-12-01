/*
 * sf_native.c - SHOWFILM routines run natively (OVERRIDES in
 * tools/lift_showfilm.py), for the Pocket's 49 MHz CPU: lifted, the film's
 * decrunch held a black screen for nearly a second before the first frame,
 * and its per-frame copy to the VGA, 32,000 hooked byte writes, made every
 * frame of the film take 1.6x as long. Both keep their sf_XXXXX names and the
 * guest-visible effect of the asm; -DTRAD_NATIVE_CHECK=ON checks them against
 * their lifted bodies (gen_sf/recomp_lifted.c) on every call, the VGA planes
 * included.
 */
#include "recomp/cpu.h"
#include "recomp/runtime16.h"
#include "recomp/gen_sf/recomp_all.h"
#include "host.h"

#ifdef TRAD_NATIVE_CHECK
#define sf_002A5 native_sf_002A5
#define sf_0019B native_sf_0019B
#endif

/* 02A5: the PowerPacker decrunch, a far routine with C arguments
 * (src_end far, dst far, efficiency table far), as 028B calls it:
 *     push bp / mov bp, sp / sub sp, 8 / push di si ds
 *     les di, [bp+0A] / lds si, [bp+06] / mov bx, [bp+0E] / call 02C2
 *     pop ds si di / add sp, 8 / pop bp / retf
 * 02C2 is the same algorithm as T.EXE's decrunch (bit order, literal runs,
 * the efficiency table, the 1-bit choice of 7 offset bits), with a 16-bit
 * length counter; this film's 61,214 bytes fit. DI, SI, DS and BP come back
 * as they were, ES is the destination's segment. */
void sf_002A5(CPU *cpu)
{
    uint16_t sp = cpu->sp;
    uint16_t eoff = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 4)), eseg = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 6));
    uint16_t doff = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 8)), dseg = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 10));
    uint16_t toff = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 12)), tseg = mem_read16(cpu, cpu->ss, (uint16_t)(sp + 14));
    pp_decrunch(cpu, ((uint32_t)eseg << 4) + eoff, ((uint32_t)dseg << 4) + doff, ((uint32_t)tseg << 4) + toff);
    cpu->es = dseg;
    cpu->sp = (uint16_t)(sp + 4);            /* retf */
}

/* 019B: the off-screen planes (0088:0000, 160 bytes a row: plane 0's 40,
 * then planes 1-3) to A000:0000, one plane at a time through the Map Mask:
 *     es = A000, ds = 0088, si = di = 0; out 3C4, 2; inc dx; bp = 200
 * row: al = 1; 4 x { out dx, al; rep movsb (40); [sub di, 40; shl ax, 1] }
 *     dec bp / jne row; out dx, 0F; ds = 0066; ret
 * With plain writes (write mode 0, Bit Mask FF, as the film leaves them) a
 * byte offset's four plane bytes are one word of vga.c's interleaved planes. */
void sf_0019B(CPU *cpu)
{
    const uint16_t src_seg = SEG_0000 + 0x88;
    port_out8(cpu, 0x3C4, 2);
    if (vga_plain_writes()) {
        uint32_t *v = vga_planes();
        const uint8_t *src = cpu->mem + ((uint32_t)src_seg << 4);
        for (unsigned r = 0; r < 200; r++, src += 160)
            for (unsigned x = 0; x < 40; x++)
                v[r * 40 + x] = (uint32_t)src[x] | (uint32_t)src[40 + x] << 8 |
                                (uint32_t)src[80 + x] << 16 | (uint32_t)src[120 + x] << 24;
        port_out8(cpu, 0x3C5, 8);            /* the Map Mask the last row left */
        extern int g_vga_dirty;
        g_vga_dirty = 1;
    } else {
        for (unsigned r = 0; r < 200; r++)
            for (unsigned p = 0; p < 4; p++) {
                port_out8(cpu, 0x3C5, (uint8_t)(1u << p));
                for (unsigned x = 0; x < 40; x++)
                    mem_write8(cpu, 0xA000, (uint16_t)(r * 40 + x), mem_read8(cpu, src_seg, (uint16_t)(r * 160 + p * 40 + x)));
            }
    }
    port_out8(cpu, 0x3C5, 0x0F);
    cpu->es = 0xA000;
    cpu->ds = cpu->ax = SEG_0000 + 0x66;
    cpu->si = 32000; cpu->di = 8000; cpu->bp = 0; cpu->cx = 0; cpu->dx = 0x3C5;
    cpu->sp = (uint16_t)(cpu->sp + 2);       /* ret */
}

#ifdef TRAD_NATIVE_CHECK
#undef sf_002A5
#undef sf_0019B
void sf_002A5_lifted(CPU *cpu);
void sf_0019B_lifted(CPU *cpu);
/* AX/DX: the lifted body leaves its bit reader in them; 028B and 008B never read them */
void sf_002A5(CPU *cpu) { native_check_scratch(cpu, native_sf_002A5, sf_002A5_lifted, "film decrunch", 1); }
void sf_0019B(CPU *cpu) { native_check(cpu, native_sf_0019B, sf_0019B_lifted, "film planes to VGA"); }
#endif

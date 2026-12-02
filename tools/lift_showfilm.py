#!/usr/bin/env python3
"""
lift_showfilm.py - lift SHOWFILM.EXE, the intro film player, to C.

T.EXE runs it with `spawnl(P_WAIT, "showfilm.exe", "showfilm.exe", "1", NULL)`
before the main menu ("1": the EGA/VGA film; "2" Tandy, "4" EGA-less CGA,
"3" Hercules). It is about 1.6 KB of hand-written asm in segment 0 followed by
the film itself: a PowerPacker-crunched stream of frame deltas decoded into an
off-screen copy of the four mode 0Dh planes, which is copied to A000 every
fourth retrace.

Hand-written asm has no prologues for pcrecomp's analyzer to find and no
Borland startup for lift_traders.py's heuristics, but it is small enough to
list its routines by hand (FUNCS below, from tools/disas of the unpacked
image). Routines that fall into one another (0268 -> 026B -> 026E, the
"call next" idiom for 3x/2x/1x vsync waits; 0612 -> 064A; 008B -> 00BC) are
each lifted over the whole range they run through.

Input: work/unpacked/SHOWFILM.EXE (EXEPACK removed).
Output: src/recomp/gen_sf/ (names prefixed sf_, dispatcher sf_dispatch;
recomp_lifted.c: the lifted bodies of OVERRIDES, for the native check).
The host loads it at SF_SEG (src/host/dos_host.c) when T.EXE EXECs it.
"""
import os, re, struct, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pcrecomp_home import pcrecomp_home   # noqa: E402
PCRECOMP = pcrecomp_home()
sys.path.insert(0, os.path.join(PCRECOMP, "tools", "disasm"))
sys.path.insert(0, os.path.join(PCRECOMP, "tools", "lift"))
from decode16 import Decoder   # noqa: E402
import lift16                  # noqa: E402
from lift16 import Lifter      # noqa: E402

EXE = os.path.join(ROOT, "work", "unpacked", "SHOWFILM.EXE")
OUT = os.path.join(ROOT, "src", "recomp", "gen_sf")
LOAD_SEG = 0x7290     # must match SF_SEG in src/host/dos_host.c

# (start, end): image offsets, all in segment 0. An end is where the routine's
# code stops, which may run past another routine's start (fall-through).
FUNCS = [
    (0x0001, 0x0088),   # entry: mode from the command tail, then one of the films, exit
    (0x008B, 0x01E9),   # EGA/VGA film: decrunch header byte = video mode, palette, frames
    (0x00BC, 0x01E9),   # frame-delta decoder loop (also the CGA/Hercules films' player)
    (0x019B, 0x01E8),   # copy the off-screen planes (0088:0000) to A000 through the Map Mask
    (0x01EB, 0x0238),   # palette: attribute registers (INT 10h/1000h) once, DAC 0-15
    (0x0238, 0x024E),   # CX DAC entries from ES:DX
    (0x024E, 0x0268),   # one DAC entry
    (0x0268, 0x028B),   # wait 4 retraces
    (0x026B, 0x028B),   # wait 2 retraces
    (0x026E, 0x028B),   # wait 1 retrace
    (0x028B, 0x02A5),   # decrunch the EGA/VGA film in place (0E45:A4AC -> 0E45:0064)
    (0x02A5, 0x02C2),   # PowerPacker decrunch, a Borland-style far C function
    (0x02C2, 0x0379),   # PowerPacker decrunch body
    (0x0379, 0x038B),   # next bit
    (0x038B, 0x03AC),   # next CL bits
    (0x03AC, 0x03C7),   # Hercules: copy the frame (registers saved)
    (0x03C7, 0x0612),   # Hercules frame copy body
    (0x0612, 0x0659),   # Hercules graphics mode
    (0x064A, 0x0659),   # clear B000
]
ENTRY = 0x0001

# Run natively (src/host/sf_native.c) for the Pocket; their lifted bodies go to
# recomp_lifted.c as sf_XXXXX_lifted, for -DTRAD_NATIVE_CHECK=ON.
OVERRIDES = {
    0x02A5: "PowerPacker decrunch: the same algorithm as T.EXE's (native: pp_decrunch)",
    0x019B: "off-screen planes to A000 through the Map Mask: 32,000 hooked byte writes a frame",
}


def main():
    data = open(EXE, "rb").read()
    hdr = struct.unpack_from("<H", data, 8)[0] * 16
    nrel, lfarlc = struct.unpack_from("<H", data, 6)[0], struct.unpack_from("<H", data, 0x18)[0]
    relocs = set()
    for i in range(nrel):
        o, sg = struct.unpack_from("<HH", data, lfarlc + 4 * i)
        relocs.add(sg * 16 + o)

    known = {s: f"fn_{s:05X}" for s, _ in FUNCS}
    bodies, lifted_refs, calls = [], [], set()
    for s, e in FUNCS:
        insns = Decoder(data[hdr + s:hdr + e], base_offset=s).decode_all()
        lifter = Lifter(hdr_size=hdr, known_funcs=known, reloc_words=relocs, load_seg=LOAD_SEG)
        lifter.dispatch = True
        lifter.far_base = 0
        lift16._CODE_SEG = "0000"
        lifter.jump_tables = {}
        body = lifter.lift_function(known[s], insns, s, is_far=False)
        body = body.replace("(CPU *cpu)\n{", "(CPU *cpu)\n{\n    cpu->cs = SEG_0000;", 1)
        if s in OVERRIDES:
            lifted_refs.append(body.replace(f"void {known[s]}(", f"void {known[s]}_lifted(", 1))
        else:
            bodies.append(body)
        calls |= lifter.func_calls
    stubs = sorted(c for c in calls if c not in known.values())
    if stubs:
        raise SystemExit(f"unresolved call targets: {stubs}")

    os.makedirs(OUT, exist_ok=True)
    with open(os.path.join(OUT, "recomp_000.c"), "w") as f:
        f.write('#include "recomp_all.h"\n\n' + "\n\n".join(bodies) + "\n")
    with open(os.path.join(OUT, "recomp_lifted.c"), "w") as f:
        f.write("/* the lifted bodies of the routines sf_native.c runs natively */\n")
        f.write("#ifdef TRAD_NATIVE_CHECK\n#include \"recomp_all.h\"\n\n")
        f.write("\n\n".join(lifted_refs) + "\n#endif\n")
    with open(os.path.join(OUT, "recomp_all.h"), "w") as f:
        f.write("#ifndef RECOMP_ALL_H\n#define RECOMP_ALL_H\n")
        f.write('#include "cpu.h"\n#include "runtime16.h"\n\n')
        f.write(f"#define LOAD_SEG 0x{LOAD_SEG:04X}u   /* image loads at LOAD_SEG:0000 */\n")
        f.write("#define IMGSEG(s) ((uint16_t)((s) + LOAD_SEG))\n")
        f.write("#define SEG_0000 IMGSEG(0x0000)\n\n")
        for _, n in sorted(known.items()):
            f.write(f"void {n}(CPU *cpu);\n")
        f.write("\nint  recomp_dispatch(CPU *cpu, unsigned seg, unsigned off);\n")
        f.write("void dispatch_near(CPU *cpu, unsigned seg, unsigned off);\n")
        f.write("void dispatch_far(CPU *cpu, unsigned seg, unsigned off);\n")
        f.write("\n#endif\n")
    with open(os.path.join(OUT, "recomp_dispatch.c"), "w") as f:
        f.write('#include "recomp_all.h"\n\n')
        f.write("typedef void (*recomp_fn)(CPU *);\n")
        f.write("static const struct { unsigned addr; recomp_fn fn; } g_disp[] = {\n")
        for s, n in sorted(known.items()):
            f.write(f"    {{0x{s:05X}, {n}}},\n")
        f.write("};\n\n")
        f.write("""/* SHOWFILM makes no indirect calls; this is for the host (the entry point)
 * and the lifter's retf, which dispatches a real return address. */
int recomp_dispatch(CPU *cpu, unsigned seg, unsigned off)
{
    unsigned addr = (((seg << 4) + off) - (LOAD_SEG << 4)) & 0xFFFFF;
    for (unsigned i = 0; i < sizeof g_disp / sizeof g_disp[0]; i++)
        if (g_disp[i].addr == addr) { g_disp[i].fn(cpu); return 1; }
    return host_dispatch_fallback(cpu, seg, off);
}
void dispatch_near(CPU *cpu, unsigned seg, unsigned off) { if (!recomp_dispatch(cpu, seg, off)) cpu->sp += 2; }
void dispatch_far(CPU *cpu, unsigned seg, unsigned off) { if (!recomp_dispatch(cpu, seg, off)) cpu->sp += 4; }
""")

    # own namespace, as the fx lift: fn_ -> sf_, recomp_dispatch -> sf_dispatch
    subs = [(re.compile(r"\bfn_([0-9A-F]{5})(?![0-9A-F])"), r"sf_\1"),
            (re.compile(r"\brecomp_dispatch\b"), "sf_dispatch"),
            (re.compile(r"\bdispatch_(near|far)\b"), r"sf_dispatch_\1")]
    for name in os.listdir(OUT):
        p = os.path.join(OUT, name)
        t = open(p).read()
        for rx, rep in subs:
            t = rx.sub(rep, t)
        open(p, "w").write(t)
    for a, why in OVERRIDES.items():
        print(f"  native override: sf_{a:05X}  ({why})")
    print(f"Lifted {len(FUNCS)} functions -> {OUT} (entry sf_{ENTRY:05X}, load segment {LOAD_SEG:04X})")


if __name__ == "__main__":
    main()

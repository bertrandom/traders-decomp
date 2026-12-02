#!/usr/bin/env python3
"""Function discovery for T.EXE (Traders, Turbo C++ 1990, 16-bit DOS MZ).

Runs pcrecomp's 16-bit analyzer (prologue scan) + largemodel16 far-call graph,
clipped at DGROUP (the C0 startup does `mov dx, DGROUP` as its first insn),
and writes work/functions.json for the lift driver and for scoring.

usage: python3 tools/analyze_traders.py [t|fx]
  t   T.EXE (the game)            -> work/functions.json
  fx  FXDRIVER.EXE (music driver) -> work/fx/functions.json
"""
import json, os, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from pcrecomp_home import pcrecomp_home          # noqa: E402
PCRECOMP = pcrecomp_home()
sys.path.insert(0, os.path.join(PCRECOMP, 'tools', 'disasm'))

from analyze import Analyzer                       # noqa: E402
from largemodel16 import build_call_graph          # noqa: E402


def mz(data):
    h = struct.unpack_from('<14H', data, 0)
    return dict(hdr=h[4] * 16, ss=h[7], sp=h[8], ip=h[10], cs=h[11],
                nrel=h[3], lfarlc=h[12])


def main():
    target = sys.argv[1] if len(sys.argv) > 1 else 't'
    exe = {'t': os.path.join(ROOT, 'original', 'Traders', 'T.EXE'),
           'fx': os.path.join(ROOT, 'work', 'unpacked', 'FXDRIVER.EXE')}[target]
    wdir = os.path.join(ROOT, 'work') if target == 't' else os.path.join(ROOT, 'work', target)
    data = open(exe, 'rb').read()
    h = mz(data)
    entry = h['hdr'] + h['cs'] * 16 + h['ip']
    # Turbo C c0.asm: `mov dx, DGROUP` (BA lo hi) is the first instruction.
    assert data[entry] == 0xBA, 'entry is not Turbo C c0 startup'
    dgroup = struct.unpack_from('<H', data, entry + 1)[0]
    code_end = h['hdr'] + dgroup * 16

    # Code segment bases = every relocated word value below DGROUP.
    segs = set()
    for i in range(h['nrel']):
        o, s = struct.unpack_from('<HH', data, h['lfarlc'] + 4 * i)
        fo = h['hdr'] + s * 16 + o
        v = struct.unpack_from('<H', data, fo)[0]
        if v < dgroup:
            segs.add(v)

    a = Analyzer(data)
    a.find_overlays()
    a.detect_all_functions()
    funcs = sorted((f for f in a.functions if f.start < code_end), key=lambda f: f.start)
    callees, callers, stats = build_call_graph(funcs, a.hdr_size, code_end)

    out = {
        'exe': os.path.basename(exe),
        'hdr_size': h['hdr'], 'entry': entry, 'dgroup': dgroup,
        'code_end': code_end, 'ss': h['ss'], 'sp': h['sp'],
        'code_segments': sorted(segs),
        'stats': stats,
        'functions': [dict(start=f.start, end=f.end, far=f.is_far,
                           seg=max((s for s in segs if h['hdr'] + s * 16 <= f.start), default=0),
                           callers=len(callers.get(f.start, ())),
                           callees=sorted(callees.get(f.start, ())))
                      for f in funcs],
    }
    os.makedirs(wdir, exist_ok=True)
    path = os.path.join(wdir, 'functions.json')
    json.dump(out, open(path, 'w'), indent=1)
    # Ghidra's function list (ExportFunctions.java), as image offsets. Ghidra
    # loads the MZ image at 1000:0000, so image offset = linear - 0x10000.
    gtxt = os.path.join(ROOT, 'work', 'ghidra', os.path.basename(exe) + '_functions.txt')
    if os.path.exists(gtxt):
        import re
        g = []
        for line in open(gtxt):
            m = re.match(r'([0-9a-f]{4}):([0-9a-f]{4}) \|\s*(\d+)', line)
            if m:
                g.append((int(m[1], 16) * 16 + int(m[2], 16) - 0x10000,
                          int(m[3]), f'{m[1]}:{m[2]}'))
        g.sort()
        json.dump(g, open(os.path.join(wdir, 'ghidra_funcs.json'), 'w'))
        print(f'ghidra: {len(g)} functions -> work/ghidra_funcs.json')

    roots = sum(1 for f in out['functions'] if f['callers'] == 0)
    print(f'DGROUP={dgroup:04X} code_end=0x{code_end:X} code_segs={len(segs)}')
    print(f'functions={len(funcs)} roots={roots} stats={stats}')
    print(f'wrote {path}')


if __name__ == '__main__':
    main()

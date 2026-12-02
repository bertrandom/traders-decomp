#!/usr/bin/env python3
"""disas.py START [END] - disassemble T.EXE by image offset (hex)."""
import os, sys
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pcrecomp_home import pcrecomp_home
sys.path.insert(0, os.path.join(pcrecomp_home(), 'tools', 'disasm'))
from decode16 import Decoder
d = open(os.path.join(ROOT, 'original', 'Traders', 'T.EXE'), 'rb').read()
H = 0x3600
s = int(sys.argv[1], 16); e = int(sys.argv[2], 16) if len(sys.argv) > 2 else s + 0x80
for i in Decoder(d[H + s:H + e], base_offset=s).decode_all():
    print(f'{i.offset:05X}  {i.raw.hex():14s} {i!r}')

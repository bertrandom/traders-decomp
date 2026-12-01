#!/bin/sh
# shots.sh OUT.png A.bmp B.bmp ... : tile BMP screenshots side by side (2x)
out=$1; shift
python3 - "$out" "$@" <<'PY'
import sys, struct, zlib
out, files = sys.argv[1], sys.argv[2:]
imgs = []
for f in files:
    d = open(f, 'rb').read(); w, h = struct.unpack_from('<ii', d, 18); h = abs(h)
    imgs.append([d[54 + y*w*3: 54 + (y+1)*w*3] for y in range(h)])
W, H = 320*len(imgs), 200
rows = []
for y in range(H):
    r = bytearray()
    for im in imgs:
        line = im[y]
        for x in range(320):
            b, g, rr = line[3*x:3*x+3]; r += bytes((rr, g, b))
    rows.append(b'\0' + bytes(r))
def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(b''.join(rows))) + chunk(b'IEND', b'')
open(out, 'wb').write(png)
PY

"""crop.py BMP OUT.png X0 Y0 X1 Y1 [SCALE]: write a PNG of a region of a host frame dump (fractions 0-1 of the
frame), downscaled by SCALE (default 1). For looking at UI state only."""
import struct
import sys
import zlib

src, out = sys.argv[1], sys.argv[2]
fx0, fy0, fx1, fy1 = (float(v) for v in sys.argv[3:7])
scale = int(sys.argv[7]) if len(sys.argv) > 7 else 1
d = open(src, 'rb').read()
off, = struct.unpack_from('<I', d, 10)
w, h = struct.unpack_from('<ii', d, 18)
bpp, = struct.unpack_from('<H', d, 28)
bu = h > 0
h = abs(h)
stride = (w * bpp // 8 + 3) & ~3
x0, x1 = int(fx0 * w), int(fx1 * w)
y0, y1 = int(fy0 * h), int(fy1 * h)
rows = []
for y in range(y0, y1, scale):
    row = (h - 1 - y) if bu else y
    base = off + row * stride
    line = bytearray(b'\x00')
    for x in range(x0, x1, scale):
        o = base + x * (bpp // 8)
        line += bytes((d[o + 2], d[o + 1], d[o]))
    rows.append(bytes(line))
ow = len(range(x0, x1, scale))
oh = len(rows)


def chunk(t, b):
    c = struct.pack('>I', len(b)) + t + b
    return c + struct.pack('>I', zlib.crc32(t + b) & 0xffffffff)


png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', ow, oh, 8, 2, 0, 0, 0))
png += chunk(b'IDAT', zlib.compress(b''.join(rows), 6)) + chunk(b'IEND', b'')
open(out, 'wb').write(png)
print(f"{out}: {ow}x{oh} from {w}x{h}")

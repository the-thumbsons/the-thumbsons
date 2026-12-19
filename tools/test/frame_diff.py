"""How much consecutive frame dumps differ: mean absolute difference (0-255) on a coarse grid, plus the share of
grid points that changed noticeably. Frames are the host's 32-bit BMP dumps."""
import struct
import sys


def load(path, step=8):
    d = open(path, 'rb').read()
    off, = struct.unpack_from('<I', d, 10)
    w, h = struct.unpack_from('<ii', d, 18)
    bu = h > 0
    h = abs(h)
    stride = w * 4
    px = []
    for y in range(0, h, step):
        row = (h - 1 - y) if bu else y
        base = off + row * stride
        for x in range(0, w, step):
            o = base + x * 4
            px.append((d[o], d[o + 1], d[o + 2]))
    return px


paths = sys.argv[1:]
prev = load(paths[0])
for p in paths[1:]:
    cur = load(p)
    diffs = [abs(a[0] - b[0]) + abs(a[1] - b[1]) + abs(a[2] - b[2]) for a, b in zip(prev, cur)]
    mean = sum(diffs) / (3 * len(diffs))
    changed = sum(1 for v in diffs if v > 60) / len(diffs)
    print(f"{p.rsplit('/', 1)[1]:<22} vs previous: mean diff {mean:5.1f}, changed {changed:6.1%}")
    prev = cur

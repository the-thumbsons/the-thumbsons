"""hud.py BMP...: is the game's HUD showing? Dark panel pixels behind the level box (bottom-left) and around the
build button (bottom-right)."""
import struct
import sys

for path in sys.argv[1:]:
    d = open(path, 'rb').read()
    off, = struct.unpack_from('<I', d, 10)
    w, h = struct.unpack_from('<ii', d, 18)
    bu = h > 0
    h = abs(h)

    def dark(fx0, fy0, fx1, fy1):
        k = n = 0
        for y in range(int(fy0 * h), int(fy1 * h), 4):
            base = off + ((h - 1 - y) if bu else y) * w * 4
            for x in range(int(fx0 * w), int(fx1 * w), 4):
                o = base + x * 4
                n += 1
                if d[o] < 45 and d[o + 1] < 45 and d[o + 2] < 45:
                    k += 1
        return k / n

    a, b = dark(0.06, 0.90, 0.20, 0.99), dark(0.945, 0.90, 0.995, 0.99)
    print(f"{path.rsplit('/', 1)[1]:<18} HUD {'showing' if a > 0.3 else 'hidden '} (level box {a:.0%}, build {b:.0%})")

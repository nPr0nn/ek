#!/usr/bin/env python3
# Writes sample 08's art into data/ (run from anywhere; plain Python, no imaging library).
#   sprites.png  64x16: four frames of a creature, squashing, with soft (semi-transparent) edges
#   light.png    64x64: a soft white disc for additive lights
#   tile.png     16x16: a ground tile that repeats
import math, os, struct, zlib

def png(path, w, h, pixels):
    raw = b''.join(b'\0' + bytes(pixels[y * w * 4:(y + 1) * w * 4]) for y in range(h))
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    data = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
    data += chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')
    open(path, 'wb').write(data)

here = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'data')
os.makedirs(here, exist_ok=True)

# Creature: an ellipse that squashes per frame, darker outline, two eyes; anti-aliased edge alpha.
w, h = 64, 16
px = [0] * (w * h * 4)
for f in range(4):
    sq = [1.0, 0.85, 0.75, 0.9][f]
    rx, ry = 6.5 / sq ** 0.5, 6.0 * sq
    cx, cy = f * 16 + 8, 16 - ry - 1.5
    for y in range(h):
        for x in range(f * 16, f * 16 + 16):
            d = math.hypot((x + 0.5 - cx) / rx, (y + 0.5 - cy) / ry)
            a = max(0.0, min(1.0, (1.0 - d) * 6.0 + 0.5))
            if a <= 0: continue
            edge = d > 0.78
            r, g, b = (40, 120, 60) if edge else (90, 200, 110)
            for ex in (-2.5, 2.5):
                if math.hypot(x + 0.5 - (cx + ex), y + 0.5 - (cy - 1.0)) < 1.3: r, g, b = (20, 30, 30)
            i = (y * w + x) * 4
            px[i:i + 4] = [r, g, b, int(a * 255 + 0.5)]
png(os.path.join(here, 'sprites.png'), w, h, px)

# Light: alpha falls off smoothly to zero at the edge.
n = 64
px = [0] * (n * n * 4)
for y in range(n):
    for x in range(n):
        d = math.hypot(x + 0.5 - n / 2, y + 0.5 - n / 2) / (n / 2)
        a = max(0.0, 1.0 - d) ** 2
        i = (y * n + x) * 4
        px[i:i + 4] = [255, 240, 200, int(a * 255 + 0.5)]
png(os.path.join(here, 'light.png'), n, n, px)

# Ground: grass with a few darker speckles, opaque, tiling seamlessly.
n = 16
px = [0] * (n * n * 4)
for y in range(n):
    for x in range(n):
        v = (x * 7 + y * 13) % 11
        g = 70 + (v % 4) * 6 - (14 if (x * 5 + y * 3) % 17 == 0 else 0)
        i = (y * n + x) * 4
        px[i:i + 4] = [30 + v, g, 35, 255]
png(os.path.join(here, 'tile.png'), n, n, px)
print('wrote', here)

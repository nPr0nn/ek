# Makes ek/base/ek_srgb_tables.h: sRGB bytes to linear light, and back.
#   python3 -I tools/image/srgb_tables.py > ek/base/ek_srgb_tables.h
# The way back is a line per bucket: 13 octaves (2^-13 to 1) of 32 buckets, picked by the float's top bits.
import struct
def dec(c): return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
def enc(l): return l * 12.92 if l <= 0.0031308 else 1.055 * l ** (1 / 2.4) - 0.055
def lit(x):
    s = '%.9g' % x
    return (s if '.' in s or 'e' in s else s + '.0') + 'f'
print('// Made by tools/image/srgb_tables.py: sRGB bytes to linear light, and lines back (value, slope per bucket).')
print('#ifndef EK_SRGB_TABLES_H\n#define EK_SRGB_TABLES_H\n')
print('static const f32 ek_srgb_linear[256] = {')
v = [lit(dec(i / 255)) for i in range(256)]
for i in range(0, 256, 8): print('  ' + ', '.join(v[i:i + 8]) + ',')
print('};\n\nstatic const f32 ek_srgb_lines[416][2] = {')
rows = []
for o in range(-13, 0):
    for k in range(32):
        a, b = 2.0 ** o * (1 + k / 32), 2.0 ** o * (1 + (k + 1) / 32)
        fa, fb = enc(a) * 255, enc(b) * 255
        s = (fb - fa) / (b - a)
        m = (enc((a + b) / 2) * 255 - (fa + fb) / 2) / 2  # the chord, lifted by half of what it misses in the middle
        rows.append('{ %s, %s }' % (lit(fa - s * a + m), lit(s)))
for i in range(0, 416, 4): print('  ' + ', '.join(rows[i:i + 4]) + ',')
print('};\n\n#endif')

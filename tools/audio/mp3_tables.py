#!/usr/bin/env python3
"""Makes ek/audio/ek_mp3_tables.h, the MP3 standard's tables our encoder needs,
from the ones in the decoder we vendor (ek/_vendors/dr/dr_mp3.h): the Huffman
codes by walking its decoding tables, the filter bank's window from its
synthesis window, the scale factor bands as they are. What the encoder writes
is then what that decoder reads. Run from the repository's root:

  python3 tools/audio/mp3_tables.py
"""
import re

src = open('ek/_vendors/dr/dr_mp3.h').read()

def ints(name):
    m = re.search(re.escape(name) + r'\s*(?:\[[^=]*\])*\s*=\s*\{(.*?)\};', src, re.S)
    return [int(x) for x in re.findall(r'-?\d+', m.group(1))]

tabs = ints('drmp3_int16 tabs')
tabindex = ints('drmp3_int16 tabindex')
tab32, tab33 = ints('drmp3_uint8 tab32'), ints('drmp3_uint8 tab33')
linbits = ints('drmp3_uint8 g_linbits')

def walk(base):
    codes = {}
    def level(width, offset, prefix, plen):
        for i in range(1 << width):
            leaf = tabs[base + i + offset]
            if leaf < 0:
                level(leaf & 7, -(leaf >> 3), prefix << width | i, plen + width)
            else:
                n = leaf >> 8
                if n > width: raise SystemExit('a leaf longer than its level')
                codes[(leaf & 15, leaf >> 4 & 15)] = (prefix << n | i >> (width - n), plen + n)
    level(5, 0, 0, 0)
    return codes

out = ["// Made by tools/audio/mp3_tables.py from the decoder's tables (ek/_vendors/dr/dr_mp3.h). Don't edit.", "",
       "#ifndef EK_MP3_TABLES_H", "#define EK_MP3_TABLES_H", "", '#include "base/ek_base.h"', "",
       "// Huffman tables 1 to 15 (and 16 and 24 for the ones with linbits): values 0..max in x and y, code and length at",
       "// first + x * (max + 1) + y."]
used = [1, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 15, 16, 24]
codes, lens, info = [], [], {}
for t in used:
    c = walk(tabindex[t])
    top = max(max(k) for k in c)
    if len(c) != (top + 1) ** 2: raise SystemExit(f'table {t}: {len(c)} codes')
    if sum(2.0 ** -n for _, n in c.values()) != 1.0: raise SystemExit(f'table {t} is not a complete code')
    info[t] = (len(codes), top)
    for x in range(top + 1):
        for y in range(top + 1):
            codes.append(c[(x, y)][0]); lens.append(c[(x, y)][1])

def array(kind, name, values, per):
    out.append(f'static const {kind} {name}[{len(values)}] = {{')
    for i in range(0, len(values), per): out.append('  ' + ', '.join(str(v) for v in values[i:i + per]) + ',')
    out.append('};')

array('u32', 'ek_mp3_code_word', codes, 16)
array('u8', 'ek_mp3_len', lens, 32)
row = lambda t: info.get(t if t < 16 else 16 if t < 24 else 24, (0, 0))
out.append('// Table t of 32: where its codes start, its largest value, its linbits.')
array('u16', 'ek_mp3_first', [row(t)[0] for t in range(32)], 16)
array('u8', 'ek_mp3_max', [row(t)[1] for t in range(32)], 32)
array('u8', 'ek_mp3_linbits', linbits, 32)

# Quadruples of values up to 1: v w x y as bits 8 4 2 1.
quads = []
for t, table in enumerate((tab32, tab33)):
    found = {}
    for bits in range(64): # the next 6 bits
        leaf = table[bits >> 2]
        if not leaf & 8:
            n = leaf & 3
            leaf = table[(leaf >> 3) + ((bits & 3) >> (2 - n))]
        n = leaf & 7
        found[leaf >> 4] = (bits >> (6 - n), n)
    if len(found) != 16 or sum(2.0 ** -n for _, n in found.values()) != 1.0: raise SystemExit(f'count1 table {t}')
    quads.append([found[v] for v in range(16)])
out.append('// Quadruples (v w x y: bits 8 4 2 1): table A, then B.')
array('u8', 'ek_mp3_quad_code', [q[0] for t in quads for q in t], 16)
array('u8', 'ek_mp3_quad_len', [q[1] for t in quads for q in t], 16)

# The synthesis window, half of it (the other half mirrors): 65536 times the standard's D.
win = ints('float g_win')
w = [0] * 257
for r in range(15):
    for c in range(16):
        v = win[r * 16 + c]
        w[32 * ((c + 1) // 2) + (r + 1 if c % 2 == 0 else -(r + 1))] = v if c % 2 == 0 else -v
synth = src[src.index('static void drmp3d_synth_pair('):][:2000] # positions 0 and 16 of each row are constants here
w[0], w[256] = 0, 75038
for i, v in {16: -5, 32: -29, 48: -104, 64: 213, 80: 146, 96: -459, 112: -1567, 128: 2037, 144: -45, 160: -5153,
             176: -9727, 192: 6574, 208: -9975, 224: -37489, 240: -64019}.items():
    if abs(v) > 9 and not re.search(r'\b%d\b' % abs(v), synth): raise SystemExit(f'{v} is not in the synthesis code')
    w[i] = v
out.append('// The window, 65536 times the standard\'s synthesis window; 257..511 mirror it.')
array('s32', 'ek_mp3_window', w, 12)

long_, short_ = ints('drmp3_uint8 g_scf_long'), ints('drmp3_uint8 g_scf_short')
out.append('// Scale factor bands\' widths, rows as dr_mp3 has them: MPEG-2.5 11025, 12000 and 8000, MPEG-2 22050, 24000 and 16000')
out.append('// (2, 3, 4), MPEG-1 44100, 48000 and 32000 (5, 6, 7); ek_mp3_rates picks.')
array('u8', 'ek_mp3_long_bands', long_, 23)
array('u8', 'ek_mp3_short_bands', short_, 40)
out += ['', '#endif', '']
open('ek/audio/ek_mp3_tables.h', 'w').write('\n'.join(out))
print(len(codes), 'codes')

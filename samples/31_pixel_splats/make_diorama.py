#!/usr/bin/env python3
# Makes assets/diorama/diorama.gltf (and .bin): sample 31's floating island, a cottage, trees, a pond, rocks and
# flowers, low-poly and flat-shaded, its colours in vertex colours (one material, white). Ours, public domain (CC0).
# Seeded: the same file every run. Small details are painted into grids of small triangles rather than laid over
# a surface, so the splats of a cell never average two surfaces (a door over a wall would come out half door).
#
#   python3 samples/31_pixel_splats/make_diorama.py
import json, math, os, random, struct

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "assets", "diorama")
rng = random.Random(31)

positions, normals, colors = [], [], []


def srgb(c):  # sRGB bytes to glTF's linear floats
    out = []
    for v in c:
        v = v / 255.0
        out.append(v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4)
    return out + [1.0]


def sub(a, b): return [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
def add(a, b): return [a[0] + b[0], a[1] + b[1], a[2] + b[2]]
def mul(a, s): return [a[0] * s, a[1] * s, a[2] * s]
def cross(a, b): return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def norm(a):
    l = math.sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]) or 1.0
    return [a[0] / l, a[1] / l, a[2] / l]


def tri(a, b, c, color):
    n = norm(cross(sub(b, a), sub(c, a)))
    for p in (a, b, c):
        positions.append(list(p))
        normals.append(n)
        colors.append(srgb(color))


def quad(a, b, c, d, color):  # counter-clockwise seen from the front
    tri(a, b, c, color)
    tri(a, c, d, color)


def vary(c, amount=10):  # a colour a little lighter or darker
    k = rng.uniform(-amount, amount)
    return [max(0, min(255, int(v + k))) for v in c]


def panel(origin, u, v, nu, nv, color_at):  # a grid of nu x nv quads over u, v; color_at(s, t) in 0..1
    for i in range(nu):
        for j in range(nv):
            s0, s1, t0, t1 = i / nu, (i + 1) / nu, j / nv, (j + 1) / nv
            p = lambda s, t: add(origin, add(mul(u, s), mul(v, t)))
            quad(p(s0, t0), p(s1, t0), p(s1, t1), p(s0, t1), color_at((s0 + s1) / 2, (t0 + t1) / 2))


def turn(p, center, angle):  # about +Y
    x, z = p[0] - center[0], p[2] - center[2]
    c, s = math.cos(angle), math.sin(angle)
    return [center[0] + x * c + z * s, p[1], center[2] - x * s + z * c]


# The island: a polar grid on top (gentle hills, the pond and the path painted in), cliffs of earth and rock below.
RINGS, SEGMENTS, RADIUS = 10, 40, 4.6
POND, POND_R = (2.1, 1.3), 1.05
DOOR = (-1.0, -0.15)
edge = [RADIUS * rng.uniform(0.9, 1.05) for _ in range(SEGMENTS)]
for k in range(2):  # smooth the outline
    edge = [(edge[i - 1] + 2 * edge[i] + edge[(i + 1) % SEGMENTS]) / 4 for i in range(SEGMENTS)]


def ground(x, z):
    d = math.hypot(x - POND[0], z - POND[1])
    if d < POND_R:
        return -0.08
    return 0.18 * math.sin(x * 0.9 + 1.0) * math.cos(z * 0.7) + 0.12 * math.sin(z * 1.7 - x * 0.4) + 0.12


def top_point(ring, seg):
    a = 2 * math.pi * seg / SEGMENTS
    r = edge[seg % SEGMENTS] * ring / RINGS
    x, z = r * math.cos(a), r * math.sin(a)
    return [x, ground(x, z), z]


def path_distance(x, z):  # from the cottage door to the pond's edge
    ax, az = DOOR
    bx, bz = POND[0] - 0.8, POND[1] - 0.5
    t = max(0.0, min(1.0, ((x - ax) * (bx - ax) + (z - az) * (bz - az)) / ((bx - ax) ** 2 + (bz - az) ** 2)))
    return math.hypot(x - (ax + t * (bx - ax)), z - (az + t * (bz - az)))


def top_color(c):
    x, z = c[0], c[2]
    if math.hypot(x - POND[0], z - POND[1]) < POND_R:
        return vary([70, 140, 200], 6)
    if path_distance(x, z) < 0.28:
        return vary([200, 180, 135], 8)
    return vary([96, 168, 72] if rng.random() < 0.6 else [120, 182, 80], 8)


for ring in range(RINGS):
    for seg in range(SEGMENTS):
        a, b = top_point(ring, seg), top_point(ring, seg + 1)
        c, d = top_point(ring + 1, seg + 1), top_point(ring + 1, seg)
        if ring == 0:
            tri(a, c, d, top_color(mul(add(c, d), 0.5)))
        else:
            mid = mul(add(add(a, b), add(c, d)), 0.25)
            quad(a, b, c, d, top_color(mid))
# Cliffs: earth, then rock tapering under.
for seg in range(SEGMENTS):
    a, b = top_point(RINGS, seg), top_point(RINGS, seg + 1)
    levels = [(1.0, None), (1.0, -0.55), (0.78, -1.25), (0.42, -2.1), (0.0, -2.6)]
    prev = (a, b)
    for scale, y in levels[1:]:
        pa = [a[0] * scale, y, a[2] * scale]
        pb = [b[0] * scale, y, b[2] * scale]
        color = vary([132, 92, 58], 8) if y > -0.6 else vary([118, 112, 112], 10)
        if scale == 0.0:
            tri(prev[1], [0, y, 0], prev[0], color)
        else:
            quad(prev[0], prev[1], pb, pa, color)
        prev = (pa, pb)

# The cottage: plaster walls with a door and windows painted in, a gabled roof, a chimney.
HOUSE, HOUSE_ANGLE = [-1.3, 0.0, -1.2], math.radians(-20)
W, D, H = 2.0, 1.5, 1.25
base_y = ground(HOUSE[0], HOUSE[2]) - 0.05
PLASTER, FRAME, GLASS, DOOR_C = [236, 224, 196], [110, 74, 48], [140, 190, 226], [124, 80, 48]


def wall_color(door, windows):
    def at(s, t):
        if door and abs(s - 0.5) < 0.13 and t < 0.62:
            return DOOR_C
        for wx in windows:
            if abs(s - wx) < 0.11 and 0.4 < t < 0.75:
                return GLASS if abs(s - wx) < 0.075 and 0.45 < t < 0.7 else FRAME
        return PLASTER
    return at


def house_point(x, y, z):
    return turn([HOUSE[0] + x, base_y + y, HOUSE[2] + z], HOUSE, HOUSE_ANGLE)


def house_panel(o, u, v, nu, nv, color_at):
    for i in range(nu):
        for j in range(nv):
            s0, s1, t0, t1 = i / nu, (i + 1) / nu, j / nv, (j + 1) / nv
            p = lambda s, t: house_point(*add(o, add(mul(u, s), mul(v, t))))
            quad(p(s0, t0), p(s1, t0), p(s1, t1), p(s0, t1), color_at((s0 + s1) / 2, (t0 + t1) / 2))


hw, hd = W / 2, D / 2
house_panel([-hw, 0, hd], [W, 0, 0], [0, H, 0], 20, 12, wall_color(True, [0.18, 0.82]))     # front (+z)
house_panel([hw, 0, -hd], [-W, 0, 0], [0, H, 0], 20, 12, wall_color(False, [0.3, 0.7]))     # back
house_panel([hw, 0, hd], [0, 0, -D], [0, H, 0], 15, 12, wall_color(False, [0.5]))           # right
house_panel([-hw, 0, -hd], [0, 0, D], [0, H, 0], 15, 12, wall_color(False, [0.5]))          # left
# Gables and roof.
RIDGE = H + 0.8
for z, flip in ((hd, False), (-hd, True)):
    a, b, c = house_point(-hw, H, z), house_point(hw, H, z), house_point(0, RIDGE, z)
    if flip:
        tri(b, a, c, PLASTER)
    else:
        tri(a, b, c, PLASTER)
ROOF = [178, 74, 58]
o = 0.18  # overhang
for side in (-1, 1):
    eave = [side * (hw + o), H - o * 0.8, 0]
    ridge = [0, RIDGE + 0.04, 0]
    for k in range(8):  # rows of tiles, alternately a shade apart
        t0, t1 = k / 8, (k + 1) / 8
        e0 = add(eave, mul(sub(ridge, eave), t0))
        e1 = add(eave, mul(sub(ridge, eave), t1))
        color = ROOF if k % 2 == 0 else [160, 64, 52]
        p = [house_point(e0[0], e0[1], hd + o), house_point(e0[0], e0[1], -hd - o),
             house_point(e1[0], e1[1], -hd - o), house_point(e1[0], e1[1], hd + o)]
        if side > 0:
            quad(p[0], p[1], p[2], p[3], color)
        else:
            quad(p[1], p[0], p[3], p[2], color)


def box(center, size, color, angle=0.0, pivot=None, top=None):
    x, y, z = center
    sx, sy, sz = size[0] / 2, size[1] / 2, size[2] / 2
    pv = pivot or center
    P = lambda dx, dy, dz: turn([x + dx * sx, y + dy * sy, z + dz * sz], pv, angle)
    faces = [((1, -1, -1), (1, 1, -1), (1, 1, 1), (1, -1, 1)), ((-1, -1, 1), (-1, 1, 1), (-1, 1, -1), (-1, -1, -1)),
             ((-1, 1, -1), (-1, 1, 1), (1, 1, 1), (1, 1, -1)), ((-1, -1, -1), (1, -1, -1), (1, -1, 1), (-1, -1, 1)),
             ((-1, -1, 1), (1, -1, 1), (1, 1, 1), (-1, 1, 1)), ((1, -1, -1), (-1, -1, -1), (-1, 1, -1), (1, 1, -1))]
    for i, f in enumerate(faces):
        quad(*[P(*c) for c in f], top if (top and i == 2) else color)


box(add(HOUSE, [0.55, base_y + RIDGE - 0.1, -0.35]), [0.3, 0.9, 0.3], [130, 128, 132], HOUSE_ANGLE, HOUSE, [60, 56, 56])


def cone(center, radius, height, color, n=9):
    tip = add(center, [0, height, 0])
    ring = [add(center, [radius * math.cos(2 * math.pi * i / n), 0, radius * math.sin(2 * math.pi * i / n)]) for i in range(n)]
    for i in range(n):
        a, b = ring[i], ring[(i + 1) % n]
        tri(a, tip, b, vary(color, 8))
        tri(b, center, a, vary([c * 0.7 for c in color], 4))


def prism(center, radius, height, color, n=6):
    for i in range(n):
        a0 = 2 * math.pi * i / n
        a1 = 2 * math.pi * (i + 1) / n
        p0 = add(center, [radius * math.cos(a0), 0, radius * math.sin(a0)])
        p1 = add(center, [radius * math.cos(a1), 0, radius * math.sin(a1)])
        quad(p0, add(p0, [0, height, 0]), add(p1, [0, height, 0]), p1, vary(color, 6))


def blob(center, radius, color, squash=1.0, rings=4, segs=7):
    pts = {}
    for r in range(rings + 1):
        for s in range(segs):
            th, ph = math.pi * r / rings, 2 * math.pi * s / segs
            k = 1.0 if r in (0, rings) else rng.uniform(0.85, 1.1)
            pts[r, s] = add(center, [radius * k * math.sin(th) * math.cos(ph), radius * squash * k * math.cos(th),
                                     radius * k * math.sin(th) * math.sin(ph)])
    for r in range(rings):
        for s in range(segs):
            a, b, c, d = pts[r, s], pts[r, (s + 1) % segs], pts[r + 1, (s + 1) % segs], pts[r + 1, s]
            if r == 0:
                tri(a, c, d, vary(color, 10))
            elif r == rings - 1:
                tri(a, b, d, vary(color, 10))
            else:
                quad(a, b, c, d, vary(color, 10))


def tree(x, z, kind):
    y = ground(x, z) - 0.05
    if kind == "pine":
        prism([x, y, z], 0.1, 0.5, [104, 70, 44])
        for k, (r, h) in enumerate(((0.7, 0.9), (0.55, 0.8), (0.38, 0.7))):
            cone([x, y + 0.4 + k * 0.45, z], r, h, [44, 104, 70])
    else:
        prism([x, y, z], 0.13, 0.9, [110, 74, 46])
        blob([x, y + 1.25, z], 0.62, [74, 150, 62])
        blob([x + 0.32, y + 1.05, z + 0.12], 0.4, [96, 170, 70])


for x, z, kind in ((-3.1, 1.2, "round"), (-2.4, 2.6, "pine"), (0.4, -3.0, "pine"), (3.2, -1.4, "round"), (-3.4, -1.6, "pine")):
    tree(x, z, kind)
for x, z, r in ((1.0, 2.6, 0.32), (3.3, 1.9, 0.25), (-0.6, 3.4, 0.38), (2.6, -2.8, 0.3)):
    blob([x, ground(x, z), z], r, [138, 134, 130], squash=0.6)
for i in range(22):  # flowers
    a, r = rng.uniform(0, 2 * math.pi), rng.uniform(0.8, 3.8)
    x, z = r * math.cos(a), r * math.sin(a)
    if math.hypot(x - POND[0], z - POND[1]) < POND_R + 0.2 or path_distance(x, z) < 0.4:
        continue
    if math.hypot(x - HOUSE[0], z - HOUSE[2]) < 1.6:
        continue
    color = rng.choice([[232, 72, 80], [246, 210, 74], [240, 240, 240], [180, 110, 220]])
    box([x, ground(x, z) + 0.08, z], [0.12, 0.12, 0.12], color)

# glTF: one mesh, one primitive, non-indexed triangles given indices 0..n-1 (ek's cooker wants indices).
n = len(positions)
pos = b"".join(struct.pack("<3f", *p) for p in positions)
nor = b"".join(struct.pack("<3f", *p) for p in normals)
col = b"".join(struct.pack("<4f", *c) for c in colors)
idx = b"".join(struct.pack("<I", i) for i in range(n))
blob_bytes = pos + nor + col + idx
lo = [min(p[k] for p in positions) for k in range(3)]
hi = [max(p[k] for p in positions) for k in range(3)]
views, accessors, at = [], [], 0
for data, comp, kind, target in ((pos, 5126, "VEC3", 34962), (nor, 5126, "VEC3", 34962), (col, 5126, "VEC4", 34962),
                                  (idx, 5125, "SCALAR", 34963)):
    views.append({"buffer": 0, "byteOffset": at, "byteLength": len(data), "target": target})
    accessors.append({"bufferView": len(views) - 1, "componentType": comp, "count": n, "type": kind})
    at += len(data)
accessors[0]["min"], accessors[0]["max"] = lo, hi
gltf = {
    "asset": {"version": "2.0", "generator": "ek samples/31_pixel_splats/make_diorama.py"},
    "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": "island"}],
    "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "COLOR_0": 2}, "indices": 3, "material": 0}]}],
    "materials": [{"name": "painted", "pbrMetallicRoughness": {"baseColorFactor": [1, 1, 1, 1], "metallicFactor": 0.0,
                                                                "roughnessFactor": 0.9}}],
    "buffers": [{"uri": "diorama.bin", "byteLength": len(blob_bytes)}],
    "bufferViews": views, "accessors": accessors,
}
os.makedirs(OUT, exist_ok=True)
with open(os.path.join(OUT, "diorama.bin"), "wb") as f:
    f.write(blob_bytes)
with open(os.path.join(OUT, "diorama.gltf"), "w") as f:
    json.dump(gltf, f, indent=1)
print(f"{n // 3} triangles, {len(blob_bytes)} bytes")

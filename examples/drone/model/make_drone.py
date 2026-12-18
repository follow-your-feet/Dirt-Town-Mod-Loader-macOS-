#!/usr/bin/env python3
"""The drone's model, built from primitives: writes ../assets/game/drone.glb for the game's packer.

    python3 model/make_drone.py && python3 <dirt-town-mods>/tools/mod_build.py assets/game && rm assets/game/drone.glb

The item's frame: +x the drone's left, +y up, +z forward, metres, origin the body's. Node tree:
  drone          the body's part (nothing drawn of its own)
    airframe     shell, arms, motors, legs, camera: the render script turns it to where the drone flies
      prop_fl .. prop_br   two-bladed props, spun by the render script about their own up
      led_front, led_back  self-lit ([model] lit)
    shoe_l, shoe_r         empty: the rig's belt shoes, so the game draws no track of its own
"""
import json
import math
import struct
from pathlib import Path

OUT = Path(__file__).resolve().parent.parent / "assets" / "game" / "drone.glb"
SCALE = 1.75   # the figures below are a 0.6 m drone's; drone.toml's boxes, skids and rig are this size times SCALE


def sub(a, b): return [a[i] - b[i] for i in range(3)]
def add(a, b): return [a[i] + b[i] for i in range(3)]
def mul(a, s): return [a[i] * s for i in range(3)]
def dot(a, b): return sum(a[i] * b[i] for i in range(3))
def cross(a, b): return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
def norm(a):
    l = math.sqrt(dot(a, a)) or 1
    return mul(a, 1 / l)


class Prim:
    """One material's triangles of one node."""
    def __init__(self):
        self.pos, self.nrm, self.col, self.idx = [], [], [], []

    def tri_list(self, verts, normals, tris, colour, centre):
        """Adds a convex piece; each triangle wound to face away from centre."""
        base = len(self.pos)
        self.pos += verts
        self.nrm += normals
        self.col += [colour] * len(verts)
        for a, b, c in tris:
            n = cross(sub(verts[b], verts[a]), sub(verts[c], verts[a]))
            mid = mul(add(add(verts[a], verts[b]), verts[c]), 1 / 3)
            if dot(n, sub(mid, centre)) < 0: b, c = c, b
            self.idx += [base + a, base + b, base + c]


class Node:
    def __init__(self, name, at=(0, 0, 0), parent=None):
        self.name, self.at, self.kids, self.prims = name, list(at), [], {}
        if parent: parent.kids.append(self)

    def prim(self, mat):
        return self.prims.setdefault(mat, Prim())

    def box(self, mat, centre, half, colour=(1, 1, 1), axes=None):
        """An oriented box: axes three unit vectors (default the node's)."""
        ax = axes or [[1, 0, 0], [0, 1, 0], [0, 0, 1]]
        verts, normals, tris = [], [], []
        for k in range(3):
            for s in (-1, 1):
                n = mul(ax[k], s)
                u, v = ax[(k + 1) % 3], ax[(k + 2) % 3]
                hu, hv, hk = half[(k + 1) % 3], half[(k + 2) % 3], half[k]
                c = add(centre, mul(n, hk))
                b = len(verts)
                for du, dv in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                    verts.append(add(c, add(mul(u, du * hu), mul(v, dv * hv))))
                    normals.append(n)
                tris += [(b, b + 1, b + 2), (b, b + 2, b + 3)]
        self.prim(mat).tri_list(verts, normals, tris, colour, centre)

    def cyl(self, mat, p0, p1, r, colour=(1, 1, 1), segs=20, r1=None):
        """A capped cylinder (or cone frustum to radius r1) from p0 to p1."""
        r1 = r if r1 is None else r1
        a = norm(sub(p1, p0))
        u = norm(cross(a, [0, 1, 0] if abs(a[1]) < 0.9 else [1, 0, 0]))
        v = cross(a, u)
        verts, normals, tris = [], [], []
        slope = (r - r1) / math.dist(p0, p1)
        for i in range(segs):
            t = 2 * math.pi * i / segs
            d = add(mul(u, math.cos(t)), mul(v, math.sin(t)))
            n = norm(add(d, mul(a, slope)))
            verts += [add(p0, mul(d, r)), add(p1, mul(d, r1))]
            normals += [n, n]
        for i in range(segs):
            j = (i + 1) % segs
            tris += [(2 * i, 2 * j, 2 * j + 1), (2 * i, 2 * j + 1, 2 * i + 1)]
        for end, rad, sgn in ((p0, r, -1), (p1, r1, 1)):
            b = len(verts)
            verts.append(end), normals.append(mul(a, sgn))
            for i in range(segs):
                t = 2 * math.pi * i / segs
                verts.append(add(end, mul(add(mul(u, math.cos(t)), mul(v, math.sin(t))), rad)))
                normals.append(mul(a, sgn))
            tris += [(b, b + 1 + i, b + 1 + (i + 1) % segs) for i in range(segs)]
        self.prim(mat).tri_list(verts, normals, tris, colour, mul(add(p0, p1), 0.5))

    def blob(self, mat, centre, radii, colour=(1, 1, 1), lat=12, lon=24, power=1.0, ymin=-1.0):
        """An ellipsoid (power < 1 squarer); its rings below ymin (a share of the y radius) cut flat."""
        verts, normals, tris = [], [], []
        rings = []
        ph0 = math.asin(ymin)
        for i in range(lat + 1):
            ph = ph0 + (math.pi / 2 - ph0) * i / lat
            sy = math.sin(ph)
            ring = []
            for j in range(lon):
                th = 2 * math.pi * j / lon
                f = lambda x: math.copysign(abs(x) ** power, x)
                cx, cz = f(math.cos(ph)) * f(math.cos(th)), f(math.cos(ph)) * f(math.sin(th))
                p = [centre[0] + radii[0] * cx, centre[1] + radii[1] * f(sy), centre[2] + radii[2] * cz]
                ring.append(len(verts))
                verts.append(p)
                normals.append(norm([cx / radii[0], f(sy) / radii[1], cz / radii[2]]))
            rings.append(ring)
        for i in range(lat):
            for j in range(lon):
                a, b = rings[i][j], rings[i][(j + 1) % lon]
                c, d = rings[i + 1][(j + 1) % lon], rings[i + 1][j]
                if verts[a] != verts[b]: tris.append((a, b, c))
                if verts[c] != verts[d]: tris.append((a, c, d))
        if ymin > -1:   # the flat bottom
            b = len(verts)
            yb = centre[1] + radii[1] * math.copysign(abs(ymin) ** power, ymin)
            verts.append([centre[0], yb, centre[2]]), normals.append([0, -1, 0])
            for j in range(lon):
                verts.append(list(verts[rings[0][j]])), normals.append([0, -1, 0])
            tris += [(b, b + 1 + j, b + 1 + (j + 1) % lon) for j in range(lon)]
        self.prim(mat).tri_list(verts, normals, tris, colour, centre)


WHITE, CARBON, ORANGE = (1, 1, 1), (0.10, 0.10, 0.11), (1, 1, 1)
root = Node("drone")
air = Node("airframe", parent=root)

# Shell: a rounded body, an orange stripe band, a dark top hatch and a tinted canopy at the nose.
air.blob("paint:shell", [0, 0.0, -0.01], [0.085, 0.045, 0.15], WHITE, power=0.75, ymin=-0.7)
air.blob("paint:accent", [0, 0.012, -0.01], [0.088, 0.02, 0.152], ORANGE, power=0.75)
air.blob("dark", [0, 0.038, -0.03], [0.05, 0.016, 0.08], CARBON, power=0.8)
air.blob("glass", [0, 0.008, 0.115], [0.05, 0.028, 0.04], (0.15, 0.2, 0.25))
air.box("dark", [0, -0.005, -0.16], [0.03, 0.02, 0.01], CARBON)   # battery latch

# Arms to the four motors, the motors' stators and bells.
MOTORS = {"fl": (0.255, 0.255), "fr": (-0.255, 0.255), "bl": (0.255, -0.255), "br": (-0.255, -0.255)}
for key, (x, z) in MOTORS.items():
    tip = [x, 0.035, z]
    air.cyl("dark", [x * 0.2, 0.02, z * 0.2], tip, 0.014, CARBON, segs=12, r1=0.011)
    air.box("dark", [x * 0.55, 0.026, z * 0.55], [0.012, 0.008, 0.06], CARBON,
            axes=[norm([z, 0, -x]), [0, 1, 0], norm([x, 0, z])])   # a web under the arm
    air.cyl("dark", [x, 0.02, z], [x, 0.045, z], 0.026, CARBON)
    air.cyl("steel", [x, 0.045, z], [x, 0.07, z], 0.03, (0.75, 0.76, 0.78), r1=0.027)
    air.cyl("paint:accent", [x, 0.07, z], [x, 0.075, z], 0.02, ORANGE, r1=0.012)

# Landing gear: four legs splayed out from under the shell to rubber feet; the feet's soles at the skids' -0.25.
for sx in (1, -1):
    for sz in (1, -1):
        top, foot = [0.05 * sx, -0.03, 0.08 * sz], [0.13 * sx, -0.233, 0.15 * sz]
        air.cyl("dark", top, foot, 0.009, CARBON, segs=10, r1=0.007)
        air.blob("rubber", foot, [0.017, 0.017, 0.017], (0.08, 0.08, 0.08), lat=8, lon=12)
    air.cyl("dark", [0.13 * sx, -0.233, -0.15], [0.13 * sx, -0.233, 0.15], 0.006, CARBON, segs=8)   # a skid rail

# The camera on its gimbal under the nose.
air.cyl("dark", [0, -0.035, 0.12], [0, -0.05, 0.12], 0.012, CARBON)
air.blob("dark", [0, -0.07, 0.125], [0.025, 0.025, 0.025], CARBON, lat=10, lon=16)
air.cyl("glass", [0, -0.07, 0.14], [0, -0.07, 0.152], 0.013, (0.05, 0.08, 0.12))

# Lamps: white at the nose, red at the tail, drawn self-lit.
led_f = Node("led_front", parent=air)
for sx in (1, -1): led_f.box("lamp", [0.255 * sx, 0.012, 0.283], [0.012, 0.006, 0.004], (1, 1, 1))
led_b = Node("led_back", parent=air)
for sx in (1, -1): led_b.box("lamp", [0.255 * sx, 0.012, -0.283], [0.012, 0.006, 0.004], (1, 0.08, 0.05))

# Props: two blades each, pitched and tapered, on a spinner; their node at the motor's top, turned about its up.
for key, (x, z) in MOTORS.items():
    p = Node("prop_" + key, at=[x, 0.08, z], parent=air)
    spin = 1 if key in ("fl", "br") else -1
    p.cyl("steel", [0, -0.005, 0], [0, 0.012, 0], 0.012, (0.75, 0.76, 0.78), r1=0.006)
    for s in (1, -1):
        for i, (r0, r1, w) in enumerate(((0.012, 0.06, 0.016), (0.06, 0.105, 0.013), (0.105, 0.13, 0.009))):
            mid = (r0 + r1) / 2
            pitch = math.radians(16 - 6 * i) * spin
            along = [s, 0, 0]
            chord = [0, math.sin(pitch), math.cos(pitch)]
            p.box("dark", [s * mid, 0.004, 0], [(r1 - r0) / 2 + 0.002, w, 0.0025], CARBON,
                  axes=[along, chord, norm(cross(along, chord))])

Node("shoe_l", at=[0.16, -0.19, 0], parent=root)
Node("shoe_r", at=[-0.16, -0.19, 0], parent=root)


def write(path):
    nodes, meshes, accessors, views, materials, blob = [], [], [], [], {}, bytearray()

    def acc(data, fmt, comp, kind, minmax=False, target=34962):
        while len(blob) % 4: blob.append(0)
        off = len(blob)
        for d in data: blob.extend(struct.pack(fmt, *(d if isinstance(d, (list, tuple)) else [d])))
        views.append({"buffer": 0, "byteOffset": off, "byteLength": len(blob) - off, "target": target})
        a = {"bufferView": len(views) - 1, "componentType": comp, "count": len(data), "type": kind}
        if minmax: a["min"], a["max"] = [min(d[i] for d in data) for i in range(3)], [max(d[i] for d in data) for i in range(3)]
        accessors.append(a)
        return len(accessors) - 1

    def visit(n):
        i = len(nodes)
        node = {"name": n.name}
        nodes.append(node)
        if any(n.at): node["translation"] = mul(n.at, SCALE)
        if n.prims:
            prims = []
            for mat, p in n.prims.items():
                m = materials.setdefault(mat, len(materials))
                prims.append({"attributes": {"POSITION": acc([mul(q, SCALE) for q in p.pos], "<3f", 5126, "VEC3", True),
                                             "NORMAL": acc(p.nrm, "<3f", 5126, "VEC3"),
                                             "COLOR_0": acc(p.col, "<3f", 5126, "VEC3")},
                              "indices": acc(p.idx, "<I", 5125, "SCALAR", target=34963), "material": m})
            meshes.append({"name": n.name, "primitives": prims})
            node["mesh"] = len(meshes) - 1
        if n.kids: node["children"] = [visit(k) for k in n.kids]
        return i

    top = visit(root)
    doc = {"asset": {"version": "2.0", "generator": "make_drone.py"}, "scene": 0, "scenes": [{"nodes": [top]}],
           "nodes": nodes, "meshes": meshes, "accessors": accessors, "bufferViews": views,
           "materials": [{"name": k} for k in sorted(materials, key=materials.get)],
           "buffers": [{"byteLength": len(blob)}]}
    js = json.dumps(doc).encode()
    js += b" " * (-len(js) % 4)
    while len(blob) % 4: blob.append(0)
    out = struct.pack("<4sII", b"glTF", 2, 12 + 8 + len(js) + 8 + len(blob))
    out += struct.pack("<I4s", len(js), b"JSON") + js + struct.pack("<I4s", len(blob), b"BIN\0") + bytes(blob)
    path.write_bytes(out)
    print("wrote %s: %d nodes, %d triangles" % (path, len(nodes), sum(len(a) for a in [])
          or sum(accessors[p["indices"]]["count"] // 3 for m in meshes for p in m["primitives"])))


write(OUT)

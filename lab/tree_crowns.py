"""Build the tree crowns' leaf cards: data/art/trees/crown-{leaf,pine}[-b]-{0,1,2}.glb.

Our own geometry, no third-party model. The leaves stand in clumps on the branches of wood-*-0.glb (the clump
centres are the k-means of that model's spray twigs), with gaps of sky between the clumps and an uneven outline,
as a real crown has. The 4.0 crowns were 140 cards of half the crown's width each, which read as curtains.

A crown's mesh is one unit wide and one unit tall, and the game scales it to the measured width and height, so a
tree is stretched about 1.6 times more upward than sideways (estimate for the canopy map's crowns). Every card is
built squashed by that much, so it draws square.

Levels of detail share the clumps: level 0 has many small cards a clump, level 1 a few, level 2 two large ones,
so the outline holds where one level fades into the next. Level 1 and 2 keep their old wood (first primitive).

crown-*-one.glb is the tree drawn at every distance (osds.Trees.One): level 2's cards on level 2's wood drawn thicker, as
beside the car its trunk was thinner than the near level's. Each broadleaf card shows four pictures of half the size
instead of one: one picture on a 3.4 m card drew leaves about 28 cm long. Conifers gained nothing by it. crown-leaf*-bare.glb is the same tree without leaves, for winter:
limbs that reach every clump, and fans of twigs that grow out of their ends.

Run from the repository root: python lab/tree_crowns.py [--one] [--preview out.png]
--one: only the crown-*-one.glb and crown-*-bare.glb files, from the files that are there.
"""
import argparse
import json
import struct
from pathlib import Path

import numpy as np

ART = Path("data/art/trees")
STRETCH = 1.6  # height over width of a drawn tree against its mesh (estimate)


def load(path):
    """Primitives of one of our glb files: (positions, normals, uvs, triangles)."""
    raw = path.read_bytes()
    n = struct.unpack("<I", raw[12:16])[0]
    doc, blob = json.loads(raw[20:20 + n]), raw[28 + n:]

    def acc(i):
        a = doc["accessors"][i]
        view = doc["bufferViews"][a["bufferView"]]
        kind = {5126: np.float32, 5125: np.uint32, 5123: np.uint16}[a["componentType"]]
        cols = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[a["type"]]
        start = view.get("byteOffset", 0) + a.get("byteOffset", 0)
        return np.frombuffer(blob, kind, a["count"] * cols, start).reshape(a["count"], cols)

    return [(acc(p["attributes"]["POSITION"]), acc(p["attributes"]["NORMAL"]), acc(p["attributes"]["TEXCOORD_0"]),
             acc(p["indices"]).reshape(-1, 3)) for m in doc["meshes"] for p in m["primitives"]]


def save(path, parts):
    blob, views, accessors, prims = bytearray(), [], [], []

    def add(data, component, kind, target):
        while len(blob) % 4:
            blob.append(0)
        views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": data.nbytes, "target": target})
        blob.extend(data.tobytes())
        entry = {"bufferView": len(views) - 1, "componentType": component, "count": len(data), "type": kind}
        if kind == "VEC3":
            entry["min"], entry["max"] = data.min(0).tolist(), data.max(0).tolist()
        accessors.append(entry)
        return len(accessors) - 1

    for pos, nrm, uv, tri in parts:
        prims.append({"attributes": {"POSITION": add(pos.astype(np.float32), 5126, "VEC3", 34962),
                                     "NORMAL": add(nrm.astype(np.float32), 5126, "VEC3", 34962),
                                     "TEXCOORD_0": add(uv.astype(np.float32), 5126, "VEC2", 34962)},
                      "indices": add(tri.astype(np.uint32).reshape(-1, 1), 5125, "SCALAR", 34963)})
    doc = {"asset": {"version": "2.0", "generator": "OSDS lab/tree_crowns.py"}, "scene": 0, "scenes": [{"nodes": [0]}],
           "nodes": [{"mesh": 0}], "meshes": [{"primitives": prims}], "buffers": [{"byteLength": len(blob)}],
           "bufferViews": views, "accessors": accessors}
    text = json.dumps(doc, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    blob += b"\0" * (-len(blob) % 4)
    path.write_bytes(struct.pack("<III", 0x46546C67, 2, 28 + len(text) + len(blob))
                     + struct.pack("<II", len(text), 0x4E4F534A) + text
                     + struct.pack("<II", len(blob), 0x004E4942) + bytes(blob))


def kmeans(points, k, rng):
    centres = points[rng.choice(len(points), k, replace=False)]
    for _ in range(12):
        near = np.argmin(((points[:, None] - centres[None]) ** 2 * (1.0, STRETCH ** 2, 1.0)).sum(-1), 1)
        centres = np.array([points[near == i].mean(0) if (near == i).any() else centres[i] for i in range(k)])
    return centres


def clumps(species, variant):
    """The crown's leaf clumps: centre and radius (mesh units, y up). Variant 1 drops and moves some."""
    rng = np.random.default_rng(100 + (species == "pine") * 10 + variant)
    spray = load(ART / f"wood-{species}-0.glb")[1]
    points = spray[0][spray[3]].mean(1)
    centres = kmeans(points, 64 if species == "leaf" else 70, rng).astype(float)
    mid = np.array([0.0, centres[:, 1].mean(), 0.0])
    out = centres - mid
    centres = mid + out * (1.22, 1.04, 1.22)  # the sprays' outline lies inside the old crown's
    centres += rng.normal(0, 0.018, centres.shape)
    if variant == 1:  # a second shape: a gap on one side and a few limbs that reach out
        side = np.array([np.cos(2.1), np.sin(2.1)])
        keep = ~((centres[:, [0, 2]] @ side > 0.16) & (rng.random(len(centres)) < 0.75))
        centres = centres[keep]
        reach = rng.choice(len(centres), 8, replace=False)
        centres[reach] = mid + (centres[reach] - mid) * (1.22, 1.0, 1.22)
    centres[:, 0] = np.clip(centres[:, 0], -0.5, 0.5)
    centres[:, 2] = np.clip(centres[:, 2], -0.5, 0.5)
    centres[:, 1] = np.clip(centres[:, 1], 0.2, 0.95)
    radius = (0.105 if species == "leaf" else 0.095) * rng.uniform(0.75, 1.25, len(centres))
    return centres, radius, mid


def cards(species, variant, per_clump, size, spread):
    """Leaf cards round every clump: each a folded square (4 triangles), squashed by the game's stretch."""
    centres, radius, mid = clumps(species, variant)
    rng = np.random.default_rng(7 + variant)
    pos, nrm, uv, tri = [], [], [], []
    squash = np.array([1.0, 1.0 / STRETCH, 1.0])
    for c, r in zip(centres, radius):
        outward = (c - mid) * (1.0, 1.0 / STRETCH, 1.0)
        outward /= max(np.linalg.norm(outward), 1e-6)
        for _ in range(per_clump):
            d = rng.normal(0, 1, 3)
            d /= np.linalg.norm(d)
            at = c + d * r * spread * rng.uniform(0.35, 1.0) * np.array([1.0, 0.75 / STRETCH * 1.3, 1.0])
            # The card's face: up and out, so layers of leaves lie as on a branch; conifers lie flatter.
            up = 1.6 if species == "pine" else 0.7
            face = outward * 0.8 + np.array([0.0, up, 0.0]) + rng.normal(0, 0.65, 3)
            face /= np.linalg.norm(face)
            a = np.cross(face, rng.normal(0, 1, 3))
            a /= np.linalg.norm(a)
            b = np.cross(face, a)
            h = size * rng.uniform(0.75, 1.2) / 2
            if np.dot(face, outward) < 0:
                face = -face
            corners = [at + (a * sx + b * sy) * h * squash for sx, sy in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
            corners.append(at + face * h * 0.45 * squash)  # the fold: no card is seen as a straight edge
            u0, v0 = 0.5 * rng.integers(2), 0.5 * rng.integers(2)
            tex = [(0, 0), (1, 0), (1, 1), (0, 1), (0.5, 0.5)]
            base = len(pos)
            for p, (u, v) in zip(corners, tex):
                pos.append(p)
                # Lit as part of its clump and of the crown, not as a flat card.
                n = (p - c) * (1.0, STRETCH, 1.0)
                n = n / max(np.linalg.norm(n), 1e-6) * 0.45 + outward * 0.25 + face * 0.6 + np.array([0.0, 0.2, 0.0])
                nrm.append(n / np.linalg.norm(n))
                uv.append((u0 + 0.004 + u * 0.492, v0 + 0.004 + v * 0.492))
            tri += [(base + i, base + (i + 1) % 4, base + 4) for i in range(4)]
    return np.array(pos), np.array(nrm), np.array(uv), np.array(tri)


# Cards a clump, card edge (mesh units) and how far they stand from the clump's middle, by level.
LEVELS = [(14, 0.17, 1.0), (6, 0.24, 0.8), (2, 0.34, 0.5)]


# The far wood is tubes of two rings of five points. Its trunk is 0.018 of the crown's width in radius at the foot, the
# near level's 0.026: this much thicker.
WOOD_RING, WOOD_THICKER = 5, 1.4


def thicker(wood, by=WOOD_THICKER):
    """The same tubes round the same axes, each ring's points moved out from its middle."""
    pos, nrm, uv, tri = wood
    rings = pos.reshape(-1, WOOD_RING, 3)
    middle = rings.mean(1, keepdims=True)
    return (middle + (rings - middle) * (by, 1.0, by)).reshape(-1, 3), nrm, uv, tri


def quarters(leaves, seed=11):
    """Every folded card as four, on the same surface: each has a whole picture of the 2 x 2 atlas, at half the size."""
    pos, nrm, uv, _ = leaves
    rng = np.random.default_rng(seed)
    out_pos, out_nrm, out_uv, out_tri = [], [], [], []
    for p, n in zip(pos.reshape(-1, 5, 3), nrm.reshape(-1, 5, 3)):  # four corners and the fold's top (cards)
        for i in range(4):
            j, h = (i + 1) % 4, (i + 3) % 4
            base = len(out_pos)
            out_pos += [p[i], (p[i] + p[j]) / 2, p[4], (p[i] + p[h]) / 2]
            for q in (n[i], n[i] + n[j], n[4], n[i] + n[h]):
                out_nrm.append(q / np.linalg.norm(q))
            u0, v0, turn = 0.5 * rng.integers(2), 0.5 * rng.integers(2), rng.integers(4)
            square = [(0, 0), (1, 0), (1, 1), (0, 1)]
            for k in range(4):
                u, v = square[(k + turn) % 4]
                out_uv.append((u0 + 0.004 + u * 0.492, v0 + 0.004 + v * 0.492))
            out_tri += [(base, base + 1, base + 2), (base, base + 2, base + 3)]
    return np.array(out_pos), np.array(out_nrm), np.array(out_uv), np.array(out_tri)


def bare(variant):
    """The broadleaf without leaves: (wood, twigs). Worked out as tall as the game draws it, then squashed."""
    tall = np.array([1.0, STRETCH, 1.0])
    ends, _, _ = clumps("leaf", variant)
    ends = ends * tall
    rng = np.random.default_rng(40 + variant)
    wood, twigs = ([], [], []), ([], [], [], [])

    def tube(points, radii, sides):
        """One bent tube, without lids."""
        base = len(wood[0])
        for k, (at, r) in enumerate(zip(points, radii)):
            along = points[min(k + 1, len(points) - 1)] - points[max(k - 1, 0)]
            along = along / max(np.linalg.norm(along), 1e-6)
            a = np.cross(along, (1.0, 0.0, 0.0) if abs(along[0]) < 0.8 else (0.0, 0.0, 1.0))
            a /= np.linalg.norm(a)
            b = np.cross(along, a)
            for s in range(sides):
                n = a * np.cos(2 * np.pi * s / sides) + b * np.sin(2 * np.pi * s / sides)
                wood[0].append(at + n * r)
                wood[1].append(n)
        for k in range(len(points) - 1):
            for s in range(sides):
                p, q = base + k * sides + s, base + k * sides + (s + 1) % sides
                wood[2].extend([(p, q, q + sides), (p, q + sides, p + sides)])

    def fan(root, way, size):
        """A quarter of the round twig picture, its middle at the root: twigs that grow out of the branch's end."""
        way = way / np.linalg.norm(way)
        side = np.cross(way, rng.normal(0, 1, 3))
        side /= np.linalg.norm(side)
        base = len(twigs[0])
        u, v = 0.25 + 0.5 * rng.integers(2), 0.25 + 0.5 * rng.integers(2)
        du, dv = 0.2 * rng.choice((-1, 1)), 0.2 * rng.choice((-1, 1))
        mid = np.array([0.0, 0.58 * STRETCH, 0.0])
        for x, y in ((0, 0), (1, 0), (1, 1), (0, 1)):
            at = root + (way * (x + y) + side * (x - y)) * size * 0.7071
            n = (at - mid) / max(np.linalg.norm(at - mid), 1e-6) + np.array([0.0, 0.2, 0.0])
            twigs[0].append(at)
            twigs[1].append(n / np.linalg.norm(n))
            twigs[2].append((u + du * x, v + dv * y))
        twigs[3].extend([(base, base + 1, base + 2), (base, base + 2, base + 3)])

    top = np.array([0.0, 0.86 * STRETCH, 0.0])
    foot = 0.018 * WOOD_THICKER
    trunk = [np.zeros(3), np.array([0.004, 0.3 * STRETCH, 0.0]), np.array([-0.008, 0.6 * STRETCH, 0.006]), top]
    tube(trunk, [foot, 0.8 * foot, 0.45 * foot, 0.1 * foot], 6)
    heads = kmeans(ends, 11, rng)
    near = np.argmin(((ends[:, None] - heads[None]) ** 2).sum(-1), 1)
    for h, head in enumerate(heads):
        mine = ends[near == h]
        if not len(mine):
            continue
        # A limb leaves the trunk well under its clumps and bends up to them.
        reach = np.hypot(head[0], head[2])
        low = np.clip(head[1] - 0.9 * reach - 0.08, 0.2 * STRETCH, 0.8 * STRETCH)
        start = np.array([0.0, low, 0.0])
        fork = start + (head - start) * 0.62 + np.array([0.0, -0.02, 0.0])
        thick = foot * (0.55 - 0.3 * low / top[1])
        tube([start, start + (fork - start) * 0.5 + np.array([head[0], 0.0, head[2]]) * 0.06, fork], [thick, 0.8 * thick, 0.6 * thick], 4)
        for end in mine:
            tube([fork, end], [0.45 * thick, 0.12 * thick], 3)
            way = end - fork
            way = way / max(np.linalg.norm(way), 1e-6)
            for along in (0.45, 0.75, 1.0, 1.0):
                turn = rng.normal(0, 0.55 if along == 1.0 else 0.8, 3)
                fan(fork + (end - fork) * along, way + turn + np.array([0.0, 0.35, 0.0]), rng.uniform(0.13, 0.19))
    flat = 1.0 / tall

    def squashed(points, normals):
        n = np.array(normals) * tall
        return np.array(points) * flat, n / np.linalg.norm(n, axis=1, keepdims=True)

    p, n = squashed(wood[0], wood[1])
    q, m = squashed(twigs[0], twigs[1])
    return [(p, n, np.zeros((len(p), 2)), np.array(wood[2])), (q, m, np.array(twigs[2]), np.array(twigs[3]))]


def one(name):
    """crown-*-one.glb from crown-*-2.glb, and the broadleaf's crown-*-bare.glb."""
    wood, leaves = load(ART / f"{name}-2.glb")
    made = {"one": [thicker(wood), quarters(leaves) if "leaf" in name else leaves]}
    if "leaf" in name:
        made["bare"] = bare(int(name.endswith("-b")))
    for kind, parts in made.items():
        save(ART / f"{name}-{kind}.glb", parts)
        print(f"{name}-{kind}: {sum(len(p[3]) for p in parts)} triangles")


def main():
    args = argparse.ArgumentParser()
    args.add_argument("--one", action="store_true")
    args.add_argument("--preview")
    opts = args.parse_args()
    if opts.one:
        for name in ("crown-leaf", "crown-leaf-b", "crown-pine", "crown-pine-b"):
            one(name)
        if opts.preview:
            preview(Path(opts.preview))
        return
    for species in ("leaf", "pine"):
        wood = {level: load(ART / f"crown-{species}-{level}.glb")[0] for level in (1, 2)}
        for variant, tag in enumerate(("", "-b")):
            for level, (n, size, spread) in enumerate(LEVELS):
                leaves = cards(species, variant, n, size, spread)
                parts = [leaves] if level == 0 else [wood[level], leaves]
                save(ART / f"crown-{species}{tag}-{level}.glb", parts)
                print(f"crown-{species}{tag}-{level}: {len(leaves[3])} triangles, "
                      f"box {leaves[0].min(0).round(2)} to {leaves[0].max(0).round(2)}")
            one(f"crown-{species}{tag}")
    if opts.preview:
        preview(Path(opts.preview))


def preview(out):
    """A side view of each crown, textured and lit from the upper left, at the game's stretch."""
    from PIL import Image
    W, H = 360, int(360 * STRETCH)
    sheet = Image.new("RGB", (W * 4, H * 2), (170, 195, 230))
    sun = np.array([-0.5, 0.75, 0.45])
    sun /= np.linalg.norm(sun)
    for row, species in enumerate(("leaf", "pine")):
        tex = np.asarray(Image.open(ART / f"cluster-{species}.png").resize((512, 512), Image.Resampling.BOX), np.float32) / 255
        for col, name in enumerate((f"crown-{species}-0", f"crown-{species}-b-0", f"crown-{species}-1", f"crown-{species}-2")):
            img = np.zeros((H, W, 3), np.float32) + np.array([170, 195, 230]) / 255
            depth = np.full((H, W), -1e9, np.float32)
            parts = load(ART / f"{name}.glb")
            if name.endswith("-0"):
                parts = load(ART / f"wood-{species}-0.glb")[:1] + parts
            for k, (p, n, uv, t) in enumerate(parts):
                wood = k < len(parts) - 1
                sx = (p[:, 0] / 1.3 + 0.5) * W
                sy = (1.0 - p[:, 1]) * (H - 20) + 10
                for tr in t:
                    x, y = sx[tr], sy[tr]
                    x0, x1 = max(int(x.min()), 0), min(int(x.max()) + 1, W - 1)
                    y0, y1 = max(int(y.min()), 0), min(int(y.max()) + 1, H - 1)
                    det = (y[1] - y[2]) * (x[0] - x[2]) + (x[2] - x[1]) * (y[0] - y[2])
                    if x1 < x0 or y1 < y0 or abs(det) < 1e-6:
                        continue
                    gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
                    a = ((y[1] - y[2]) * (gx - x[2]) + (x[2] - x[1]) * (gy - y[2])) / det
                    b = ((y[2] - y[0]) * (gx - x[2]) + (x[0] - x[2]) * (gy - y[2])) / det
                    w = np.stack([a, b, 1 - a - b], -1)
                    z = (w @ p[tr, 2]).astype(np.float32)
                    ok = (w >= 0).all(-1) & (z > depth[y0:y1 + 1, x0:x1 + 1])
                    if wood:
                        colour = np.broadcast_to(np.array([0.22, 0.18, 0.15]), ok.shape + (3,))
                    else:
                        st = w @ uv[tr]
                        texel = tex[np.clip((st[..., 1] * 512).astype(int), 0, 511), np.clip((st[..., 0] * 512).astype(int), 0, 511)]
                        ok &= texel[..., 3] > 0.3
                        normal = w @ n[tr]
                        normal /= np.linalg.norm(normal, axis=-1, keepdims=True)
                        colour = texel[..., :3] * (0.5 + 1.3 * np.clip(normal @ sun, 0, 1))[..., None]
                    img[y0:y1 + 1, x0:x1 + 1][ok] = colour[ok]
                    depth[y0:y1 + 1, x0:x1 + 1][ok] = z[ok]
            sheet.paste(Image.fromarray((np.clip(img, 0, 1) * 255).astype(np.uint8)), (col * W, row * H))
    sheet.save(out)


if __name__ == "__main__":
    main()

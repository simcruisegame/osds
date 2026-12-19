"""The newer stock car's body: our generic stock car (SpeedX06's "Custom Gen 4 Stock Car", CC BY 4.0) reshaped to the
published size of the current US stock car class. No maker's nose, lamps, badge or livery is copied.

    python lab/cars/nextgen_stock.py            # writes data/art/traffic/nextgenstock-1154e18c/

Sizes: 193.4 in long, 78.6 in wide, 50.4 in high, 110 in wheelbase, 18 x 12 in wheels (Wikipedia, "Next Gen (NASCAR)").
Tyre outside diameter 0.71 m, splitter, spoiler and diffuser sizes: estimates.
Only positions change (and normals with them); the mesh, its UVs and its materials stay, so the liveries still fit.
"""
import json
import os
import shutil
import struct

import numpy as np

SRC = 'data/art/traffic/stockcar-1154e18c/'
OUT = 'data/art/traffic/nextgenstock-1154e18c/'
AXLE_F, AXLE_R = 1.395, -1.399      # the source's axles (z, metres)
TRACK_OLD, HALF_OLD = 0.7685, 0.915
HALF_NEW, LENGTH_NEW, HEIGHT_NEW = 0.998, 4.912, 1.280
TYRE_R, RIM_R, TYRE_W = 0.355, 0.2286 + 0.012, 0.365


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def body_warp(p):
    """Wider and squarer, a lower and further-back cabin, a short rear deck, a blunter nose."""
    x, y, z = p[:, 0] + 0.014, p[:, 1].copy(), p[:, 2].copy()
    side = np.abs(x) / HALF_OLD
    # Width: the whole body to 1.996 m; the cabin (above the belt line) keeps more of its own width.
    belt = smooth(0.85, 1.1, y)
    wide = HALF_NEW / HALF_OLD
    nx = x * (wide * (1 - belt) + (1 + 0.35 * (wide - 1)) * belt)
    # Wheel arches stand out: hips over both axles.
    hip = np.exp(-((z - AXLE_F) / 0.45) ** 2) + np.exp(-((z - AXLE_R) / 0.5) ** 2)
    nx += np.sign(x) * 0.028 * hip * smooth(0.7, 1.0, side) * smooth(0.25, 0.5, y) * (1 - belt)
    # Height: the roof to 1.28 m, what is under the belt line stays.
    top = 1.31
    ny = np.where(y > 0.85, 0.85 + (y - 0.85) * (HEIGHT_NEW - 0.85) / (top - 0.85), y)
    # The deck is higher at the tail and the nose lower at the front edge.
    ny += 0.035 * smooth(-1.7, -2.45, z) * smooth(0.6, 0.9, y) * (1 - smooth(1.0, 1.1, y))
    ny -= 0.03 * smooth(1.9, 2.4, z) * smooth(0.5, 0.75, y)
    # Overhangs: a shorter tail, the published length over all.
    nose, tail = 2.41, -2.57
    front = LENGTH_NEW * 0.5 + 0.0
    rear = -(LENGTH_NEW - front)
    nz = z.copy()
    f, r = z > AXLE_F, z < AXLE_R
    nz[f] = AXLE_F + (z[f] - AXLE_F) * (front - AXLE_F) / (nose - AXLE_F)
    nz[r] = AXLE_R + (z[r] - AXLE_R) * (rear - AXLE_R) / (tail - AXLE_R)
    # The rear bumper reaches down to the diffuser (the source's tail ends 0.43 m up).
    low = smooth(0.75, 0.43, y) * smooth(-1.75, -1.95, z)
    ny -= 0.17 * low
    # The cabin sits a little further back: only above the belt.
    nz -= 0.05 * belt
    return np.stack([nx, ny, nz], 1)


def wheel_warp(p, centre, is_tyre, sx):
    """An 18 in wheel: the rim grows to the new bead, the sidewall gets shorter, the tread wider."""
    q = p - centre
    r = np.hypot(q[:, 1], q[:, 2])
    r0, r1 = (0.264, 0.35) if is_tyre else (0.0, 0.275)
    if is_tyre:
        nr = RIM_R + (np.clip(r, r0, None) - r0) * (TYRE_R - RIM_R) / (r1 - r0)
        nr = np.where(r < r0, r * RIM_R / r0, nr)
    else:
        nr = r * RIM_R / r1
    k = np.where(r > 1e-6, nr / np.maximum(r, 1e-6), 1.0)
    out = np.empty_like(q)
    half = 0.145
    out[:, 0] = q[:, 0] * (0.5 * TYRE_W / half)
    out[:, 1], out[:, 2] = q[:, 1] * k, q[:, 2] * k
    new = np.array([sx * (HALF_NEW - 0.02 - 0.5 * TYRE_W), TYRE_R, centre[2]])
    return out + new


def normals(p, f, old):
    """Area-weighted normals over welded positions, only where they differ little from the old (hard edges stay split)."""
    key = np.round(p, 5)
    _, inv = np.unique(key, axis=0, return_inverse=True)
    inv = inv.ravel()
    fn = np.cross(p[f[:, 1]] - p[f[:, 0]], p[f[:, 2]] - p[f[:, 0]])
    acc = np.zeros((len(p), 3))
    for c in range(3):
        np.add.at(acc, f[:, c], fn)
    n = np.linalg.norm(acc, axis=1, keepdims=True)
    out = np.where(n > 1e-12, acc / np.maximum(n, 1e-12), old)
    flip = np.einsum('ij,ij->i', out, old) < 0
    out[flip] *= -1
    return out


def main():
    g = json.load(open(SRC + 'scene.gltf', encoding='utf-8'))
    raw = bytearray(open(SRC + 'scene.bin', 'rb').read())
    acc, views = g['accessors'], g['bufferViews']

    def span(i):
        a, v = acc[i], views[acc[i]['bufferView']]
        n = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}[a['type']]
        t = {5126: np.float32, 5123: np.uint16, 5125: np.uint32, 5121: np.uint8}[a['componentType']]
        off, stride = v.get('byteOffset', 0) + a.get('byteOffset', 0), v.get('byteStride', 0)
        return a, n, t, off, stride or n * np.dtype(t).itemsize

    def read(i):
        a, n, t, off, stride = span(i)
        rows = np.lib.stride_tricks.as_strided(np.frombuffer(raw, np.uint8, offset=off), (a['count'], stride)) if stride != n * np.dtype(t).itemsize else None
        if rows is None:
            return np.frombuffer(raw, t, a['count'] * n, off).reshape(-1, n).copy()
        return rows[:, :n * np.dtype(t).itemsize].copy().view(t).reshape(-1, n)

    def write(i, data):
        a, n, t, off, stride = span(i)
        b = data.astype(t).tobytes()
        size = n * np.dtype(t).itemsize
        for k in range(a['count']):
            raw[off + k * stride:off + k * stride + size] = b[k * size:(k + 1) * size]
        if 'min' in a:
            a['min'], a['max'] = [float(v) for v in data.min(0)], [float(v) for v in data.max(0)]

    done = set()
    still = {'steering_2', 'steering_wheel_hi', 'cab_belts', 'cab_panel', 'seat', 'shifter', 'net', 'net_grips'}
    for node in g['nodes']:
        if 'mesh' not in node or node.get('name') in still:
            continue
        name = node['name']
        for pr in g['meshes'][node['mesh']]['primitives']:
            i = pr['attributes']['POSITION']
            if i in done:
                continue
            done.add(i)
            p = read(i).astype(np.float64)
            if name.startswith('wheel_'):
                front, left = name[6] == 'f', name[7] == 'l'
                c = np.array([0.7523 if left else -0.7803, 0.3488 if front else 0.3708, AXLE_F if front else AXLE_R])
                tyre = 'tire' in g['materials'][pr['material']]['name']
                q = wheel_warp(p, c, tyre, 1 if left else -1)
            else:
                q = body_warp(p)
            write(i, q)
            if 'NORMAL' in pr['attributes']:
                f = read(pr['indices']).reshape(-1, 3).astype(np.int64)
                j = pr['attributes']['NORMAL']
                write(j, normals(q, f, read(j).astype(np.float64)))

    # New parts in plain dark composite: splitter, side skirts, rear diffuser with its strakes.
    boxes = [((s * 0.965 - 0.02, 0.075, -0.98), (s * 0.965 + 0.02, 0.19, 0.98)) for s in (-1, 1)]
    verts, tris = [], []

    def hexa(c):
        base = len(verts)
        for face in ((0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)):
            k = len(verts)
            q = [np.array(c[v], float) for v in face]
            n = np.cross(q[1] - q[0], q[2] - q[0])
            n /= max(np.linalg.norm(n), 1e-9)
            mid = np.mean(c, axis=0)
            if np.dot(n, q[0] - mid) < 0:
                q, n = q[::-1], -n
            verts.extend([(*v, *n) for v in q])
            tris.extend([(k, k + 1, k + 2), (k, k + 2, k + 3)])
        return base
    # The splitter follows the nose (half-widths and the nose's edge, measured on the source and stretched), 5 cm ahead of it.
    edge = [(0.0, 2.41), (0.2, 2.41), (0.4, 2.36), (0.6, 2.32), (0.7, 2.27), (0.8, 2.15), (0.9, 2.01)]
    edge = [(x * HALF_NEW / HALF_OLD, AXLE_F + (z - AXLE_F) * (LENGTH_NEW / 2 - AXLE_F) / (2.41 - AXLE_F) + 0.05) for x, z in edge]
    edge = [(-x, z) for x, z in edge[:0:-1]] + edge
    for (xa, z0), (xb, z1) in zip(edge, edge[1:]):
        hexa([(x, y, z) for x, zz in ((xa, z0), (xb, z1)) for y in (0.075, 0.095) for z in (1.95, zz)])
    for lo, hi in boxes:
        hexa([(x, y, z) for x in (lo[0], hi[0]) for y in (lo[1], hi[1]) for z in (lo[2], hi[2])])
    # The diffuser: a ramp from the rear axle up to the bumper, five strakes under it.
    za, zb, ya, yb = -1.80, -2.43, 0.12, 0.27
    hexa([(x, y + (0.015 if t else 0), z) for x in (-0.80, 0.80) for t in (0, 1) for y, z in ((ya, za), (yb, zb))])
    for x in np.linspace(-0.78, 0.78, 7):
        hexa([(x + dx, y, z) for dx in (-0.006, 0.006) for y, z in ((0.08, za), (0.10, zb), (ya, za), (yb, zb))])

    v = np.array(verts, np.float32)
    idx = np.array(tris, np.uint32)
    while len(raw) % 4:
        raw.append(0)
    o1 = len(raw)
    raw += v[:, :3].tobytes()
    o2 = len(raw)
    raw += v[:, 3:].tobytes()
    o3 = len(raw)
    raw += np.zeros((len(v), 2), np.float32).tobytes()
    o4 = len(raw)
    raw += idx.tobytes()
    b0 = len(views)
    views += [{'buffer': 0, 'byteOffset': o1, 'byteLength': o2 - o1}, {'buffer': 0, 'byteOffset': o2, 'byteLength': o3 - o2},
              {'buffer': 0, 'byteOffset': o3, 'byteLength': o4 - o3}, {'buffer': 0, 'byteOffset': o4, 'byteLength': len(raw) - o4}]
    a0 = len(acc)
    acc += [{'bufferView': b0, 'componentType': 5126, 'count': len(v), 'type': 'VEC3', 'min': v[:, :3].min(0).tolist(), 'max': v[:, :3].max(0).tolist()},
            {'bufferView': b0 + 1, 'componentType': 5126, 'count': len(v), 'type': 'VEC3'},
            {'bufferView': b0 + 2, 'componentType': 5126, 'count': len(v), 'type': 'VEC2'},
            {'bufferView': b0 + 3, 'componentType': 5125, 'count': idx.size, 'type': 'SCALAR'}]
    mat = next(i for i, m in enumerate(g['materials']) if m['name'] == 'cab_panel')
    g['materials'].append({**json.loads(json.dumps(g['materials'][mat])), 'name': 'ng_aero'})
    g['meshes'].append({'name': 'aero', 'primitives': [{'attributes': {'POSITION': a0, 'NORMAL': a0 + 1, 'TEXCOORD_0': a0 + 2}, 'indices': a0 + 3, 'material': len(g['materials']) - 1}]})
    g['nodes'].append({'name': 'aero', 'mesh': len(g['meshes']) - 1})
    g['scenes'][g.get('scene', 0)]['nodes'].append(len(g['nodes']) - 1)
    g['buffers'][0]['byteLength'] = len(raw)

    if os.path.isdir(OUT):
        shutil.rmtree(OUT)
    shutil.copytree(SRC, OUT)
    open(OUT + 'scene.bin', 'wb').write(raw)
    json.dump(g, open(OUT + 'scene.gltf', 'w', encoding='utf-8'))
    with open(OUT + 'license.txt', 'a', encoding='utf-8') as f:
        f.write('\nChanged again for OSDS (2026-12-19, lab/cars/nextgen_stock.py): reshaped to the size of the current US stock car class, '
                '18 in wheels, splitter, side skirts and rear diffuser added.\n')


if __name__ == '__main__':
    main()

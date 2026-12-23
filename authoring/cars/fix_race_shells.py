"""4.4: two faults of the race cars' models that showed on film, mended in place in scene.gltf / scene.bin.
Needs only numpy. Safe to run again: a mended model says so in asset.extras.osds_shells and is left alone.

1. stockcar, nextgenstock: the grey lining (body_inside) lies 2 to 3 mm under the paint, in places over it. From far off
   the depth buffer and the simplified far mesh cannot part the two, and the lining came through the paint as thin broken
   lines along the nose. It goes 10 mm further in (the GT car's lies 12 mm in).
2. gt1, prototype: the roll cage was drawn wider than the cabin, so its windshield legs and roof tubes stood in the open
   air as loose silver tubes. The GT car's go inside the canopy; the prototype's canopy is too narrow for a cage beside
   the driver, so only the bar under the dash stays, cut to the cabin's width.
"""
import json
import os

import numpy as np

SRC = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'data', 'art', 'traffic'))
TYPES = {5126: '<f4', 5123: '<u2', 5125: '<u4', 5121: 'u1'}
WIDTH = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}


class Model:
    def __init__(self, folder):
        self.path = os.path.join(SRC, folder)
        with open(os.path.join(self.path, 'scene.gltf'), encoding='utf-8') as f:
            self.text = f.read()
        self.j = json.loads(self.text)
        with open(os.path.join(self.path, 'scene.bin'), 'rb') as f:
            self.b = bytearray(f.read())

    def view(self, index):
        """The accessor's numbers, writable in place."""
        a = self.j['accessors'][index]
        v = self.j['bufferViews'][a['bufferView']]
        t = np.dtype(TYPES[a['componentType']])
        n = WIDTH[a['type']]
        assert v.get('byteStride', t.itemsize * n) == t.itemsize * n
        return np.frombuffer(self.b, t, n * a['count'], v.get('byteOffset', 0) + a.get('byteOffset', 0)).reshape(-1, n)

    def prims(self, node, material=None):
        for n in self.j['nodes']:
            if n.get('name') == node:
                for p in self.j['meshes'][n['mesh']]['primitives']:
                    if material is None or self.j['materials'][p['material']]['name'] == material:
                        yield p

    def bounds(self, index):
        a, v = self.j['accessors'][index], self.view(index)
        a['min'], a['max'] = [float(x) for x in v.min(0)], [float(x) for x in v.max(0)]

    def done(self):
        return 'osds_shells' in self.j['asset'].get('extras', {})

    def save(self, what):
        self.j['asset'].setdefault('extras', {})['osds_shells'] = what
        with open(os.path.join(self.path, 'scene.bin'), 'wb') as f:
            f.write(self.b)
        # Blender's own layout (tabs), or one line, as the file was.
        indent = '\t' if '\n' in self.text.strip() else None
        tail = '\n' if self.text.endswith('\n') else ''
        with open(os.path.join(self.path, 'scene.gltf'), 'w', encoding='utf-8') as f:
            f.write(json.dumps(self.j, ensure_ascii=False, indent=indent, separators=(',', ':')) + tail)


def sink_lining(folder, by_m):
    m = Model(folder)
    if m.done():
        return
    body = np.concatenate([m.view(p['attributes']['POSITION'])[m.view(p['indices']).reshape(-1, 3)] for p in m.prims('body')]).astype(float)
    p = next(m.prims('body_inside', 'sc_metal2'))
    pos, tri = m.view(p['attributes']['POSITION']), m.view(p['indices']).reshape(-1, 3)
    # One direction per place, so the shell's faces stay joined where the file splits their vertices.
    _, place = np.unique(np.round(pos, 5), axis=0, return_inverse=True)
    place = place.reshape(-1)
    area = np.cross(pos[tri[:, 1]] - pos[tri[:, 0]], pos[tri[:, 2]] - pos[tri[:, 0]]).astype(float)
    way = np.zeros((place.max() + 1, 3))
    for k in range(3):
        np.add.at(way, place[tri[:, k]], area)
    way /= np.linalg.norm(way, axis=1)[:, None] + 1e-12
    # Which side of the lining is the paint on: asked at the middle of its faces.
    votes = 0.0
    centre, normal = pos[tri].mean(1), area / (np.linalg.norm(area, axis=1)[:, None] + 1e-12)
    for c, n in list(zip(centre, normal))[::7]:
        a, b = cast(body, c, n), cast(body, c, -n)
        votes += np.sign((9 if b is None else b) - (9 if a is None else a))
    inward = -np.sign(votes)
    pos += (way * inward * by_m)[place].astype(np.float32)
    m.bounds(p['attributes']['POSITION'])
    m.save('lining %.0f mm further in' % (1000 * by_m))
    print(folder, 'lining moved', 'against' if inward < 0 else 'along', 'its normals, votes', votes)


def cast(tri, o, d):
    a, e1, e2 = tri[:, 0], tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0]
    h = np.cross(d, e2)
    det = (e1 * h).sum(1)
    f = np.divide(1.0, det, out=np.zeros_like(det), where=np.abs(det) > 1e-14)
    s = o - a
    u = f * (s * h).sum(1)
    q = np.cross(s, e1)
    v, t = f * (q @ d), f * (e2 * q).sum(1)
    hit = (f != 0) & (u >= 0) & (v >= 0) & (u + v <= 1) & (t > 0)
    return t[hit].min() if hit.any() else None


def gl(p):
    """Unreal metres (x ahead, y right, z up) as race_cabins.py writes them, to the file's (x left, y up, z ahead)."""
    return np.array([-p[1], p[2], p[0]], float)


def frame(a, b):
    z = (b - a) / np.linalg.norm(b - a)
    x = np.cross(z, [0.0, 1.0, 0.0])
    x /= np.linalg.norm(x)
    return np.stack([x, np.cross(z, x), z])


def move_tubes(folder, moves, drop, what):
    """moves: ((old a, old b), (new a, new b)) per tube; drop: tubes (a, b) that go."""
    m = Model(folder)
    if m.done():
        return
    p = next(m.prims('cab_cage'))
    pos, nrm, idx = m.view(p['attributes']['POSITION']), m.view(p['attributes']['NORMAL']), m.view(p['indices'])
    old = [(gl(a), gl(b)) for (a, b), _ in moves] + [(gl(a), gl(b)) for a, b in drop]
    # Whose tube is each vertex: it lies one radius (22 mm) off that tube's line, at one of its ends.
    miss = []
    for a, b in old:
        d = (b - a) / np.linalg.norm(b - a)
        t = (pos - a) @ d
        end = np.minimum(np.abs(t), np.abs(t - np.linalg.norm(b - a)))
        off = np.linalg.norm(pos - a - t[:, None] * d, axis=1)
        miss.append(end + np.minimum(np.abs(off - 0.022), np.abs(off)))
    tube = np.argmin(miss, axis=0)
    assert np.min(miss, axis=0).max() < 0.002, folder
    for k, (_, (a, b)) in enumerate(moves):
        a0, b0 = old[k]
        a1, b1 = gl(a), gl(b)
        F0, F1 = frame(a0, b0), frame(a1, b1)
        who = tube == k
        local = (pos[who] - a0) @ F0.T
        local[:, 2] *= np.linalg.norm(b1 - a1) / np.linalg.norm(b0 - a0)
        pos[who] = local @ F1 + a1
        nrm[who] = (nrm[who] @ F0.T) @ F1
    if drop:
        tri = idx.reshape(-1, 3)
        keep = tri[tube[tri[:, 0]] < len(moves)].copy()
        tri[:len(keep)] = keep
        tri[len(keep):] = keep[0]
        m.j['accessors'][p['indices']]['count'] = int(keep.size)
        # The dropped tubes' vertices stay in the file: laid on a kept one, so the part's size is right.
        gone = tube >= len(moves)
        pos[gone] = pos[~gone][0]
    m.bounds(p['attributes']['POSITION'])
    m.save(what)
    print(folder, what)


if __name__ == '__main__':
    for car in ('stockcar-1154e18c', 'nextgenstock-1154e18c'):
        sink_lining(car, 0.010)
    legs = []
    for s in (-1, 1):
        legs.append((((1.12, s * 0.6, 0.55), (0.78, s * 0.47, 0.945)), ((1.06, s * 0.46, 0.60), (0.78, s * 0.36, 0.865))))
        legs.append((((0.78, s * 0.47, 0.945), (0.1, s * 0.43, 0.97)), ((0.78, s * 0.36, 0.865), (0.1, s * 0.36, 0.915))))
        legs.append((((0.95, s * 0.62, 0.55), (0.1, s * 0.62, 0.34)), ((0.95, s * 0.62, 0.55), (0.1, s * 0.62, 0.34))))
    legs.append((((1.12, -0.55, 0.585), (1.12, 0.55, 0.585)), ((1.06, -0.46, 0.585), (1.06, 0.46, 0.585))))
    move_tubes('gt1-9231bfaf', legs, [], 'cage inside the canopy')
    gone = [((0.7, -0.47, 1.0), (0.7, 0.47, 1.0))]
    for s in (-1, 1):
        gone += [((0.93, s * 0.5, 0.64), (0.7, s * 0.47, 1.0)), ((0.7, s * 0.47, 1.0), (-0.15, s * 0.44, 1.08))]
    move_tubes('prototype-8f711f4d', [(((0.9, -0.5, 0.66), (0.9, 0.5, 0.66)), ((0.9, -0.26, 0.60), (0.9, 0.26, 0.60)))], gone, 'only the dash bar of the cage')

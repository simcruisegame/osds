"""Pictures of the one-pose models with Bend (World/OsdsBeingBrain.h) moving their legs and heads, without Unreal.

look.py <being_test.exe> <folder with props and people> <out.png> [view angle, rad]
Grey, lit from one side: this shows shape and tearing, not colour. Rows: model (the woman goes sideways). Columns: standing, eight moments of a walk, head turned.
"""
import json, math, os, struct, subprocess, sys, tempfile
import numpy as np
from PIL import Image, ImageDraw

TYPES = {5126: "f4", 5125: "u4", 5123: "u2", 5121: "u1"}
SIZES = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}


def load(path):
    b = open(path, "rb").read()
    n = struct.unpack("<I", b[12:16])[0]
    j, data = json.loads(b[20:20 + n]), b[28 + n:]

    def read(i):
        a = j["accessors"][i]
        v = j["bufferViews"][a["bufferView"]]
        d, k = np.dtype(TYPES[a["componentType"]]), SIZES[a["type"]]
        start, stride = v.get("byteOffset", 0) + a.get("byteOffset", 0), v.get("byteStride", 0) or k * d.itemsize
        return np.array([np.frombuffer(data, d, k, start + q * stride) for q in range(a["count"])])

    points, faces, at = [], [], 0
    for m in j["meshes"]:
        for p in m["primitives"]:
            v = read(p["attributes"]["POSITION"])
            points.append(v)
            faces.append(read(p["indices"]).reshape(-1, 3).astype(int) + at)
            at += len(v)
    v = np.vstack(points).astype(float)
    return np.column_stack([v[:, 0], v[:, 2], v[:, 1]]), np.vstack(faces)  # x forward, y side, z up


def bend(exe, kind, v, phase, stride, move, head):
    with tempfile.TemporaryDirectory() as d:
        a, b = os.path.join(d, "a"), os.path.join(d, "b")
        v.astype("f8").tofile(a)
        subprocess.run([exe, "bend", kind, str(phase), str(stride), str(move), str(head), a, b, str(v[:, 2].max())], check=True)
        return np.fromfile(b, "f8").reshape(-1, 3)


def draw(v, f, size, height, yaw=0.6):
    s = 2
    c, si = math.cos(yaw), math.sin(yaw)
    right, depth = v[:, 0] * c - v[:, 1] * si, v[:, 0] * si + v[:, 1] * c
    k = size * s * 0.8 / height
    xy = np.column_stack([size * s / 2 + right * k, size * s * 0.92 - (v[:, 2] - 0.12 * depth) * k])
    im = Image.new("RGB", (size * s, size * s), (196, 200, 190))
    d = ImageDraw.Draw(im)
    t = v[f]
    n = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
    n /= np.linalg.norm(n, axis=1, keepdims=True) + 1e-12
    light = 60 + 170 * np.abs(n @ np.array([0.45, 0.45, 0.77]))
    for i in np.argsort(-depth[f].mean(1)):
        g = int(light[i])
        d.polygon([tuple(p) for p in xy[f[i]]], fill=(g, g, g))
    return im.resize((size, size), Image.LANCZOS)


exe, ready, out = sys.argv[1:4]
yaw = float(sys.argv[4]) if len(sys.argv) > 4 else 0.6
rows = [("cow", "props/cow_black.glb", 2.2, 0.0), ("shepherd", "props/dog_shepherd.glb", 1.4, 0.0), ("beagle", "props/dog_beagle.glb", 0.8, 0.0),
        ("person", "people/man_04/man_04_stand_lod1.glb", 2.1, 0.0), ("person", "people/woman_05/woman_05_stand_lod1.glb", 2.1, 1.5708)]
size, columns = 230, 10
sheet = Image.new("RGB", (size * columns, size * len(rows)))
for y, (kind, path, height, move) in enumerate(rows):
    v, f = load(os.path.join(ready, path))
    for x in range(columns):
        w = v if x == 0 else bend(exe, kind, v, 0, 0, 0, 0.8 if kind != "person" else 1.1) if x == 9 else bend(exe, kind, v, (x - 1) * math.pi / 4, 1.0, move, 0)
        sheet.paste(draw(w, f, size, height, yaw), (x * size, y * size))
sheet.save(out)

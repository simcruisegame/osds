"""Packs the Rocketbox people into the form AOsdsPeople reads (data/art/people/<name>.person and <name>.jpg).

Run: python scripts/people/pack.py <folder with manifest.json and one folder a person>
Needs numpy and OpenCV (OpenCV because Pillow reads a 16-bit colour PNG as 8 bits).

The .person file, little endian: "OPP1"; seconds of the cheer, clap and walk loop; walking speed m/s; height m (floats); then twice
(the near level and the far one): vertices, indices, rows (uint32); positions, normals (3 floats each), UV (2 floats); indices (uint16);
the loops' positions (4 half floats a vertex, cm) and normals (BGRA8), a row a moment: 32 of cheer, 32 of clap, 32 of walk, 1 standing.
glTF (x, y, z) in metres becomes Unreal (x, z, y) in centimetres.
"""
import json
import pathlib
import shutil
import struct
import sys

import cv2
import numpy as np

LEAVE_OUT = {"man_20"}  # soot on his face: a worker, not somebody on a shopping street
LOOPS = ("cheer", "clap", "walk")


def read_glb(path):
    data = path.read_bytes()
    size = struct.unpack("<I", data[12:16])[0]
    doc = json.loads(data[20:20 + size])
    blob = data[28 + size:]

    def accessor(index):
        a = doc["accessors"][index]
        view = doc["bufferViews"][a["bufferView"]]
        kind = {5126: "<f4", 5123: "<u2", 5125: "<u4"}[a["componentType"]]
        width = {"SCALAR": 1, "VEC2": 2, "VEC3": 3}[a["type"]]
        assert view.get("byteStride", width * np.dtype(kind).itemsize) == width * np.dtype(kind).itemsize
        start = view.get("byteOffset", 0) + a.get("byteOffset", 0)
        return np.frombuffer(blob, kind, a["count"] * width, start).reshape(-1, width)

    part = doc["meshes"][0]["primitives"]
    assert len(part) == 1
    attributes = part[0]["attributes"]
    out = [accessor(attributes[k]) for k in ("POSITION", "NORMAL", "TEXCOORD_0", "TEXCOORD_1")]
    return out + [accessor(part[0]["indices"]).reshape(-1)]


def swap(v):
    return v[..., [0, 2, 1]]


def image(path):
    data = cv2.imdecode(np.fromfile(path, np.uint8), cv2.IMREAD_UNCHANGED)
    return data[..., 2::-1]  # OpenCV gives BGR


def main():
    source = pathlib.Path(sys.argv[1])
    target = pathlib.Path(__file__).resolve().parents[2] / "data/art/people"
    target.mkdir(parents=True, exist_ok=True)
    for person in json.loads((source / "manifest.json").read_text(encoding="utf-8"))["people"]:
        name = person["name"]
        if name in LEAVE_OUT:
            continue
        folder = source / name
        loops = person["loops"]
        out = [b"OPP1", struct.pack("<5f", *(loops[k]["seconds"] for k in LOOPS), loops["walk"]["walk_speed_mps"], person["height_m"])]
        for level in (1, 2):
            pos, nrm, uv, column, index = read_glb(folder / f"{name}_stand_lod{level}.glb")
            count = len(pos)
            assert np.abs(column[:, 0] * count - np.arange(count) - 0.5).max() < 0.1
            stand = swap(pos) * 100.0
            rows_p, rows_n = [], []
            for k in LOOPS:
                p = image(folder / f"{name}_{k}_lod{level}_pos.png")
                n = image(folder / f"{name}_{k}_lod{level}_nrm.png")
                assert p.dtype == np.uint16 and p.shape == (32, count, 3) and n.shape == (32, count, 3)
                low, high = np.array([-1, -0.05, -1]), np.array([1, 2.45, 1])
                rows_p.append(swap(low + p / 65535.0 * (high - low)) * 100.0)
                rows_n.append(swap(n / 255.0 * 2.0 - 1.0))
            rows_p = np.concatenate(rows_p + [stand[None]])
            rows_n = np.concatenate(rows_n + [swap(nrm)[None]])
            # The same person in every row: a mix-up of the columns would tear the triangles apart.
            tri = index.reshape(-1, 3)
            edge = lambda q: np.linalg.norm(q[tri[:, 0]] - q[tri[:, 1]], axis=1)
            worst = max(np.percentile(np.abs(edge(r) - edge(stand)), 95) for r in rows_p)
            assert worst < 6.0, (name, level, worst)
            half = np.zeros((*rows_p.shape[:2], 4), "<f2")
            half[..., :3] = rows_p
            bgra = np.full((*rows_n.shape[:2], 4), 255, "u1")
            bgra[..., :3] = np.clip(np.round((rows_n[..., ::-1] * 0.5 + 0.5) * 255), 0, 255)
            out += [struct.pack("<3I", count, len(index), len(rows_p)), stand.astype("<f4").tobytes(), swap(nrm).astype("<f4").tobytes(),
                    uv.astype("<f4").tobytes(), index.astype("<u2").tobytes(), half.tobytes(), bgra.tobytes()]
            print(name, level, count, len(tri), "reach cm", np.abs(rows_p - stand).max().round(), "edges", worst.round(1),
                  "outward", (np.einsum("ij,ij->i", np.cross(stand[tri[:, 2]] - stand[tri[:, 0]], stand[tri[:, 1]] - stand[tri[:, 0]]), swap(nrm)[tri[:, 0]]) > 0).mean().round(2),
                  "lowest", rows_p[..., 2].min().round(1))
        (target / f"{name}.person").write_bytes(b"".join(out))
        shutil.copyfile(folder / f"{name}_base_512.jpg", target / f"{name}.jpg")


if __name__ == "__main__":
    main()

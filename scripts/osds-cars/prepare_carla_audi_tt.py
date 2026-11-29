"""Assemble the OSDS Audi exterior preview from the audited CARLA parked export.

Usage: python scripts/osds-cars/prepare_carla_audi_tt.py <AudiTT-CARLA>
The input folder contains material-slots.json and Export/ (the GLB and source
TGAs). Unreal's geometry-only export coalesces blank materials, so restore
slot identity by section order for the audited export.
"""

import argparse
import hashlib
import json
from pathlib import Path
import struct

from PIL import Image


PARKED_SHA256 = "1c2dc9a730430746e982b2051b63c4c8e78200b86885f5f1a3173cad81f8b712"
ROOT = Path(__file__).resolve().parents[2]
DETAIL_SLOT = "Vh_Car_AudiTT_AudiMat"
CAP_BOX = (181, 189, 219, 206)
BADGE_BOXES = (
    ((1.95, 0.63, -0.131), (1.98, 0.725, 0.151)),
    ((-2.026, 0.82, -0.106), (-1.982, 0.887, 0.114)),
)
TEXTURES = (
    ("CoverWheels_d", "Vh_Car_AudiTT_CoverWheelMat", "baseColorTexture", None),
    ("CoverWheels_n", "Vh_Car_AudiTT_CoverWheelMat", "normalTexture", (128, 128, 255)),
    ("LightsBack_d", "Vh_Car_AudiTT_LightsMat", "baseColorTexture", None),
)


def remove_badge_triangles(model, binary, primitive):
    position = model["accessors"][primitive["attributes"]["POSITION"]]
    view = model["bufferViews"][position["bufferView"]]
    start = view["byteOffset"]
    points = list(struct.iter_unpack("<3f", binary[start:start + view["byteLength"]]))
    indices = model["accessors"][primitive["indices"]]
    view = model["bufferViews"][indices["bufferView"]]
    start = view["byteOffset"]
    end = start + view["byteLength"]
    kept = bytearray()
    removed = [0] * len(BADGE_BOXES)
    for triangle in struct.iter_unpack("<3H", binary[start:end]):
        for badge, (lo, hi) in enumerate(BADGE_BOXES):
            if all(all(low <= value <= high for low, value, high in zip(lo, points[i], hi))
                   for i in triangle):
                removed[badge] += 1
                break
        else:
            kept.extend(struct.pack("<3H", *triangle))
    if removed != [1140, 1140]:
        raise ValueError(f"Unexpected Audi front/rear badge triangle counts: {removed}")
    binary[start:end] = kept + bytes(end - start - len(kept))
    view["byteLength"] = len(kept)
    indices["count"] = len(kept) // 2


def assemble(source, output):
    packed = (source / "Export/SM_AudiTT_Parked.glb").read_bytes()
    if hashlib.sha256(packed).hexdigest() != PARKED_SHA256:
        raise ValueError("The parked GLB differs from the audited CARLA 639d6eff export")
    _, _, _, json_length, _ = struct.unpack_from("<4sIII4s", packed)
    model = json.loads(packed[20:20 + json_length])
    binary = bytearray(packed[28 + json_length:])
    inventory = json.loads((source / "material-slots.json").read_text(encoding="utf-8"))
    slots = [entry["slot"] for entry in inventory["Parked/SM_AudiTT_Parked"]]
    primitives = model["meshes"][0]["primitives"]
    if len(slots) != len(primitives) or len(set(slots)) != len(slots):
        raise ValueError("Expected one distinct CARLA material slot per parked mesh section")
    model["materials"] = [{"name": name, "pbrMetallicRoughness": {}} for name in slots]
    for index, primitive in enumerate(primitives):
        primitive["material"] = index
    remove_badge_triangles(model, binary, primitives[slots.index(DETAIL_SLOT)])
    model["images"] = []
    model["textures"] = []
    output.mkdir(parents=True, exist_ok=True)
    for name, slot, field, paint in TEXTURES:
        file = f"T_AudiTT_{name}"
        with Image.open(source / "Export/Textures" / f"{file}.tga") as original:
            image = original.convert("RGB")
        if name == "CoverWheels_d":
            # Rebuild the shading behind the rings from the cap immediately above and below.
            left, top, right, bottom = CAP_BOX
            rows = Image.new("RGB", (right - left, 2))
            rows.paste(image.crop((left, top - 1, right, top)), (0, 0))
            rows.paste(image.crop((left, bottom, right, bottom + 1)), (0, 1))
            patch = rows.resize((right - left, bottom - top + 2), Image.Resampling.BILINEAR)
            image.paste(patch.crop((0, 1, right - left, bottom - top + 1)), CAP_BOX)
        elif paint is not None:
            image.paste(paint, CAP_BOX)
        uri = f"{file}.png"
        image.save(output / uri)
        index = len(model["images"])
        model["images"].append({"uri": uri})
        model["textures"].append({"source": index})
        material = model["materials"][slots.index(slot)]
        target = material if field == "normalTexture" else material["pbrMetallicRoughness"]
        target[field] = {"index": index}

    spot = model["materials"][slots.index("Vh_Car_AudiTT_SpotLightFrontMat")]
    spot["pbrMetallicRoughness"] = {"baseColorFactor": [0.36, 0.37, 0.39, 1],
                                    "metallicFactor": 0.65, "roughnessFactor": 0.3}
    model["buffers"][0]["uri"] = "scene.bin"
    (output / "scene.bin").write_bytes(binary)
    (output / "scene.gltf").write_text(json.dumps(model, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    args = parser.parse_args()
    assemble(args.source, ROOT / "data/art/traffic/auditt-carla")

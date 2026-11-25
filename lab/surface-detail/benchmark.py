"""One-tile CPU surface-detail spike. Run from the repository or pass absolute output paths."""
import argparse
import hashlib
import io
import json
import math
import os
import platform
from pathlib import Path
import statistics
import struct
import subprocess
import sys
import tempfile
import time

# Pillow rasterization is serial. Leave up to two threads to NumPy's native backend.
for variable in ("OPENBLAS_NUM_THREADS", "OMP_NUM_THREADS", "MKL_NUM_THREADS", "BLIS_NUM_THREADS"):
    os.environ[variable] = "2"

import numpy as np
from PIL import Image, ImageDraw, __version__ as pillow_version

LAB = Path(__file__).resolve().parent
ROOT = LAB.parents[1]
TILE = (18180, 27907)
MONTH = 11
SIZE = 512
PREFIX = "surface-plan-18180-27907"
RESOLVER = ROOT / "lab/surface-graph/resolve.py"
TILE_FILE = ROOT / "data/tiles/18180_27907.json"
AERIAL = ROOT / "data/tiles/aerial/unbaked/a-4545-6976.jpg"
ASSETS = {1: "Grass004", 2: "Asphalt012", 3: "Concrete034", 4: "Grass004"}
CLASSES = ["off", "ground", "road", "concrete_proxy", "verge"]
MAGIC = b"OSDS-SD-LAB-1"
HEADER = struct.Struct(f"<{len(MAGIC)}s32s32s")
SOURCES = [
    Path(__file__).resolve(), RESOLVER, TILE_FILE, AERIAL,
    ROOT / "data/knowledge/place-graph.json",
    RESOLVER.with_name("surface-rules.json"),
    *(LAB / f"exemplars/{asset}.png" for asset in sorted(set(ASSETS.values()))),
]


def input_key():
    hashes = {p.relative_to(ROOT).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
              for p in SOURCES}
    identity = [TILE, MONTH, SIZE, np.__version__, pillow_version, hashes]
    return hashlib.sha256(json.dumps(identity, sort_keys=True).encode()).digest(), hashes


def read_cache(path, key):
    try:
        data = path.read_bytes()
        magic, input_digest, digest = HEADER.unpack_from(data)
        payload = data[HEADER.size:]
        if magic != MAGIC or input_digest != key or hashlib.sha256(payload).digest() != digest:
            return None
        with Image.open(io.BytesIO(payload), formats=["PNG"]) as image:
            if image.size == (SIZE, SIZE) and image.mode == "RGB":
                return np.asarray(image).copy()
    except (FileNotFoundError, OSError, struct.error):
        pass
    return None


def write_cache(path, key, pixels):
    payload = io.BytesIO()
    Image.fromarray(pixels).save(payload, format="PNG")
    data = payload.getvalue()
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as stream:
        staged = Path(stream.name)
        stream.write(HEADER.pack(MAGIC, key, hashlib.sha256(data).digest()) + data)
    try:
        staged.replace(path)
    finally:
        staged.unlink(missing_ok=True)


def points(row):
    return [(u * SIZE, v * SIZE) for u, v in row]


def burn_polygon(mask, rings):
    if not rings or len(rings[0]) < 3:
        return
    polygon = Image.new("1", (SIZE, SIZE))
    draw = ImageDraw.Draw(polygon)
    draw.polygon(points(rings[0]), fill=1)
    for hole in rings[1:]:
        if len(hole) >= 3:
            draw.polygon(points(hole), fill=0)
    mask |= np.asarray(polygon)


def line_mask(geometry, width_m, metres_per_pixel):
    line = Image.new("1", (SIZE, SIZE))
    width_px = max(1, round(width_m / metres_per_pixel))
    ImageDraw.Draw(line).line(points(geometry), fill=1, width=width_px)
    return np.asarray(line)


def aerial_crop():
    with Image.open(AERIAL) as photo:
        width, height = photo.size
        x, y = TILE[0] % 4, TILE[1] % 4
        crop = photo.crop((x * width // 4, y * height // 4,
                           (x + 1) * width // 4, (y + 1) * height // 4))
        return np.asarray(crop.convert("RGB").resize((SIZE, SIZE), Image.Resampling.BILINEAR))


def build():
    with tempfile.TemporaryDirectory(prefix="osds-surface-plan-") as temp:
        subprocess.run(
            [sys.executable, str(RESOLVER), *map(str, TILE), "--month", str(MONTH),
             "--geometry", "--out", temp],
            check=True, stdout=subprocess.DEVNULL,
        )
        plan = json.loads((Path(temp) / f"{PREFIX}.json").read_bytes())
    if plan["photo"] != AERIAL.relative_to(ROOT).as_posix():
        raise ValueError("Place resolver selected an unexpected Aerial image")

    tile = json.loads(TILE_FILE.read_bytes())
    latitude = math.radians(plan["lonlat"][1])
    metres_per_pixel = 40_075_016.686 * math.cos(latitude) / 65536 / SIZE
    classes = np.zeros((SIZE, SIZE), dtype=np.uint8)
    confidence = np.zeros_like(classes)
    near_road = np.zeros_like(classes, dtype=bool)
    excluded = np.zeros_like(near_road)
    for category, _, rings in tile["land"]:
        if category == "water":
            burn_polygon(excluded, rings)
    for building in tile["buildings"]:
        burn_polygon(excluded, building[0])

    for feature in plan["features"]:
        if feature["kind"] == "land" and feature["surface"].startswith("surface:turf_"):
            mask = np.zeros_like(excluded)
            burn_polygon(mask, feature["geom"])
            classes[mask] = 1
            confidence[mask] = round(255 * feature["confidence"])

    # Constrain pedestrian concrete to mapped paths. The fixture has no concrete road tags.
    for kind, width, geometry in tile["pedestrian"]:
        if kind in ("footway", "pedestrian"):
            mask = line_mask(geometry, width, metres_per_pixel)
            classes[mask] = 3
            confidence[mask] = 128

    for feature in plan["features"]:
        if feature["kind"] != "road":
            continue
        surface = feature["surface"]
        if not surface.startswith(("surface:asphalt_", "surface:concrete_", "surface:chip_seal")):
            continue
        mask = line_mask(feature["geom"], feature["width"], metres_per_pixel)
        near_road |= line_mask(feature["geom"], feature["width"] + 12, metres_per_pixel)
        classes[mask] = 3 if surface.startswith("surface:concrete_") else 2
        confidence[mask] = round(255 * feature["confidence"])
    classes[(classes == 1) & near_road] = 4
    classes[excluded] = 0
    confidence[excluded] = 0

    photo = aerial_crop()
    luminance = photo.mean(axis=2)
    rng = np.random.default_rng(np.random.SeedSequence([*TILE, MONTH]))
    residual = np.full_like(classes, 128)
    for class_id, asset in ASSETS.items():
        mask = classes == class_id
        if not mask.any():
            continue
        with Image.open(LAB / f"exemplars/{asset}.png") as image:
            seed = np.asarray(image.convert("L"), dtype=np.float32)
        seed = np.clip((seed - seed.mean()) / max(1, seed.std()), -2, 2)
        offset = rng.integers(128, size=2)
        field = np.tile(np.roll(seed, offset, axis=(0, 1)), (SIZE // 128, SIZE // 128))
        # Aerial changes the detail strength. The effect stays small in shadow or glare.
        exposure = np.clip(1 - abs(luminance[mask] - np.median(luminance[mask])) / 128, 0.25, 1)
        delta = field[mask] * 12 * exposure * (confidence[mask] / 255)
        residual[mask] = 128 + np.rint(delta).astype(np.int16)

    return np.dstack((classes, residual, confidence)), photo, excluded, plan


def summarize_samples(samples):
    return {"median_ms": round(statistics.median(samples), 3),
            "min_ms": round(min(samples), 3), "max_ms": round(max(samples), 3),
            "samples_ms": [round(value, 3) for value in samples]}


def preview(out, pixels, photo):
    classes, residual, _ = pixels.transpose(2, 0, 1)
    palette = np.array([(0, 0, 0), (40, 155, 72), (205, 104, 40),
                        (205, 205, 215), (196, 222, 71)], dtype=np.uint8)
    ratio = 1 + (residual.astype(np.float32) - 128) / 128
    composite = np.clip(np.rint(photo * ratio[..., None]), 0, 255).astype(np.uint8)
    sheet = Image.new("RGB", (SIZE * 3, SIZE + 24), "#202020")
    draw = ImageDraw.Draw(sheet)
    for index, (label, panel) in enumerate(zip(
        ("Off / Aerial", "Candidate / Aerial + detail", "Mask / ground, road, concrete proxy, verge"),
        (photo, composite, palette[classes]),
    )):
        draw.text((index * SIZE + 8, 6), label, fill="white")
        sheet.paste(Image.fromarray(panel), (index * SIZE, 24))
    sheet.save(out / "comparison.png")
    return np.any(composite != photo, axis=2)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--reuse-only", action="store_true", help="validate an existing entry without building")
    args = parser.parse_args()
    cache = args.out / "surface-detail.bin"
    if args.reuse_only:
        start = time.perf_counter()
        key, _ = input_key()
        pixels = read_cache(cache, key)
        elapsed = (time.perf_counter() - start) * 1000
        if pixels is None:
            parser.exit(1, "No valid surface-detail entry\n")
        print(f"Cache hit: {cache.stat().st_size} bytes, {elapsed:.3f} ms")
        return
    args.out.mkdir(parents=True, exist_ok=True)
    cold, warm = [], []

    with tempfile.TemporaryDirectory(dir=args.out, prefix="benchmark-") as scratch:
        scratch = Path(scratch)
        for index in range(5):
            cold_path = scratch / f"miss-{index}.bin"
            start = time.perf_counter()
            key, hashes = input_key()
            if read_cache(cold_path, key) is not None:
                raise RuntimeError("expected a cache miss")
            pixels, photo, excluded, plan = build()
            write_cache(cold_path, key, pixels)
            cold.append((time.perf_counter() - start) * 1000)
            if index == 0:
                first = cold_path.read_bytes()
            elif cold_path.read_bytes() != first:
                raise RuntimeError("independent rebuild was not byte-identical")
        write_cache(cache, key, pixels)

        for _ in range(31):
            start = time.perf_counter()
            current_key, _ = input_key()
            restored = read_cache(cache, current_key)
            warm.append((time.perf_counter() - start) * 1000)
            if not np.array_equal(restored, pixels):
                raise RuntimeError("cache hit was not pixel-identical")

        corrupt = scratch / "corrupt.bin"
        corrupt.write_bytes(first[:-1] + bytes([first[-1] ^ 1]))
        if read_cache(corrupt, key) is not None or read_cache(cache, bytes(32)) is not None:
            raise RuntimeError("corrupt or stale entry produced a hit")

    changed = preview(args.out, pixels, photo)
    classes = pixels[..., 0]
    if np.any(pixels[excluded] != (0, 128, 0)) or np.any(changed & (classes == 0)):
        raise RuntimeError("detail leaked outside the classified area")
    class_counts = {label: int(np.count_nonzero(classes == i)) for i, label in enumerate(CLASSES)}
    if not all(class_counts.values()):
        raise RuntimeError("fixture did not exercise all classes")
    report = {
        "tile_zxy": [16, *TILE], "center_lonlat": plan["lonlat"], "month": MONTH,
        "runtime": {"platform": platform.platform(), "python": platform.python_version(),
                    "numpy": np.__version__, "pillow": pillow_version, "native_thread_limit": 2},
        "cold_local_build_and_write": summarize_samples(cold),
        "warm_validated_read_and_decode": summarize_samples(warm),
        "cache_bytes": cache.stat().st_size,
        "cache_sha256": hashlib.sha256(cache.read_bytes()).hexdigest(),
        "generator_input_sha256": key.hex(), "source_sha256": hashes,
        "place_facts": plan["base_facts"], "place_feature_count": len(plan["features"]),
        "pixel_counts": class_counts, "masked_water_or_building_pixels": int(excluded.sum()),
        "changed_photo_pixels": int(changed.sum()),
        "checks": ["5 byte-identical builds", "31 pixel-identical hits", "stale input key miss",
                   "corrupt payload miss", "water, buildings and unclassified pixels unchanged"],
    }
    (args.out / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()

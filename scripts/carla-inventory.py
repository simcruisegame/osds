#!/usr/bin/env python3
"""Every asset in the fetched CARLA art (Content/Carla), listed by type and folder.

Reads the package files only (no editor): the asset type comes from the name prefix CARLA uses
(SM_ static mesh, MI_ material instance, T_ texture, BP_ blueprint, DI_/Decal decal, ...).
With --meta it joins the numbers the off-screen render pass measured for each mesh
(scripts/carla-prop-sheets/render.py meta.json: triangles, levels of detail, Nanite, size in m,
materials, textures, collision).

Writes:
  data/carla/inventory.json   one row per asset: path, type, folder, bytes, and for meshes the
                              measured numbers; the knowledge map (data/knowledge/assets/carla.json)
                              says which of them the game uses and why the others are left out.
  --job FILE                  the render job for scripts/carla-prop-sheets.ps1 -KindsFile: every
                              static mesh (not LOD parts), grouped by folder.

Usage:
  python scripts/carla-inventory.py --job C:/aiwork/carla-all-job.json
  python scripts/carla-inventory.py --meta D:/osds-youtube/work/4.3/carla/raw/meta.json
"""
from __future__ import annotations

import argparse
import json
import os
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CONTENT = ROOT / "Content" / "Carla"

PREFIX = [
    (r"^(SM|Sm|SMF)_", "static_mesh"),
    (r"^SK_", "skeletal_mesh"),
    (r"^(MI|MIC|NewMaterialInstanceConstant)", "material_instance"),
    (r"^(M|DM)_", "material"),
    (r"^MF_", "material_function"),
    (r"^(DI|Decal)_?", "decal"),
    (r"^(T|t|FT)_", "texture"),
    (r"^BP_", "blueprint"),
    (r"^(MPC|WeatherMaterialParameters)", "parameter_collection"),
    (r"^(DA|DT)_", "data"),
    (r"^(NS|P)_", "particles"),
]


def asset_type(name: str, folder: str) -> str:
    if name.startswith("Town12_") or "Town12" in folder and name.startswith("SM_Town12"):
        return "static_mesh"
    for pat, kind in PREFIX:
        if re.match(pat, name):
            return kind
    if "TextureAtlas" in folder or "Signs" in folder and name.islower():
        return "texture"
    return "other"


def group_of(folder: str) -> str:
    """Render-sheet group: the first two folder levels under Static (or Blueprints)."""
    parts = folder.split("/")
    if parts and parts[0] == "Static":
        parts = parts[1:]
    return "__".join(parts[:2]) or "root"


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--content", default=str(CONTENT))
    ap.add_argument("--job")
    ap.add_argument("--meta", help="render meta.json to join")
    ap.add_argument("--out", default=str(ROOT / "data" / "carla" / "inventory.json"))
    a = ap.parse_args()
    content = Path(a.content)
    meta = {}
    if a.meta and os.path.exists(a.meta):
        for group in json.load(open(a.meta, encoding="utf-8")).values():
            for m in group.values():
                if m.get("path", "").startswith("/Game/"):
                    meta[m["path"]] = m
    rows, job = [], {}
    for dirpath, _, files in os.walk(content, followlinks=True):
        rel_dir = os.path.relpath(dirpath, content).replace(os.sep, "/")
        rel_dir = "" if rel_dir == "." else rel_dir
        for f in sorted(files):
            if not f.endswith(".uasset"):
                continue
            name = f[:-7]
            kind = asset_type(name, rel_dir)
            obj = f"/Game/Carla/{rel_dir}/{name}.{name}" if rel_dir else f"/Game/Carla/{name}.{name}"
            size = sum(os.path.getsize(os.path.join(dirpath, name + ext)) for ext in (".uasset", ".uexp", ".ubulk")
                       if os.path.exists(os.path.join(dirpath, name + ext)))
            row = {"path": obj, "type": kind, "folder": rel_dir, "bytes": size}
            lod_part = kind == "static_mesh" and re.search(r"_?LOD\d*$|_Lod\d*$", name, re.I) is not None
            if lod_part:
                row["part"] = "lod"
            town_tile = kind == "static_mesh" and "Town12" in name
            if town_tile:
                row["part"] = "town_tile"
            m = meta.get(obj)
            if m:
                for k in ("tris", "lods", "lod_tris", "nanite", "size_m", "materials", "max_texture", "missing_materials", "collision"):
                    if k in m:
                        row[k] = m[k]
                row["textures"] = sorted(m.get("textures", {}))
            rows.append(row)
            if kind == "static_mesh" and not lod_part and not town_tile:
                job.setdefault(group_of(rel_dir), []).append({"name": name, "path": obj})
    counts = {}
    for r in rows:
        counts[r["type"]] = counts.get(r["type"], 0) + 1
    out = {"about": "Every asset in Content/Carla (CARLA simulator content, CC BY 4.0, CARLA Team). Made by scripts/carla-inventory.py; "
                    "mesh numbers from the off-screen render pass (scripts/carla-prop-sheets.ps1). What the game uses: data/knowledge/assets/carla.json.",
           "count": len(rows), "by_type": dict(sorted(counts.items())), "measured_meshes": sum(1 for r in rows if "tris" in r), "assets": rows}
    os.makedirs(os.path.dirname(a.out), exist_ok=True)
    with open(a.out, "w", encoding="utf-8") as fh:
        fh.write("{\n")
        head = {k: v for k, v in out.items() if k != "assets"}
        for k, v in head.items():
            fh.write(f" {json.dumps(k)}: {json.dumps(v)},\n")
        fh.write(' "assets": [\n')
        fh.write(",\n".join("  " + json.dumps(r, separators=(",", ":")) for r in rows))
        fh.write("\n ]\n}\n")
    print(f"{len(rows)} assets {counts}; {out['measured_meshes']} meshes measured -> {a.out}")
    if a.job:
        with open(a.job, "w", encoding="utf-8") as fh:
            json.dump({"about": "all CARLA static meshes by folder (scripts/carla-inventory.py)", "kinds": job}, fh, indent=1)
        print(f"job: {sum(len(v) for v in job.values())} meshes in {len(job)} groups -> {a.job}")


if __name__ == "__main__":
    main()

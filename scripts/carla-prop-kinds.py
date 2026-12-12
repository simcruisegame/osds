#!/usr/bin/env python3
"""Sort the CARLA meshes OSDS fetched but does not use yet into street-prop kinds.

Reads data/carla/candidates.txt (meshes fetched for evaluation), data/carla/skip.json
(paths never shipped) and data/carla/props.json (meshes the game already places).
Writes data/carla/prop-kinds.json. This is a proposal for the street-props work only:
the game does not read the output.

Rules:
- meshes already in props.json are skipped (already used);
- Vegetation, TrafficLight, TrafficSign and StreetLight folders are skipped (other
  pipelines own them), except bollards and freeway lights;
- names that are adverts, logos, banners, filler or calibration pieces are left out,
  and so is anything under a skip.json path;
- the rest is sorted into kinds by name; what no rule matches is "unsorted".

Usage: python scripts/carla-prop-kinds.py [--out data/carla/prop-kinds.json]
"""
from __future__ import annotations

import argparse
import fnmatch
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CARLA_DIR = ROOT / "data" / "carla"

SKIP_FOLDERS = ("Vegetation", "TrafficLight", "TrafficSign", "StreetLight")
KEEP_IN_SKIPPED = re.compile(r"Bollard|FreewayLight", re.I)
LEAVE_OUT = re.compile(
    r"Advert|StreetAD|Billboard|Banner|CarlaCola|HighAdd|UAB|Town12_Tile|calibration|"
    r"LightBox|lightRig|CubeFiller|WallFiller|FoodCart|Glass",
    re.I,
)
# Added after the first run: a brand mark, mesh text, and branded litter that sits in
# Trash/Wastes (skip.json names Trash/SM_Can*, which does not match that folder).
LEAVE_OUT_EXTRA = re.compile(r"Logo|TextMesh|^SM_Can\d|Cigarette", re.I)

# First match wins, so the more specific kinds come first.
KIND_RULES: list[tuple[str, str]] = [
    ("hydrant", r"Hdrant|Hydrant"),
    ("mailbox", r"^SM_MailBox|^SM_POboxWall"),
    ("bus_stop", r"^SM_BusSt"),
    ("utility_box", r"ElectricBox|Intercom|Atm|Parkingmeter|SecCamera|Convex_Mirror"),
    ("bollard", r"Bollard"),
    ("street_light", r"StreetLight|FreewayLight|HighwayLight|Streetlamp|LampPost|Lamp"),
    ("bench", r"Bench"),
    ("bin", r"Trash|Bin\b|Bin_|Bin\d|Garbage|Container|Dumpster|Recycl|Litter_?Bin"),
    ("planter", r"Planter|PlantPot|FlowerPot|TreeBase|Pot\d"),
    ("bike_rack", r"Bike|Bicycle"),
    ("building_part", r"AirConditioner|ACwall|Awning|WallGrate|WaterDrain|Gutter"),
    ("speed_bump", r"SpeedBump"),
    ("cone", r"Cone"),
    ("barrier", r"Barrier|Blocker|Jersey|Barricade"),
    ("construction", r"Construction|Warning|Scaffold|Sheel|Wheelbarrow|Pallet|Brick|Sand|Pipe|Tarp"),
    ("guard_rail", r"GuardRail|Guardrail|Railing"),
    ("fence", r"Fence|Gate"),
    ("wall", r"Wall"),
    ("rock", r"Rock|Stone|Boulder|Cliff"),
    ("yard", r"Barbecue|DogHouse|Gnome|Pergola|PlasticChair|PlasticTable|Swing|Slide|Trampoline|Hammock|Garden|Mower|Pool"),
    ("farm", r"hayBale|HayBale"),
    ("litter", r"Bottle|Can\b|Cup|Paper|Box\d|Cardboard|Trash_|Garbage_|Bag"),
    ("power_line", r"PowerLine|Powerline|Wire|Cable|Transformer"),
    ("fountain", r"Fountain"),
]
KIND_RULES_C = [(k, re.compile(p, re.I)) for k, p in KIND_RULES]


def mesh_name(path: str) -> str:
    return path.rsplit("/", 1)[-1].split(".", 1)[0]


def rel_path(path: str) -> str:
    """'/Game/Carla/Static/X/SM_Y.SM_Y' -> 'Static/X/SM_Y'."""
    p = path.split(".", 1)[0]
    return p[len("/Game/Carla/"):] if p.startswith("/Game/Carla/") else p.lstrip("/")


def skipped_by_json(rel: str, skips: list[str]) -> bool:
    for s in skips:
        if s.endswith("*"):
            if rel.startswith(s[:-1]) or fnmatch.fnmatch(rel, s):
                return True
        elif rel == s or rel.startswith(s + "/"):
            return True
    return False


def kind_of(name: str) -> str:
    for kind, rx in KIND_RULES_C:
        if rx.search(name):
            return kind
    return "unsorted"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", default=str(CARLA_DIR / "prop-kinds.json"))
    args = ap.parse_args()

    candidates = [l.strip() for l in (CARLA_DIR / "candidates.txt").read_text(encoding="utf-8").splitlines() if l.strip()]
    skips = [s["path"] for s in json.loads((CARLA_DIR / "skip.json").read_text(encoding="utf-8"))["skip"]]
    used = {e["path"] for e in json.loads((CARLA_DIR / "props.json").read_text(encoding="utf-8"))["entries"]}

    kinds: dict[str, list[dict]] = {}
    left_out: list[dict] = []
    counts = {"candidates": len(candidates), "already_used": 0, "other_folder": 0}
    for path in sorted(set(candidates)):
        name = mesh_name(path)
        rel = rel_path(path)
        top = rel.split("/")[1] if rel.count("/") >= 1 else ""
        if path in used:
            counts["already_used"] += 1
            continue
        if top in SKIP_FOLDERS and not KEEP_IN_SKIPPED.search(name):
            counts["other_folder"] += 1
            continue
        if skipped_by_json(rel, skips):
            left_out.append({"name": name, "path": path, "why": "skip.json"})
            continue
        if LEAVE_OUT.search(name):
            left_out.append({"name": name, "path": path, "why": "name: " + LEAVE_OUT.search(name).group(0)})
            continue
        if LEAVE_OUT_EXTRA.search(name):
            left_out.append({"name": name, "path": path, "why": "name: " + LEAVE_OUT_EXTRA.search(name).group(0)})
            continue
        kinds.setdefault(kind_of(name), []).append({"name": name, "path": path})

    sorted_count = sum(len(v) for k, v in kinds.items() if k != "unsorted")
    out = {
        "about": "Proposal only: CARLA meshes OSDS fetched but does not place yet, sorted into street-prop kinds by name. "
                 "The game does not read this file. Made by scripts/carla-prop-kinds.py. Licence: CC BY 4.0, CARLA Team.",
        "counts": {
            **counts,
            "sorted": sorted_count,
            "unsorted": len(kinds.get("unsorted", [])),
            "left_out": len(left_out),
            "per_kind": {k: len(v) for k, v in sorted(kinds.items())},
        },
        "kinds": {k: kinds[k] for k in sorted(kinds)},
        "left_out": left_out,
    }
    Path(args.out).write_text(json.dumps(out, indent=1) + "\n", encoding="utf-8")
    print(json.dumps(out["counts"], indent=1))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

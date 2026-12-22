"""Check data/knowledge/transitions.json, the Transitions table (ADR 0008; format: docs/transitions.md). No network.

    python lab/surface-graph/check-transitions.py

Fails on: a number without a source (a tag in "sources", or "(estimate)"), a source tag that is not in
"sources", a zero or negative width (the realism lint: a Transition must have width), a number outside
its physical range, a material id that is not in data/knowledge/materials.json, a spill weight set that
does not sum to 1, and a required setting or field that is missing.
"""
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
TABLE = ROOT / "data" / "knowledge" / "transitions.json"
MATERIALS = ROOT / "data" / "knowledge" / "materials.json"

REQUIRED_SETTINGS = ["city_kerb_gutter", "suburban_edge", "rural_shoulder_ditch", "highway_shoulder",
                     "gravel_road", "driveway", "wall_base"]
GROUND_FIELDS = ["edge_width_m", "edge_drop_m", "kerb_reveal_m", "foreslope_run", "ditch_depth_m",
                 "ditch_bottom_m", "backslope_run", "fill_slope_run", "reach_m"]
# A Transition must have width: these are strictly positive (the realism lint).
POSITIVE = {"edge_width_m", "width_m", "fade_m", "raggedness_m"}
# Allowed range by field (estimate: physical limits, kept generous). A run is horizontal per vertical metre.
RANGES = {
    "edge_width_m": (0.05, 6.0), "edge_drop_m": (0.0, 0.15), "kerb_reveal_m": (0.0, 0.25),
    "foreslope_run": (0.0, 12.0), "ditch_depth_m": (0.0, 2.0), "ditch_bottom_m": (0.0, 15.0),  # a race track's level run-off is its flat bottom
    "backslope_run": (0.0, 12.0), "fill_slope_run": (0.0, 12.0), "reach_m": (0.0, 21.0),
    "width_m": (0.05, 6.0), "raggedness_m": (0.02, 2.0), "fade_m": (0.05, 6.0),
}
SOURCE_TAG = re.compile(r"\[([a-z0-9-]+)")


def number(node, where, sources, errors):
    """Check one {value, source} leaf; returns the value or None."""
    if not isinstance(node, dict) or "value" not in node or "source" not in node:
        errors.append(f"{where}: not a {{value, source}} number")
        return None
    value, source = node["value"], node["source"]
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        errors.append(f"{where}: value is not a number")
        return None
    if not isinstance(source, str) or not source.strip():
        errors.append(f"{where}: empty source")
        return value
    tags = SOURCE_TAG.findall(source)
    if "(estimate)" not in source and not tags and not source.startswith(("none", "no ", "ground meets")):
        errors.append(f"{where}: source '{source}' names no source tag and is not (estimate)")
    for tag in tags:
        if tag not in sources:
            errors.append(f"{where}: source tag [{tag}] is not in sources")
    field = where.rsplit(".", 1)[-1]
    if field in POSITIVE and value <= 0:
        errors.append(f"{where}: zero-width Transition (must be > 0, got {value})")
    if field in RANGES and not (RANGES[field][0] <= value <= RANGES[field][1]):
        errors.append(f"{where}: {value} outside {RANGES[field]}")
    return value


def check(table, material_ids):
    errors = []
    sources = table.get("sources", {})
    rows = table.get("transitions", {})
    for setting in REQUIRED_SETTINGS:
        if setting not in rows:
            errors.append(f"missing setting {setting}")
    for key, row in rows.items():
        at = f"transitions.{key}"
        for field in ("name", "applies_to", "about", "road_material", "ground_materials", "ground", "blend"):
            if field not in row:
                errors.append(f"{at}: missing {field}")
        if "ground" not in row or "blend" not in row:
            continue
        for mid in [row.get("road_material", "")] + list(row.get("ground_materials", [])):
            if mid not in material_ids:
                errors.append(f"{at}: material {mid} is not in materials.json")
        for field in GROUND_FIELDS:
            if field not in row["ground"]:
                errors.append(f"{at}.ground: missing {field}")
        for field, node in row["ground"].items():
            number(node, f"{at}.ground.{field}", sources, errors)
        blend = row["blend"]
        for field in ("width_m", "raggedness_m", "fade_m"):
            if field not in blend:
                errors.append(f"{at}.blend: missing {field}")
            else:
                number(blend[field], f"{at}.blend.{field}", sources, errors)
        spill = blend.get("spill", [])
        if not spill:
            errors.append(f"{at}.blend: no spill")
        total = 0.0
        for n, item in enumerate(spill):
            if item.get("material") not in material_ids:
                errors.append(f"{at}.blend.spill[{n}]: material {item.get('material')} is not in materials.json")
            w = number(item.get("weight"), f"{at}.blend.spill[{n}].weight", sources, errors)
            number(item.get("reach_m"), f"{at}.blend.spill[{n}].reach_m", sources, errors)
            if w is not None:
                total += w
            reach = item.get("reach_m", {}).get("value", 0)
            if reach <= 0:
                errors.append(f"{at}.blend.spill[{n}].reach_m: zero-width spill")
        if spill and abs(total - 1.0) > 1e-6:
            errors.append(f"{at}.blend.spill: weights sum to {total}, not 1")
    return errors


# The one rule where paved pieces meet (docs/transitions.md, Paved joins), with its allowed ranges (estimate).
JOIN_FIELDS = {"max_step_m": (0.005, 0.05), "max_apron_step_m": (0.02, 0.2), "max_rollover_pct": (1.0, 8.0),
               "max_crease_deg": (5.0, 45.0), "yield_under_m": (0.005, 0.05), "apron_round_m": (0.5, 10.0),
               "apron_hold_m": (2.0, 30.0), "venue_clear_m": (0.05, 5.0)}


def check_joins(table, errors):
    joins = table.get("paved_joins")
    if not isinstance(joins, dict):
        errors.append("paved_joins: missing")
        return
    sources = table.get("sources", {})
    for field, (lo, hi) in JOIN_FIELDS.items():
        if field not in joins:
            errors.append(f"paved_joins.{field}: missing")
            continue
        v = number(joins[field], f"paved_joins.{field}", sources, errors)
        if v is not None and not lo <= v <= hi:
            errors.append(f"paved_joins.{field}: {v} outside {lo}..{hi}")


def main():
    table = json.loads(TABLE.read_text(encoding="utf-8"))
    material_ids = set(json.loads(MATERIALS.read_text(encoding="utf-8"))["materials"].keys())
    errors = check(table, material_ids)
    check_joins(table, errors)
    for e in errors:
        print("TRANSITIONS:", e)
    if errors:
        print(f"{len(errors)} problem(s) in {TABLE.name}")
        return 1
    print(f"transitions.json ok: {len(table['transitions'])} Transitions")
    return 0


if __name__ == "__main__":
    sys.exit(main())

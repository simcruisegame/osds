"""Check the Hive vocabulary and channel map (hive mind step 1). No network.

    python lab/surface-graph/check-vocab.py

data/knowledge/vocab.json gives each surface one id (the Material knowledge id) and says how every
other table and C++ enum names it. data/knowledge/channels.json lists every per-cell or per-vertex
channel the world writes, with its one writer. This check fails on:

- a material in materials.json that the vocabulary does not have, or the other way round;
- a surface mapped to a tyre kind, scan class, tile layer or id-view name that the code does not have;
- a code list in vocab.json that no longer matches its C++ enum or JSON file (the code changed);
- a code value that no surface uses and no gap explains, or a gap for a value that is used;
- a surface:* id in a rule file (place graph, transitions, surface rules, composite rules) that is
  neither a surface nor a listed state word;
- a channel with a missing field, an unknown owner or status, or a carrier that two entries claim.

It also prints, without failing, where the tyre's grip today and Material knowledge disagree: the
"two truths" that Hive step 2 removes.
"""
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
VOCAB = ROOT / "data" / "knowledge" / "vocab.json"
CHANNELS = ROOT / "data" / "knowledge" / "channels.json"
MATERIALS = ROOT / "data" / "knowledge" / "materials.json"
RULE_FILES = [
    "data/knowledge/place-graph.json",
    "data/knowledge/transitions.json",
    "lab/surface-graph/surface-rules.json",
    "data/look/composite-rules.json",
    "data/knowledge/brush.json",
]
SURFACE_ID = re.compile(r"surface:[a-z0-9_]+")
CHANNEL_FIELDS = ["carrier", "meaning", "writer", "readers", "owner", "status"]


def enum_values(text, name):
    """Names of a C++ enum or of a namespace's inline constexpr constants, without Count."""
    m = re.search(r"enum\s+class\s+" + re.escape(name) + r"\b[^{]*\{(.*?)\}", text, re.S)
    if m:
        body = re.sub(r"//[^\n]*", "", m.group(1))
        names = [part.split("=")[0].strip() for part in body.split(",")]
        return [n for n in names if n and n != "Count"]
    m = re.search(r"namespace\s+" + re.escape(name) + r"\s*\{(.*?)\n\}", text, re.S)
    if m:
        return re.findall(r"inline\s+constexpr\s+\w+\s+(\w+)\s*=", m.group(1))
    return None


def code_list_values(spec, read):
    """The values a code list names today, read from its file; None when the file or enum is missing."""
    text = read(spec["file"])
    if text is None:
        return None
    if spec["file"].endswith(".json"):
        return list(json.loads(text).get(spec["key"], {}).keys())
    return enum_values(text, spec.get("enum") or spec.get("namespace"))


def check_vocab(vocab, materials, rule_texts, read):
    errors = []
    lists = vocab["code_lists"]
    surfaces = vocab["surfaces"]
    gaps = vocab.get("gaps", {})

    for key, spec in lists.items():
        actual = code_list_values(spec, read)
        if actual is None:
            errors.append(f"code list {key}: cannot read {spec.get('enum') or spec.get('namespace') or spec.get('key')} in {spec['file']}")
        elif actual != spec["values"]:
            errors.append(f"code list {key}: vocab.json has {spec['values']} but {spec['file']} has {actual}")

    names = set(materials.get("materials", {}))
    for sid in sorted(names - set(surfaces)):
        errors.append(f"{sid}: in materials.json but not in vocab.json")
    for sid in sorted(set(surfaces) - names):
        errors.append(f"{sid}: in vocab.json but not in materials.json")

    used = {key: set() for key in lists}
    for sid, s in surfaces.items():
        for field, key in (("tyre", "tyre"), ("layer", "layer"), ("idview", "idview")):
            value = s.get(field)
            if value is None:
                continue
            if value not in lists[key]["values"]:
                errors.append(f"{sid}: {field} '{value}' is not in {lists[key]['file']}")
            used[key].add(value)
        for value in s.get("scan", []):
            if value not in lists["scan"]["values"]:
                errors.append(f"{sid}: scan class '{value}' is not in {lists['scan']['file']}")
            used["scan"].add(value)
    for kind, sids in vocab.get("building_kinds", {}).items():
        if kind not in lists["building_kind"]["values"]:
            errors.append(f"building kind {kind}: not in {lists['building_kind']['file']}")
        used["building_kind"].add(kind)
        for sid in sids:
            if sid not in surfaces:
                errors.append(f"building kind {kind}: {sid} is not a surface")
    for sid in vocab.get("tyre_today", {}):
        if sid not in ("source", "about") and sid not in lists["tyre"]["values"]:
            errors.append(f"tyre_today {sid}: not a tyre kind")

    for key, spec in lists.items():
        listed = gaps.get(key, {})
        for value in spec["values"]:
            if value not in used[key] and value not in listed:
                errors.append(f"{key} '{value}': no surface uses it and no gap explains it")
        for value in listed:
            if value in used[key]:
                errors.append(f"{key} '{value}': listed as a gap but a surface uses it")
            elif value not in spec["values"]:
                errors.append(f"{key} '{value}': a gap for a value the code does not have")

    allowed = set(surfaces) | set(vocab.get("state_words", {}))
    for path, text in rule_texts.items():
        for sid in sorted(set(SURFACE_ID.findall(text)) - allowed):
            errors.append(f"{path}: {sid} is not in vocab.json (a surface or a state word)")
    return errors


def check_channels(table):
    errors = []
    owners, statuses = set(table["owners"]), set(table["statuses"])
    claimed = {}
    for i, c in enumerate(table["channels"]):
        name = c.get("carrier", f"channel #{i}")
        for field in CHANNEL_FIELDS:
            if field not in c or c[field] in ("", None):
                errors.append(f"{name}: missing {field}")
        if not isinstance(c.get("readers", []), list):
            errors.append(f"{name}: readers must be a list")
        if c.get("owner") not in owners:
            errors.append(f"{name}: owner '{c.get('owner')}' is not one of {sorted(owners)}")
        if c.get("status") not in statuses:
            errors.append(f"{name}: status '{c.get('status')}' is not one of {sorted(statuses)}")
        if ":" not in str(c.get("carrier", "")):
            errors.append(f"{name}: a carrier is <layer or file>:<slot>")
        if name in claimed:
            errors.append(f"{name}: claimed twice ({claimed[name]} and {c.get('writer')}); one writer per channel")
        claimed[name] = c.get("writer")
    return errors


def grip_report(vocab, materials):
    """Lines where Material knowledge's dry grip (relative to aged asphalt) differs from the tyre's by > 10 %."""
    mats = materials.get("materials", {})
    base = mats.get("surface:asphalt_aged", {}).get("grip", {}).get("mu_dry", {}).get("value")
    today = vocab.get("tyre_today", {})
    lines = []
    if not base:
        return lines
    for sid, s in sorted(vocab["surfaces"].items()):
        tyre = s.get("tyre")
        mu = mats.get(sid, {}).get("grip", {}).get("mu_dry", {}).get("value")
        if tyre in today and mu:
            ratio, used = mu / base, today[tyre]["dry_grip"]
            if abs(ratio - used) > 0.1 * used:
                lines.append(f"{sid}: Material knowledge {ratio:.2f} of asphalt, the tyre uses {used:.2f} ({tyre})")
    return lines


def main():
    def read(rel):
        p = ROOT / rel
        return p.read_text(encoding="utf-8") if p.exists() else None

    vocab = json.loads(VOCAB.read_text(encoding="utf-8"))
    materials = json.loads(MATERIALS.read_text(encoding="utf-8"))
    rule_texts = {rel: read(rel) or "" for rel in RULE_FILES}
    errors = check_vocab(vocab, materials, rule_texts, read)
    errors += check_channels(json.loads(CHANNELS.read_text(encoding="utf-8")))
    for line in grip_report(vocab, materials):
        print(f"two truths (step 2 removes): {line}")
    if errors:
        for e in errors:
            print(f"FAIL {e}")
        print(f"VOCABULARY CHECK FAILED: {len(errors)} problem(s)")
        return 1
    print(f"vocabulary ok: {len(vocab['surfaces'])} surfaces, {len(json.loads(CHANNELS.read_text(encoding='utf-8'))['channels'])} channels")
    return 0


if __name__ == "__main__":
    sys.exit(main())

"""Check data/knowledge/materials.json, the Material knowledge (format: docs/materials.md). No network.

    python lab/surface-graph/check-materials.py

Fails on a number without a source, a number outside its physical range (albedo by material class),
a missing required field, a texture id that is not in data/knowledge/texture-manifest.json,
and a surface-rules.json material, state or wear the Material knowledge does not cover.
check-library.py checks the manifest itself against the public catalogues (network).
"""
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
KNOWLEDGE = ROOT / "data" / "knowledge" / "materials.json"
MANIFEST = ROOT / "data" / "knowledge" / "texture-manifest.json"
RULES = Path(__file__).with_name("surface-rules.json")

# Allowed linear luminance per material class (estimate): loose bounds around the values in
# docs/research/materials/optics.md, tight enough to catch concrete as bright as new paint.
# Dielectric classes are diffuse albedo, "metal" is the F0 colour; glass and water have almost
# no diffuse colour.
ALBEDO_RANGE = {
    "asphalt": (0.02, 0.22),
    "concrete": (0.10, 0.40),
    "pavers": (0.08, 0.55),
    "road_paint": (0.20, 0.85),
    "aggregate": (0.05, 0.50),
    "soil": (0.03, 0.45),
    "sand": (0.08, 0.60),
    "rock": (0.03, 0.85),
    "vegetation": (0.03, 0.40),
    "litter": (0.03, 0.30),
    "bark": (0.02, 0.30),
    "masonry": (0.03, 0.60),
    "render": (0.05, 0.85),
    "paint": (0.03, 0.85),
    "polymer": (0.02, 0.85),
    "wood": (0.03, 0.70),
    "roofing": (0.02, 0.75),
    "rubber": (0.01, 0.10),
    "metal": (0.40, 1.00),
    "rust": (0.03, 0.25),
    "glass": (0.01, 0.10),
    "water": (0.01, 0.10),
    "snow": (0.20, 0.95),
    "sheeting": (0.03, 0.85),
}
# Wetting and dirt may darken past the dry class range, but not to black (estimate).
DARKEST = 0.008

# The allowed range of every number, by field name (estimate: physical limits, kept generous).
# A name ending in _m is a length in metres.
UNIT = (0, 1)
FIELD_RANGES = {
    **{name: UNIT for name in (
        "roughness", "roughness_to", "amount", "coverage", "dust_amount", "rust_amount", "green_tint",
        "desaturate", "facing_min", "cavity_min", "metalness", "translucency", "exterior_reflectance",
        "grain_amount", "retroreflection_wet_scale", "f0", "hiss", "rumble", "crackle")},
    "albedo_linear": UNIT, "transmission_color": UNIT, "albedo_srgb": (0, 255),
    "albedo_scale": (0.05, 2.5), "roughness_add": (-1, 1),
    "ior": (1.01, 3), "bead_ior": (1.01, 3),
    "retroreflection": (0, 2000), "retroreflection_maintained_min": (0, 2000),
    "mu_dry": (0, 1.2), "mu_wet": (0, 1.2), "rolling_resistance": (0, 0.4),
    "loose_layer_depth_m": (0, 1), "joint_spacing_m": (0.05, 50),
}
COLOURS = {"albedo_linear", "albedo_srgb", "transmission_color"}
METRES = (0, 1000)

NEEDS_TRANSLUCENCY = {"vegetation", "snow"}
NEEDS_RETROREFLECTION = {"road_paint", "sheeting"}
REQUIRED = ("name", "class", "albedo_linear", "albedo_srgb", "roughness", "library",
            "wet", "aged", "dusty", "season", "patina")
WHERE = {"edge_convex", "crevice", "under_overhang", "sun_facing", "wheel_path", "lane_centre",
         "ground_contact", "horizontal_up", "low_spot", "shaded"}
PROVIDERS = ("ambientcg", "polyhaven", "carla")
# Optional groups for the tyres and the audio.
GROUPS = {
    "grip": {"mu_dry", "mu_wet", "rolling_resistance", "loose_layer_depth_m"},
    "sound": {"hiss", "rumble", "crackle", "joint_spacing_m"},
}


def luminance(rgb):
    return 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2]


def srgb(linear):
    return 255 * (12.92 * linear if linear <= 0.0031308 else 1.055 * linear ** (1 / 2.4) - 0.055)


def is_number(x):
    return isinstance(x, (int, float)) and not isinstance(x, bool)


def is_colour(x):
    return isinstance(x, list) and len(x) == 3 and all(is_number(c) for c in x)


def value_of(block, key):
    entry = block.get(key) if isinstance(block, dict) else None
    return entry.get("value") if isinstance(entry, dict) else None


def number_of(block, key):
    value = value_of(block, key)
    return value if is_number(value) else None


def is_source(text, sources):
    """Each part of a source (joined with "; ") is "(estimate)...", "(derived)...", a URL or a key of "sources"."""
    if not isinstance(text, str) or not text.strip():
        return False
    return all(p.startswith(("(estimate)", "(derived)")) or re.match(r"https?://[^\s/]+\.[^\s]+", p) or p in sources
               for p in text.split("; "))


def check_numbers(node, path, field, sources, errors):
    """Every number is the "value" of an object that names its source, and is inside the range of its field."""
    if isinstance(node, dict):
        if "value" in node:
            check_value(node, path, field, sources, errors)
        for key, child in node.items():
            if key != "value":
                check_numbers(child, f"{path}.{key}", key, sources, errors)
    elif isinstance(node, list):
        for i, child in enumerate(node):
            check_numbers(child, f"{path}[{i}]", field, sources, errors)
    elif is_number(node):
        errors.append(f"{path}: number without a source")


def check_value(block, path, field, sources, errors):
    if "source" not in block:
        errors.append(f"{path}: number without a source")
    elif not is_source(block["source"], sources):
        errors.append(f"{path}: unknown source {block['source']!r}")
    limits = FIELD_RANGES.get(field, METRES if field.endswith("_m") else None)
    value = block["value"]
    if limits is None:
        errors.append(f"{path}: no range for field {field!r} (add it to check-materials.py)")
        return
    if field in COLOURS:
        if not is_colour(value):
            errors.append(f"{path}: {value!r} is not three numbers")
            return
        numbers = value
    elif is_number(value):
        numbers = [value]
    else:
        errors.append(f"{path}: {value!r} is not a number")
        return
    low, high = limits
    if not all(low <= x <= high for x in numbers):
        errors.append(f"{path}: {value} is outside {low}-{high}")


def check_class_albedo(where, block, base, kind, errors):
    """A colour inside a material, given or reached by scaling the base, stays plausible for its class."""
    if not isinstance(block, dict):
        return
    low, high = ALBEDO_RANGE[kind]
    colour = value_of(block, "albedo_linear")
    if is_colour(colour) and not low <= luminance(colour) <= high:
        errors.append(f"{where}: albedo {colour} (luminance {luminance(colour):.3f}) is outside {low}-{high} for {kind}")
    scale = number_of(block, "albedo_scale")
    if scale is not None and not DARKEST <= luminance(base) * scale <= high:
        errors.append(f"{where}: albedo_scale {scale} puts the albedo outside {DARKEST}-{high} for {kind}")


def check_required(name, material, kind, errors):
    required = list(REQUIRED)
    required += ["metalness"] if kind == "metal" else ["ior", "f0"]
    if kind in NEEDS_TRANSLUCENCY:
        required.append("translucency")
    if kind in NEEDS_RETROREFLECTION:
        required.append("retroreflection")
    for field in required:
        if field not in material:
            errors.append(f"{name}: missing {field}")
        elif field in FIELD_RANGES and value_of(material, field) is None:
            errors.append(f"{name}: {field} needs a value")
    for field, shape in (("library", list), ("patina", list), ("wet", dict), ("aged", dict),
                         ("dusty", dict), ("season", dict)):
        if field in material and not isinstance(material[field], shape):
            errors.append(f"{name}: {field} must be {'a list' if shape is list else 'an object'}")
    for group, fields in (("wet", ("albedo_scale", "roughness")), ("dusty", ("amount",))):
        for field in fields:
            if group in material and value_of(material[group], field) is None:
                errors.append(f"{name}: {group} needs {field}")
    aged = material.get("aged")
    if aged is not None and value_of(aged, "albedo_scale") is None and value_of(aged, "albedo_linear") is None:
        errors.append(f"{name}: aged needs albedo_scale or albedo_linear")


def check_groups(name, material, errors):
    for group, fields in GROUPS.items():
        block = material.get(group, {})
        if not isinstance(block, dict):
            errors.append(f"{name}.{group}: must be an object")
            continue
        for field, entry in block.items():
            if field not in fields:
                errors.append(f"{name}.{group}.{field}: unknown field")
            elif value_of(block, field) is None and not (field == "joint_spacing_m" and entry is None):
                errors.append(f"{name}.{group}.{field}: needs a value")
    dry, wet = number_of(material.get("grip"), "mu_dry"), number_of(material.get("grip"), "mu_wet")
    if dry is not None and wet is not None and wet > dry:
        errors.append(f"{name}.grip: mu_wet {wet} is above mu_dry {dry}")


def check_material(name, material, data, textures, errors):
    kind = material.get("class")
    check_required(name, material, kind, errors)
    if kind not in ALBEDO_RANGE:
        errors.append(f"{name}: unknown class {kind!r}")
        return

    base = value_of(material, "albedo_linear")
    if is_colour(base):
        reference = value_of(material, "albedo_srgb")
        if is_colour(reference) and any(abs(srgb(max(c, 0)) - s) > 1.5 for c, s in zip(base, reference)):
            errors.append(f"{name}: albedo_srgb {reference} is not the sRGB of albedo_linear {base}")
        check_class_albedo(f"{name}.albedo_linear", {"albedo_linear": material["albedo_linear"]}, base, kind, errors)
        seasons = material.get("season")
        blocks = {key: block for key, block in material.items() if key != "season"}
        blocks.update({f"season.{key}": block for key, block in (seasons if isinstance(seasons, dict) else {}).items()})
        for key, block in blocks.items():
            check_class_albedo(f"{name}.{key}", block, base, kind, errors)

    ior, f0 = number_of(material, "ior"), number_of(material, "f0")
    if ior is not None and f0 is not None and ior > 0 and abs(((ior - 1) / (ior + 1)) ** 2 - f0) > 0.002:
        errors.append(f"{name}: f0 {f0} does not match ior {ior}")

    check_groups(name, material, errors)
    library, patina = material.get("library"), material.get("patina")
    for ref in library if isinstance(library, list) else []:
        if ref not in textures:
            errors.append(f"{name}: unknown texture {ref}")
    for rule in patina if isinstance(patina, list) else []:
        if rule not in data.get("patina", {}):
            errors.append(f"{name}: unknown patina rule {rule}")


def check_surface_rules(rules, materials, patina, textures, errors):
    wanted = set(rules.get("materials", {}))
    for rule in rules.get("rules", []):
        wanted.update(rule.get("then", {}))
    states = {state for material in materials.values() for state in material.get("season", {})}
    known = {"surface": materials, "wear": patina, "state": states}
    for key in sorted(wanted):
        prefix = key.split(":", 1)[0]
        if prefix in known and key not in known[prefix]:
            errors.append(f"surface-rules.json: {key} is not in the Material knowledge")
    for name, material in rules.get("materials", {}).items():
        ref = material.get("library")
        if ref and ref not in textures:
            errors.append(f"surface-rules.json: {name} names unknown texture {ref}")


def check(data, manifest, rules=None):
    """All the problems with the Material knowledge, as strings."""
    errors = []
    sources = data.get("sources", {})
    for key, value in data.items():
        if key not in ("version", "sources"):
            check_numbers(value, key, key, sources, errors)
    textures = {f"{provider}:{asset}" for provider in PROVIDERS for asset in manifest.get(provider, [])}
    patina = data.get("patina", {})
    for rule_id, rule in patina.items():
        for field in ("where", "driver", "mask", "effect", "why"):
            if field not in rule:
                errors.append(f"patina {rule_id}: missing {field}")
        if "where" in rule and rule["where"] not in WHERE:
            errors.append(f"patina {rule_id}: unknown where {rule['where']!r}")
    materials = data.get("materials", {})
    if not materials:
        errors.append("no materials")
    for name, material in materials.items():
        check_material(name, material, data, textures, errors)
    if rules:
        check_surface_rules(rules, materials, patina, textures, errors)
    return errors


def check_files(knowledge=KNOWLEDGE, manifest=MANIFEST, rules=RULES):
    read = lambda path: json.loads(path.read_text(encoding="utf-8"))
    return check(read(knowledge), read(manifest), read(rules))


if __name__ == "__main__":
    try:
        problems = check_files()
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as error:
        sys.exit(f"Unable to check the Material knowledge: {error}")
    for problem in problems:
        print(problem)
    if problems:
        sys.exit(f"{len(problems)} problem(s) in the Material knowledge.")
    count = len(json.loads(KNOWLEDGE.read_text(encoding="utf-8"))["materials"])
    print(f"Material knowledge OK: {count} materials.")

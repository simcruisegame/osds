"""Check data/knowledge/materials.json (format: docs/materials.md). No network.

    python lab/surface-graph/check-materials.py

Fails on a number without a source, an albedo outside the physical range of its class,
a missing required field, a texture id that is not in data/knowledge/texture-manifest.json,
and a surface-rules.json material or wear the table does not know.
check-library.py checks the manifest itself against the public catalogues (network).
"""
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
KNOWLEDGE = ROOT / "data" / "knowledge" / "materials.json"
MANIFEST = ROOT / "data" / "knowledge" / "texture-manifest.json"
RULES = Path(__file__).with_name("surface-rules.json")

# Allowed linear luminance per material class. Dielectric classes are diffuse albedo,
# "metal" is the F0 colour. Bounds are loose around the measured values in
# docs/research/materials/optics.md and tight enough to catch concrete as bright as new paint.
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
    "glass": (0.80, 1.00),
    "water": (0.80, 1.00),
    "snow": (0.20, 0.95),
    "sheeting": (0.03, 0.85),
}
NEEDS_TRANSLUCENCY = {"vegetation", "snow"}
NEEDS_RETROREFLECTION = {"road_paint", "sheeting"}
REQUIRED = ("name", "class", "albedo_linear", "albedo_srgb", "roughness", "library",
            "wet", "aged", "dusty", "season", "patina")
WHERE = {"edge_convex", "crevice", "under_overhang", "sun_facing", "wheel_path", "lane_centre",
         "ground_contact", "horizontal_up", "low_spot", "shaded"}
PROVIDERS = ("ambientcg", "polyhaven", "carla")
# Optional groups for the tyres and the audio: the allowed range of each field.
GROUPS = {
    "grip": {"mu_dry": (0, 1.2), "mu_wet": (0, 1.2), "rolling_resistance": (0, 0.4), "loose_layer_depth_m": (0, 1)},
    "sound": {"hiss": (0, 1), "rumble": (0, 1), "crackle": (0, 1), "joint_spacing_m": (0.05, 50)},
}


def luminance(rgb):
    return 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2]


def srgb(linear):
    return 255 * (12.92 * linear if linear <= 0.0031308 else 1.055 * linear ** (1 / 2.4) - 0.055)


def is_number(x):
    return isinstance(x, (int, float)) and not isinstance(x, bool)


def is_source(text, sources):
    """Each part of a source (joined with "; ") is "(estimate)...", "(derived)...", a URL or a key of "sources"."""
    if not isinstance(text, str) or not text.strip():
        return False
    return all(p.startswith(("(estimate)", "(derived)", "https://", "http://")) or p in sources
               for p in text.split("; "))


def check_sources(node, path, sources, errors, covered=False):
    """Every number sits directly in an object (or list in an object) that names its source."""
    if isinstance(node, dict):
        own = "source" in node
        if own and not is_source(node["source"], sources):
            errors.append(f"{path}: unknown source {node['source']!r}")
        for key, value in node.items():
            check_sources(value, f"{path}.{key}", sources, errors, own)
    elif isinstance(node, list):
        for i, value in enumerate(node):
            check_sources(value, f"{path}[{i}]", sources, errors, covered)
    elif is_number(node) and not covered:
        errors.append(f"{path}: number without a source")


def value_of(block, key):
    entry = block.get(key)
    return entry.get("value") if isinstance(entry, dict) else None


def check_albedo(where, rgb, kind, errors):
    if not (isinstance(rgb, list) and len(rgb) == 3 and all(is_number(c) for c in rgb)):
        errors.append(f"{where}: albedo must be three numbers")
        return False
    low, high = ALBEDO_RANGE[kind]
    y = luminance(rgb)
    if not (low <= y <= high and all(0 < c <= 1 for c in rgb)):
        errors.append(f"{where}: albedo {rgb} (luminance {y:.3f}) is outside {low}-{high} for {kind}")
    return True


def check_modifier(where, block, base, kind, errors):
    """The colour a modifier leads to must stay physical."""
    if not isinstance(block, dict):
        errors.append(f"{where}: must be an object")
        return
    colour = value_of(block, "albedo_linear")
    if colour is not None:
        check_albedo(where, colour, kind, errors)
    scale = value_of(block, "albedo_scale")
    if scale is not None:
        scaled = [c * scale for c in base]
        # Wetting and dirt may darken past the dry class range; nothing may pass its top or reach black.
        if not (is_number(scale) and luminance(scaled) >= 0.008 and luminance(scaled) <= ALBEDO_RANGE[kind][1]
                and max(scaled) <= 1):
            errors.append(f"{where}: albedo_scale {scale} puts the albedo outside the physical range")
    roughness = value_of(block, "roughness")
    if roughness is not None and not 0 <= roughness <= 1:
        errors.append(f"{where}: roughness {roughness} outside 0-1")
    amount = value_of(block, "amount")
    if amount is not None and not 0 <= amount <= 1:
        errors.append(f"{where}: amount {amount} outside 0-1")


def check_groups(name, material, errors):
    for group, ranges in GROUPS.items():
        block = material.get(group, {})
        if not isinstance(block, dict):
            errors.append(f"{name}.{group}: must be an object")
            continue
        for field, entry in block.items():
            where = f"{name}.{group}.{field}"
            if field not in ranges:
                errors.append(f"{where}: unknown field")
                continue
            if field == "joint_spacing_m" and entry is None:
                continue
            low, high = ranges[field]
            value = value_of(block, field)
            if not (is_number(value) and low <= value <= high):
                errors.append(f"{where}: {value} outside {low}-{high}")


def check_material(name, material, data, textures, errors):
    kind = material.get("class")
    required = list(REQUIRED)
    required += ["metalness"] if kind == "metal" else ["ior", "f0"]
    if kind in NEEDS_TRANSLUCENCY:
        required.append("translucency")
    if kind in NEEDS_RETROREFLECTION:
        required.append("retroreflection")
    for field in required:
        if field not in material:
            errors.append(f"{name}: missing {field}")
    if kind not in ALBEDO_RANGE:
        errors.append(f"{name}: unknown class {kind!r}")
        return

    base = value_of(material, "albedo_linear")
    if base is not None and check_albedo(f"{name}.albedo_linear", base, kind, errors):
        reference = value_of(material, "albedo_srgb")
        if reference is not None and (len(reference) != 3 or any(
                abs(srgb(c) - s) > 1.5 for c, s in zip(base, reference))):
            errors.append(f"{name}: albedo_srgb {reference} is not the sRGB of albedo_linear {base}")
        for modifier in ("wet", "aged", "dusty"):
            if modifier in material:
                check_modifier(f"{name}.{modifier}", material[modifier], base, kind, errors)
        for season, block in material.get("season", {}).items():
            check_modifier(f"{name}.season.{season}", block, base, kind, errors)

    roughness = value_of(material, "roughness")
    if roughness is not None and not 0 <= roughness <= 1:
        errors.append(f"{name}: roughness {roughness} outside 0-1")
    ior, f0 = value_of(material, "ior"), value_of(material, "f0")
    if ior is not None and f0 is not None:
        if not 1 < ior < 3:
            errors.append(f"{name}: ior {ior} outside 1-3")
        elif abs(((ior - 1) / (ior + 1)) ** 2 - f0) > 0.002:
            errors.append(f"{name}: f0 {f0} does not match ior {ior}")
    translucency = value_of(material, "translucency")
    if translucency is not None and not 0 <= translucency <= 1:
        errors.append(f"{name}: translucency {translucency} outside 0-1")

    check_groups(name, material, errors)
    for ref in material.get("library", []):
        if ref not in textures:
            errors.append(f"{name}: unknown texture {ref}")
    for rule in material.get("patina", []):
        if rule not in data.get("patina", {}):
            errors.append(f"{name}: unknown patina rule {rule}")


def check(data, manifest, rules=None):
    """All the problems with a material table, as strings."""
    errors = []
    sources = data.get("sources", {})
    for key, value in data.items():
        if key not in ("version", "sources"):
            check_sources(value, key, sources, errors)
    textures = {f"{provider}:{asset}" for provider in PROVIDERS for asset in manifest.get(provider, [])}
    for rule_id, rule in data.get("patina", {}).items():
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
        wanted = set(rules.get("materials", {}))
        for rule in rules.get("rules", []):
            wanted.update(rule.get("then", {}))
        for key in sorted(wanted):
            if key.startswith("surface:") and key not in materials:
                errors.append(f"surface-rules.json: {key} is not in the material table")
            if key.startswith("wear:") and key not in data.get("patina", {}):
                errors.append(f"surface-rules.json: {key} is not a patina rule")
        states = {state for material in materials.values() for state in material.get("season", {})}
        for key in sorted(wanted | set(rules.get("materials", {}))):
            if key.startswith("state:") and key not in states:
                errors.append(f"surface-rules.json: {key} is no material's season state")
        for name, material in rules.get("materials", {}).items():
            ref = material.get("library")
            if ref and ref not in textures:
                errors.append(f"surface-rules.json: {name} names unknown texture {ref}")
    return errors


def check_files(knowledge=KNOWLEDGE, manifest=MANIFEST, rules=RULES):
    read = lambda path: json.loads(path.read_text(encoding="utf-8"))
    return check(read(knowledge), read(manifest), read(rules))


if __name__ == "__main__":
    try:
        problems = check_files()
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as error:
        sys.exit(f"Unable to check the material table: {error}")
    for problem in problems:
        print(problem)
    if problems:
        sys.exit(f"{len(problems)} problem(s) in the material table.")
    count = len(json.loads(KNOWLEDGE.read_text(encoding="utf-8"))["materials"])
    print(f"Material table OK: {count} materials.")

"""Checks for lab/surface-graph/check-materials.py: python lab/surface-graph/test_check_materials.py"""
import copy
import importlib.util
import unittest
from pathlib import Path

HERE = Path(__file__).parent
spec = importlib.util.spec_from_file_location("check_materials", HERE / "check-materials.py")
check_materials = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check_materials)


def n(value, source="(estimate)"):
    return {"value": value, "source": source}


MANIFEST = {"ambientcg": ["Concrete001"], "polyhaven": [], "carla": []}
KNOWLEDGE = {
    "version": 1,
    "sources": {"lbnl": {"url": "https://example.org/lbnl.pdf", "title": "LBNL"}},
    "patina": {
        "edge_chips": {"where": "edge_convex", "driver": "age", "why": "Edges chip.",
                       "mask": {"width_m": n(0.02)}, "effect": {"albedo_scale": n(1.1)}},
    },
    "materials": {
        "surface:concrete": {
            "name": "Concrete", "class": "concrete",
            "albedo_linear": n([0.27, 0.26, 0.24], "lbnl"),
            "albedo_srgb": n([142, 140, 134], "(derived) sRGB transfer"),
            "ior": n(1.5, "lbnl"), "f0": n(0.04, "(derived) from IOR"),
            "roughness": n(0.6),
            "library": ["ambientcg:Concrete001"],
            "wet": {"albedo_scale": n(0.7, "lbnl"), "roughness": n(0.15)},
            "aged": {"albedo_scale": n(0.9)},
            "dusty": {"amount": n(0.5)},
            "season": {},
            "patina": ["edge_chips"],
        },
    },
}


class CheckMaterials(unittest.TestCase):
    def errors(self, change=None, rules=None):
        data = copy.deepcopy(KNOWLEDGE)
        if change:
            change(data)
        return check_materials.check(data, MANIFEST, rules)

    def assert_error(self, fragment, change=None, rules=None):
        errors = self.errors(change, rules)
        self.assertTrue(any(fragment in e for e in errors), f"no error with {fragment!r} in {errors}")

    def material(self, data):
        return data["materials"]["surface:concrete"]

    def test_good_table_passes(self):
        self.assertEqual(self.errors(), [])

    def test_number_without_source(self):
        self.assert_error("without a source", lambda d: self.material(d).update(roughness={"value": 0.5}))
        self.assert_error("without a source", lambda d: self.material(d).update(roughness=0.5))
        self.assert_error("without a source", lambda d: d["patina"]["edge_chips"]["mask"].update(width_m=0.02))

    def test_unknown_source(self):
        self.assert_error("unknown source", lambda d: self.material(d)["roughness"].update(source="somewhere"))

    def test_albedo_outside_the_physical_range_of_its_class(self):
        # The old surface-rules sidewalk colour: brighter than any measured grey concrete.
        bright = n([0.43, 0.41, 0.38], "lbnl")
        self.assert_error("outside", lambda d: self.material(d).update(
            albedo_linear=bright, albedo_srgb=n([175, 172, 166], "(derived)")))

    def test_albedo_outside_range_in_a_modifier(self):
        self.assert_error("outside", lambda d: self.material(d)["aged"].update(
            albedo_linear=n([0.9, 0.9, 0.9])))
        self.assert_error("outside", lambda d: self.material(d)["aged"].update(albedo_scale=n(3.0)))

    def test_srgb_disagrees_with_linear(self):
        self.assert_error("albedo_srgb", lambda d: self.material(d)["albedo_srgb"].update(value=[200, 200, 200]))

    def test_f0_disagrees_with_ior(self):
        self.assert_error("f0", lambda d: self.material(d)["f0"].update(value=0.2))

    def test_missing_required_field(self):
        for field in ("albedo_linear", "roughness", "library", "wet", "patina", "f0"):
            self.assert_error(f"missing {field}", lambda d: self.material(d).pop(field))

    def test_leaves_need_translucency_and_paint_needs_retroreflection(self):
        self.assert_error("missing translucency", lambda d: self.material(d).update({"class": "vegetation"}))
        self.assert_error("missing retroreflection", lambda d: self.material(d).update({"class": "road_paint"}))

    def test_unknown_texture_id(self):
        self.assert_error("unknown texture", lambda d: self.material(d)["library"].append("ambientcg:Bricks076"))

    def test_unknown_patina_rule_and_selector(self):
        self.assert_error("unknown patina", lambda d: self.material(d)["patina"].append("nope"))
        self.assert_error("unknown where", lambda d: d["patina"]["edge_chips"].update(where="anywhere"))

    def test_surface_rules_must_be_covered(self):
        rules = {"rules": [{"if": ["x"], "then": {"surface:brick": 1, "wear:moss": 1, "state:tan": 1}}],
                 "materials": {"surface:concrete": {"library": "ambientcg:Nope001"}}}
        self.assert_error("surface:brick", rules=rules)
        self.assert_error("wear:moss", rules=rules)
        self.assert_error("state:tan", rules=rules)
        self.assert_error("ambientcg:Nope001", rules=rules)

    def test_grip_and_sound_are_optional_but_physical_and_sourced(self):
        def add(group, **fields):
            return lambda d: self.material(d).update({group: fields})
        self.assertEqual(self.errors(add("grip", mu_dry=n(0.9), mu_wet=n(0.6), rolling_resistance=n(0.012),
                                         loose_layer_depth_m=n(0))), [])
        self.assertEqual(self.errors(add("sound", hiss=n(0.5), rumble=n(0.2), crackle=n(0), joint_spacing_m=None)), [])
        self.assert_error("grip.mu_dry", add("grip", mu_dry=n(1.6)))
        self.assert_error("grip.loose_layer_depth_m", add("grip", loose_layer_depth_m=n(-0.1)))
        self.assert_error("sound.crackle", add("sound", crackle=n(1.5)))
        self.assert_error("sound.joint_spacing_m", add("sound", joint_spacing_m=n(0)))
        self.assert_error("grip.mu_dry", add("grip", mu_dry=None))
        self.assert_error("unknown field", add("grip", mu_drry=n(0.9)))
        self.assert_error("without a source", add("grip", mu_dry={"value": 0.9}))

    def test_a_required_value_cannot_be_empty(self):
        for field in ("albedo_linear", "roughness", "ior"):
            for empty in ({}, n(None), {"source": "(estimate)"}, "0.6"):
                self.assert_error(field, lambda d: self.material(d).update({field: empty}))
        self.assert_error("wet", lambda d: self.material(d).update(wet={}))
        self.assert_error("aged", lambda d: self.material(d).update(aged={}))
        self.assert_error("dusty", lambda d: self.material(d).update(dusty={}))
        self.assert_error("season", lambda d: self.material(d).update(season=[]))

    def test_only_a_value_is_covered_by_a_source(self):
        self.assert_error("without a source", lambda d: self.material(d)["wet"].update(source="lbnl", extra=3))
        self.assert_error("unknown source", lambda d: self.material(d)["roughness"].update(source="https://"))

    def test_every_number_has_a_physical_range(self):
        bright = n([0.9, 0.9, 0.9])
        self.assert_error("outside", lambda d: self.material(d).update(new={"albedo_linear": bright}))
        self.assert_error("outside", lambda d: self.material(d).update(patch={"albedo_linear": n([5, 5, 5])}))
        self.assert_error("outside", lambda d: d.update(dust={"albedo_linear": n([5, 5, 5])}))
        self.assert_error("outside", lambda d: d.update(water_film={"ior": n(9)}))
        self.assert_error("outside", lambda d: d["patina"]["edge_chips"]["mask"].update(coverage=n(7)))
        self.assert_error("outside", lambda d: d["patina"]["edge_chips"]["effect"].update(albedo_scale=n(-3)))
        self.assert_error("outside", lambda d: self.material(d).update(retroreflection=n(-5)))
        self.assert_error("outside", lambda d: self.material(d)["roughness"].update(value=1.5))
        self.assert_error("no range", lambda d: self.material(d).update(sheen=n(1)))
        self.assert_error("not a number", lambda d: self.material(d)["roughness"].update(value="0.6"))

    def test_wet_grip_cannot_beat_dry_grip(self):
        self.assert_error("mu_wet", lambda d: self.material(d).update(grip={"mu_dry": n(0.5), "mu_wet": n(0.9)}))

    def test_the_checked_in_table_passes(self):
        self.assertEqual(check_materials.check_files(), [])


if __name__ == "__main__":
    unittest.main()

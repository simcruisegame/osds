"""Checks for lab/surface-graph/check-vocab.py: python lab/surface-graph/test_check_vocab.py"""
import copy
import importlib.util
import unittest
from pathlib import Path

HERE = Path(__file__).parent
spec = importlib.util.spec_from_file_location("check_vocab", HERE / "check-vocab.py")
check_vocab = importlib.util.module_from_spec(spec)
spec.loader.exec_module(check_vocab)

CODE = {
    "tyre.h": "enum class EOsdsSurfaceKind : uint8\n{\n\tUnknown = 0,\n\tAsphalt,\n\tGrass, // ground\n};\n",
    "scan.h": "enum class EClass : uint8\n{\n\tUnknown = 0, Asphalt = 1, GrassShort = 2, Count = 3\n};\n",
    "tile.h": ("enum class EOsdsTileLayer : uint8\n{\n\tTerrain = 0,\n\tAsphalt,\n\tCount\n};\n"
               "namespace OsdsSurfaceKind\n{\n\tinline constexpr float Wall = 0.f;\n}\n"),
    "id.json": '{"base_colour": {"asphalt": {}, "grass": {}}}',
}
VOCAB = {
    "code_lists": {
        "tyre": {"file": "tyre.h", "enum": "EOsdsSurfaceKind", "values": ["Unknown", "Asphalt", "Grass"]},
        "scan": {"file": "scan.h", "enum": "EClass", "values": ["Unknown", "Asphalt", "GrassShort"]},
        "layer": {"file": "tile.h", "enum": "EOsdsTileLayer", "values": ["Terrain", "Asphalt"]},
        "building_kind": {"file": "tile.h", "namespace": "OsdsSurfaceKind", "values": ["Wall"]},
        "idview": {"file": "id.json", "key": "base_colour", "values": ["asphalt", "grass"]},
    },
    "tyre_today": {"source": "x", "Asphalt": {"dry_grip": 1.0, "wet_loss": 0.3}, "Grass": {"dry_grip": 0.65, "wet_loss": 0.36}},
    "surfaces": {
        "surface:asphalt_aged": {"tyre": "Asphalt", "scan": ["Asphalt"], "layer": "Asphalt", "idview": "asphalt"},
        "surface:turf": {"tyre": "Grass", "scan": ["GrassShort"], "layer": "Terrain", "idview": "grass"},
        "surface:stucco": {"scan": [], "layer": "Terrain", "idview": "grass"},
    },
    "building_kinds": {"Wall": ["surface:stucco"]},
    "gaps": {"scan": {"Unknown": "none"}, "tyre": {"Unknown": "none"}},
    "state_words": {"surface:wet": "a live state"},
}


def mu(v):
    return {"grip": {"mu_dry": {"value": v}}}


MATERIALS = {"materials": {"surface:asphalt_aged": mu(0.9), "surface:turf": mu(0.585), "surface:stucco": {}}}
RULES = {"rules.json": '{"then": {"surface:turf": 0.8, "surface:wet": 1}}'}
CHANNELS = {
    "owners": ["world", "graphics"], "statuses": ["main", "planned"],
    "channels": [
        {"carrier": "Asphalt:VC.b", "meaning": "rubber", "writer": "builder", "readers": ["shader"], "owner": "world", "status": "main"},
        {"carrier": "Terrain:GroundRecipe.R", "meaning": "wear", "writer": "recipe", "readers": [], "owner": "graphics", "status": "main"},
    ],
}


def read(rel):
    return CODE.get(rel)


def run(vocab=VOCAB, materials=MATERIALS, rules=RULES):
    return check_vocab.check_vocab(vocab, materials, rules, read)


class Vocab(unittest.TestCase):
    def test_good_tables_pass(self):
        self.assertEqual(run(), [])
        self.assertEqual(check_vocab.check_channels(CHANNELS), [])

    def test_enum_parse(self):
        self.assertEqual(check_vocab.enum_values(CODE["tyre.h"], "EOsdsSurfaceKind"), ["Unknown", "Asphalt", "Grass"])
        self.assertEqual(check_vocab.enum_values(CODE["scan.h"], "EClass"), ["Unknown", "Asphalt", "GrassShort"])
        self.assertEqual(check_vocab.enum_values(CODE["tile.h"], "OsdsSurfaceKind"), ["Wall"])

    def test_code_drift_fails(self):
        code = dict(CODE, **{"tyre.h": CODE["tyre.h"].replace("Grass,", "Grass,\n\tSnow,")})
        errors = check_vocab.check_vocab(VOCAB, MATERIALS, RULES, code.get)
        self.assertTrue(any("code list tyre" in e for e in errors), errors)

    def test_material_missing_from_vocab_fails(self):
        m = copy.deepcopy(MATERIALS)
        m["materials"]["surface:gravel"] = {}
        self.assertTrue(any("surface:gravel: in materials.json" in e for e in run(materials=m)))

    def test_unknown_mapping_fails(self):
        v = copy.deepcopy(VOCAB)
        v["surfaces"]["surface:turf"]["scan"] = ["Lawn"]
        self.assertTrue(any("scan class 'Lawn'" in e for e in run(vocab=v)))

    def test_unexplained_and_stale_gaps_fail(self):
        v = copy.deepcopy(VOCAB)
        del v["gaps"]["tyre"]["Unknown"]
        v["gaps"]["scan"]["Asphalt"] = "stale"
        errors = run(vocab=v)
        self.assertTrue(any("tyre 'Unknown': no surface uses it" in e for e in errors), errors)
        self.assertTrue(any("scan 'Asphalt': listed as a gap" in e for e in errors), errors)

    def test_planted_bad_id_in_rule_file_fails(self):
        rules = {"rules.json": RULES["rules.json"].replace("surface:turf", "surface:turff")}
        self.assertTrue(any("surface:turff is not in vocab.json" in e for e in run(rules=rules)))

    def test_two_writers_for_one_channel_fail(self):
        t = copy.deepcopy(CHANNELS)
        t["channels"].append(dict(t["channels"][0], writer="someone else", owner="graphics"))
        self.assertTrue(any("claimed twice" in e for e in check_vocab.check_channels(t)))

    def test_channel_fields(self):
        t = copy.deepcopy(CHANNELS)
        t["channels"][1]["owner"] = "art"
        del t["channels"][1]["writer"]
        errors = check_vocab.check_channels(t)
        self.assertTrue(any("missing writer" in e for e in errors), errors)
        self.assertTrue(any("owner 'art'" in e for e in errors), errors)

    def test_grip_report(self):
        self.assertEqual(check_vocab.grip_report(VOCAB, MATERIALS), [])
        m = copy.deepcopy(MATERIALS)
        m["materials"]["surface:turf"] = mu(0.3)
        self.assertEqual(len(check_vocab.grip_report(VOCAB, m)), 1)


if __name__ == "__main__":
    unittest.main()

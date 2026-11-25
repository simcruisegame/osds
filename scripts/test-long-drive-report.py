import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


class LongDriveReportTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.run_dir = Path(temp.name)
        self.state = self.run_dir / "source-state"
        self.state.mkdir()
        self.budgets = self.run_dir / "request-budgets.json"
        self.write(self.budgets, {
            "default": {"burst": 0, "perKm": 0.1},
            "hosts": {"roads.example": {"burst": 5, "perKm": 0.2, "tier": "essential"}},
        })
        self.preflight = {
            "result": "PASS", "road": "us-rawlins-wy", "car": "nb2001_lowered",
            "distance_m": 161000, "mean_speed_mps": 34.42,
            "timed_frames": 220000, "frame_p95_ms": 25.0, "worst_frame_ms": 35.0,
            "hitches_over_100ms": 0, "tile_popins": 0, "road_gaps": 0,
            "border_jolts": 0, "fell_back": False,
        }
        self.frames = "frames=220100 p50=20.0ms p99=30.0ms worst=37ms over33=10 over50=0 over100=0"
        self.counters = ("world_cache_hits=75 world_cache_misses=25 world_cache_stores=25 "
                         "helper_requests=30 tiles_built=320 start_ram_mb=1000 "
                         "used_ram_mb=1200 peak_ram_mb=1350")
        self.write(self.state / "session.json", {"started": 1000, "km": 160})
        self.write(self.state / "roads.example.spent", {"started": 1000, "n": 25})
        self.write(self.state / "extra.example.spent", {"started": 1000, "n": 5})
        self.write(self.state / "stale.example.spent", {"started": 999, "n": 5000})
        (self.run_dir / "run.txt").write_text("exit 0\ntimed_out False\n", encoding="utf-8-sig")

    @staticmethod
    def write(path, obj):
        path.write_text(json.dumps(obj), encoding="utf-8")

    def report(self, *args):
        self.write(self.run_dir / "preflight.json", self.preflight)
        (self.run_dir / "game.log").write_text(
            "LogOsdsPreflight: Display: PREFLIGHT FRAMES road=us-rawlins-wy "
            f"car=nb2001_lowered mean=34.4m/s {self.frames}\n"
            f"LogOsdsPreflight: Display: LONGDRIVE_STATS {self.counters}\n",
            encoding="utf-8",
        )
        script = Path(__file__).with_name("long-drive-report.py")
        result = subprocess.run(
            [sys.executable, str(script), str(self.run_dir), "--budgets", str(self.budgets), *args],
            capture_output=True, text=True, check=False,
        )
        self.assertIn(result.returncode, (0, 1), result.stderr)
        return result.returncode, json.loads(result.stdout)

    def test_cold_report(self):
        code, report = self.report()
        self.assertEqual((code, report["result"]), (0, "PASS"))
        self.assertEqual(report["frame_max_ms"], 37)
        self.assertEqual(report["ram_growth_mib"], 200)
        self.assertEqual(report["world_cache_hit_rate"], 0.75)
        self.assertEqual(report["tiles_built"], 320)
        self.assertAlmostEqual(report["helper_requests_per_km"], 30 / 161)
        self.assertAlmostEqual(report["hosts"]["roads.example"]["requests_per_km"], 25 / 161)
        self.assertEqual(report["hosts"]["roads.example"]["budget_requests"], 37)
        self.assertNotIn("stale.example", report["hosts"])

    def test_stalls_gaps_memory_budget_and_short_slow_drive_fail(self):
        self.frames = self.frames.replace("worst=37ms", "worst=180ms").replace("over100=0", "over100=1")
        self.counters = self.counters.replace("used_ram_mb=1200", "used_ram_mb=2600")
        self.preflight.update(distance_m=32000, mean_speed_mps=20, road_gaps=2, tile_popins=1)
        self.write(self.state / "roads.example.spent", {"started": 1000, "n": 38})
        code, report = self.report()
        self.assertEqual(code, 1)
        self.assertTrue({
            "short-drive", "mean-speed-outside-75-to-80-mph", "frame-stalls-over-100ms",
            "road-gaps", "tile-pop-ins", "ram-growth-over-limit", "request-budget:roads.example",
        }.issubset(report["reasons"]))

    def test_missing_telemetry_and_game_failure_are_visible(self):
        self.counters = "helper_requests=0"
        (self.state / "session.json").unlink()
        (self.run_dir / "run.txt").write_text("exit 4\ntimed_out True\n", encoding="utf-8")
        code, report = self.report()
        self.assertEqual(code, 1)
        self.assertIsNone(report["ram_growth_mib"])
        self.assertIn("missing-or-invalid:session.json", report["reasons"])
        self.assertIn("game-exit:4", report["reasons"])
        self.assertIn("game-timed-out", report["reasons"])

    def test_warm_requires_zero_network_and_generation(self):
        code, report = self.report("--warm")
        self.assertEqual(code, 1)
        self.assertIn("warm-network-requests", report["reasons"])
        self.assertIn("warm-world-cache-stores", report["reasons"])
        self.counters = self.counters.replace("helper_requests=30", "helper_requests=0")
        self.counters = self.counters.replace("world_cache_stores=25", "world_cache_stores=0")
        for name in ("roads.example", "extra.example"):
            self.write(self.state / f"{name}.spent", {"started": 1000, "n": 0})
        self.assertEqual(self.report("--warm")[0], 0)


if __name__ == "__main__":
    unittest.main()

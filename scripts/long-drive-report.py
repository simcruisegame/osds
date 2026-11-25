"""Grade one saved Preflight drive and its matching request-budget snapshot.

Save the run's .source-state files as source-state/ beside preflight.json,
game.log and run.txt. Pass the budget table used for that run with --budgets.
The JSON result grades telemetry. Route, video and Ultra settings are reviewed
in the original Preflight evidence.
"""

import argparse
import json
import math
from pathlib import Path
import re


def read_json(path):
    value = json.loads(path.read_text(encoding="utf-8-sig"))
    if not isinstance(value, dict):
        raise ValueError("expected a JSON object")
    return value


def number(value, *, integer=False):
    if type(value) not in (int, float) or value < 0 or (type(value) is float and not math.isfinite(value)):
        raise ValueError("expected a finite nonnegative number")
    if integer and int(value) != value:
        raise ValueError("expected a whole count")
    return int(value) if integer else value


def request_report(snapshot, budgets_path, driven_km):
    session = read_json(snapshot / "session.json")
    started = number(session.get("started"), integer=True)
    session_km = number(session.get("km"))
    budgets = read_json(budgets_path)
    default = budgets.get("default")
    configured = budgets.get("hosts", {})
    if not isinstance(default, dict) or not isinstance(configured, dict):
        raise ValueError("invalid request budget table")
    counts = dict.fromkeys(configured, 0)
    for path in snapshot.glob("*.spent"):
        spend = read_json(path)
        if number(spend.get("started"), integer=True) == started:
            counts[path.stem] = number(spend.get("n"), integer=True)

    hosts = {}
    for host, count in sorted(counts.items()):
        budget = configured.get(host, default)
        if not isinstance(budget, dict):
            raise ValueError(f"invalid budget for {host}")
        allowance = math.floor(number(budget.get("burst")) + number(budget.get("perKm")) * session_km)
        hosts[host] = {
            "requests": count, "requests_per_km": count / driven_km if driven_km else None,
            "budget_requests": allowance, "tier": budget.get("tier", "enrichment"),
        }
    return started, session_km, hosts


def log_receipts(path):
    frames = {}
    counters = {}
    engine_errors = 0
    with path.open(encoding="utf-8-sig", errors="replace") as log:
        for line in log:
            if "PREFLIGHT FRAMES " in line:
                frames = dict(re.findall(r"(\w+)=([^\s]+)", line))
            elif "LONGDRIVE_STATS " in line:
                counters = dict(re.findall(r"(\w+)=([^\s]+)", line))
            elif re.search(r"Ensure condition failed|Fatal error|LogOSDS\w*: Error:", line, re.I):
                engine_errors += 1
    return frames, counters, engine_errors


def grade(run_dir, budgets, miles, max_ram_growth_mib, warm):
    reasons = []

    def required_number(fields, key, *, integer=False):
        try:
            return number(fields.get(key), integer=integer)
        except ValueError:
            reasons.append(f"missing-or-invalid:{key}")
            return None

    def log_number(fields, key, *, suffix=""):
        value = fields.get(key, "")
        pattern = r"\d+(\.\d+)?" if suffix else r"\d+"
        if not re.fullmatch(pattern + re.escape(suffix), value):
            return required_number({}, key)
        parsed = float(value.removesuffix(suffix)) if suffix else int(value)
        return required_number({key: parsed}, key, integer=not suffix)

    try:
        stats = read_json(run_dir / "preflight.json")
    except (OSError, ValueError):
        reasons.append("missing-or-invalid:preflight.json")
        stats = {}
    try:
        frames, counters, engine_errors = log_receipts(run_dir / "game.log")
    except OSError:
        reasons.append("missing:game.log")
        frames, counters, engine_errors = {}, {}, None

    report = {"evidence_directory": str(run_dir), "cache": "warm" if warm else "cold",
              "road": stats.get("road"), "car": stats.get("car"), "target_miles": miles,
              "max_ram_growth_mib": max_ram_growth_mib, "engine_errors": engine_errors}
    distance = required_number(stats, "distance_m")
    speed = required_number(stats, "mean_speed_mps")
    driven_km = distance / 1000 if distance is not None else None
    report["distance_km"] = driven_km
    report["mean_speed_mph"] = speed / 0.44704 if speed is not None else None
    # The JSON p95 skips Preflight's warmup. The text receipt counts the entire drive.
    report["frame_p95_ms"] = required_number(stats, "frame_p95_ms")
    report["timed_frames"] = required_number(stats, "timed_frames", integer=True)
    report["frame_max_ms"] = log_number(frames, "worst", suffix="ms")
    report["hitches_over_100ms"] = log_number(frames, "over100")
    report["whole_drive_frames"] = log_number(frames, "frames")
    for key in ("tile_popins", "road_gaps", "border_jolts"):
        report[key] = required_number(stats, key, integer=True)
    for key in ("tiles_built", "helper_requests", "world_cache_hits", "world_cache_misses", "world_cache_stores"):
        report[key] = log_number(counters, key)

    start = log_number(counters, "start_ram_mb")
    end = log_number(counters, "used_ram_mb")
    peak = log_number(counters, "peak_ram_mb")
    growth = end - start if start is not None and end is not None else None
    report.update(ram_start_mib=start, ram_end_mib=end, ram_peak_mib=peak, ram_growth_mib=growth)
    hits, misses = report["world_cache_hits"], report["world_cache_misses"]
    report["world_cache_hit_rate"] = hits / (hits + misses) if hits is not None and misses is not None and hits + misses else None
    helper_requests = report["helper_requests"]
    report["helper_requests_per_km"] = helper_requests / driven_km if helper_requests is not None and driven_km else None

    state = run_dir / "source-state"
    try:
        session, budget_km, hosts = request_report(state, budgets, driven_km)
    except (OSError, ValueError, OverflowError) as error:
        reasons.append("missing-or-invalid:session.json" if not (state / "session.json").is_file()
                       else "invalid-request-budget-evidence")
        report["request_budget_error"] = str(error)
        session, budget_km, hosts = None, None, {}
    report.update(request_session_started=session, request_budget_km=budget_km, hosts=hosts)

    try:
        run = dict(line.split(maxsplit=1) for line in
                   (run_dir / "run.txt").read_text(encoding="utf-8-sig").splitlines() if " " in line)
        game_exit = int(run["exit"])
        timed_out = {"true": True, "false": False}[run["timed_out"].lower()]
    except (OSError, KeyError, ValueError):
        reasons.append("missing-or-invalid:run.txt")
        game_exit, timed_out = None, None
    report.update(game_exit=game_exit, game_timed_out=timed_out, preflight_reasons=stats.get("reasons"))
    if game_exit not in (None, 0):
        reasons.append(f"game-exit:{game_exit}")

    checks = {
        "preflight-failed": stats.get("result") != "PASS",
        "start-fell-back": stats.get("fell_back") is True,
        "game-timed-out": timed_out,
        "engine-errors": engine_errors,
        "short-drive": distance is not None and distance < miles * 1609.344,
        # Preflight rounds m/s to 2 decimals before writing JSON.
        "mean-speed-outside-75-to-80-mph": speed is not None
        and not round(75 * 0.44704, 2) <= speed <= round(80 * 0.44704, 2),
        "no-frame-timing": not report["timed_frames"] or not report["whole_drive_frames"],
        "frame-stalls-over-100ms": report["hitches_over_100ms"]
        or (report["frame_max_ms"] is not None and report["frame_max_ms"] > 100),
        "road-gaps": report["road_gaps"],
        "tile-pop-ins": report["tile_popins"],
        "border-jolts": report["border_jolts"],
        "ram-growth-over-limit": growth is not None and growth > max_ram_growth_mib,
        "missing-host-request-counts": session is not None and helper_requests
        and not any(host["requests"] for host in hosts.values()),
        "warm-network-requests": warm and (helper_requests or any(host["requests"] for host in hosts.values())),
        "warm-world-cache-stores": warm and report["world_cache_stores"],
    }
    reasons.extend(reason for reason, failed in checks.items() if failed)
    reasons.extend(f"request-budget:{host}" for host, values in hosts.items()
                   if values["requests"] > values["budget_requests"])
    return dict(report, result="FAIL" if reasons else "PASS", reasons=reasons)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run_dir", type=Path, help="Per-road/car evidence folder with source-state/ from this run")
    parser.add_argument("--budgets", type=Path, default=Path(__file__).resolve().parents[1] / "helper/request-budgets.json",
                        help="Request budget table used by the run")
    parser.add_argument("--miles", type=float, default=100, help="Target distance (default: 100)")
    parser.add_argument("--max-ram-growth-mib", type=float, default=1500,
                        help="End minus start process physical memory limit (default estimate: 1500 MiB)")
    parser.add_argument("--warm", action="store_true", help="Require zero network requests and generated cache stores")
    args = parser.parse_args()
    if not math.isfinite(args.miles) or args.miles <= 0:
        parser.error("--miles must be finite and positive")
    if not math.isfinite(args.max_ram_growth_mib) or args.max_ram_growth_mib < 0:
        parser.error("--max-ram-growth-mib must be finite and nonnegative")
    report = grade(args.run_dir.resolve(), args.budgets, args.miles, args.max_ram_growth_mib, args.warm)
    print(json.dumps(report, indent=2, allow_nan=False))
    return int(report["result"] == "FAIL")


if __name__ == "__main__":
    raise SystemExit(main())

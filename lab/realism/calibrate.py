"""How high can the realism score go? Score real photographs against each pose's photograph.

The realism score (score.py) compares a game frame with one photograph. A second real photograph
of the same spot never scores 100: it is a few metres away, has other cars, clouds and a car hood.
This script measures that ceiling. For each Panoramax pose it fetches nearby frames that look the
same way (same drive: 10-60 m away; and, when there is one, another drive within 60 m), cuts them
the same way realism.ps1 cuts the pose photograph, and scores them against it.

usage:
  python lab/realism/calibrate.py [--poses lab/realism/poses.json] [--photos Saved/Realism/photos]
                                  [--out Saved/Realism/calibration] [--pose NAME]

Prints one CALIBRATE line per pose and writes calibration.json (pose -> real-vs-real scores).
Photographs stay in --out and are never committed.
"""
import argparse
import importlib.util
import io
import json
import math
import subprocess
import sys
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
HEADERS = {"User-Agent": "OSDS-realism/1.0 (game development; realism score)"}


def _load(name, file):
    spec = importlib.util.spec_from_file_location(name, HERE / file)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


score = _load("score", "score.py")
pick = _load("pick", "pick-poses.py")


def fetch(url):
    with urllib.request.urlopen(urllib.request.Request(url, headers=HEADERS), timeout=120) as r:
        return r.read()


def angle(a, b):
    d = abs((a - b) % 360)
    return min(d, 360 - d)


def get_photo(pid, out, pose, yaw=None):
    """The frame cut the way realism.ps1 cuts a pose photograph (a 360 frame at yaw, when given)."""
    if out.exists():
        return True
    view = pose["photo"].get("view")
    if view:
        r = subprocess.run([sys.executable, str(HERE / "pano-view.py"), pid, str(out), "--yaw", str(view["yaw"] if yaw is None else yaw),
                            "--pitch", str(view["pitch"]), "--hfov", str(view["hfov"]),
                            "--width", str(pose["width"]), "--height", str(pose["height"])], capture_output=True, text=True)
        return r.returncode == 0 and out.exists()
    meta = json.loads(fetch(f"https://api.panoramax.xyz/api/search?ids={pid}"))["features"][0]
    for key in ("sd", "hd", "thumb"):
        if key in meta["assets"]:
            try:
                data = fetch(meta["assets"][key]["href"])
                from PIL import Image
                Image.open(io.BytesIO(data)).verify()
                out.write_bytes(data)
                return True
            except Exception:
                continue
    return False


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--poses", type=Path, default=HERE / "poses.json")
    ap.add_argument("--photos", type=Path, default=Path("Saved/Realism/photos"))
    ap.add_argument("--out", type=Path, default=Path("Saved/Realism/calibration"))
    ap.add_argument("--pose", default="")
    ap.add_argument("--per", type=int, default=3, help="frames of each kind per pose")
    a = ap.parse_args(argv)
    a.out.mkdir(parents=True, exist_ok=True)
    poses = json.loads(a.poses.read_text())["poses"]
    result = json.loads((a.out / "calibration.json").read_text()) if (a.out / "calibration.json").exists() else {}
    for p in poses:
        if a.pose and p["name"] != a.pose:
            continue
        if p["photo"].get("source") != "panoramax":
            continue
        ref = a.photos / f"{p['name']}.jpg"
        if not ref.exists() and not get_photo(p["photo"]["id"], ref, p):
            print(f"CALIBRATE {p['name']}: no pose photograph at {ref}")
            continue
        aspect = p["width"] / p["height"]
        pid = p["photo"]["id"]
        # A 360 pose turned to the game camera by align-pano.py: cut the neighbours the same way.
        yaw_file = a.photos / f"{p['name']}.yaw"
        yaw = float(yaw_file.read_text()) if yaw_file.exists() else None
        try:
            found = [pick.describe(x, p["lat"], p["lon"]) for x in pick.search(p["lat"], p["lon"], 0.0012, 300)]
        except Exception as ex:
            print(f"CALIBRATE {p['name']}: search failed {ex}")
            continue
        me = next((d for d in found if d["id"] == pid), None)
        if not me:
            print(f"CALIBRATE {p['name']}: pose frame not in search")
            continue
        same, other = [], []
        for d in sorted(found, key=lambda d: d["m"]):
            if d["id"] == pid or d["az"] is None or me["az"] is None:
                continue
            if angle(d["az"], me["az"]) > 25:
                continue
            m = d["m"]
            if d["collection"] == me["collection"] and 10 <= m <= 60:
                same.append(d)
            elif d["collection"] != me["collection"] and m <= 60:
                other.append(d)
        rows = {}
        for kind, group in (("same", same[: a.per]), ("other", other[: a.per])):
            for d in group:
                img = a.out / f"{p['name']}-{kind}-{d['id'][:8]}{'' if yaw is None else f'-y{yaw:+.0f}'}.jpg"
                try:
                    ok = get_photo(d["id"], img, p, yaw)
                except Exception as ex:
                    ok = False
                if not ok:
                    continue
                total, parts, _ = score.score_files(img, ref, aspect)
                rows.setdefault(kind, []).append({"id": d["id"], "m": round(d["m"]), "total": total, **parts})
        result[p["name"]] = rows
        for kind, rs in rows.items():
            tot = sum(r["total"] for r in rs) / len(rs)
            parts = "  ".join(f"{k} {sum(r[k] for r in rs) / len(rs):.1f}" for k in ("layout", "tone", "colour", "structure", "detail", "sky"))
            print(f"CALIBRATE {p['name']} {kind} (n={len(rs)}, {', '.join(str(r['m']) + ' m' for r in rs)}): {tot:.1f} / 100  {parts}")
        if not rows:
            print(f"CALIBRATE {p['name']}: no neighbouring frames")
        (a.out / "calibration.json").write_text(json.dumps(result, indent=1))


if __name__ == "__main__":
    main()

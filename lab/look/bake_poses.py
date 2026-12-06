"""Camera poses along a stretch of a race track for the bake (lab/look/baked-ai-detail.md).

Prints the -OsdsRealismPose= value: name,lat,lon,heading,hfov,-,pitch for stations every --step metres
from --from to --to metres round the course (from the course point nearest the start line), each at
--offsets metres left/right of the course centre line, looking along the course. The realism stage
puts the camera 1.65 m above the ground there and hides the car.

usage: python lab/look/bake_poses.py lagunaseca --from 250 --to 450 --step 10 > poses.txt
"""
import argparse
import json
import math
import os


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("track")
    ap.add_argument("--from", dest="start", type=float, default=250.0)
    ap.add_argument("--to", dest="end", type=float, default=450.0)
    ap.add_argument("--step", type=float, default=10.0)
    ap.add_argument("--offsets", default="-4,0,4")
    ap.add_argument("--hfov", type=float, default=90.0)
    ap.add_argument("--pitch", type=float, default=-18.0)
    ap.add_argument("--tracks", default=os.path.join(os.path.dirname(__file__), "..", "..", "data", "tracks", "tracks.json"))
    a = ap.parse_args()

    data = json.load(open(a.tracks, encoding="utf-8"))
    tracks = data["tracks"] if isinstance(data, dict) else data
    t = next(x for x in tracks if x["id"] == a.track)
    course = [(p[0], p[1]) for p in t["course"]]  # lat, lon
    lat0 = t["start"][0]
    mlat, mlon = 110540.0, 111320.0 * math.cos(math.radians(lat0))

    def metres(p, q):
        return ((q[1] - p[1]) * mlon, (q[0] - p[0]) * mlat)  # east, north

    n = len(course)
    i0 = min(range(n), key=lambda k: sum(c * c for c in metres(tuple(t["start"]), course[k])))
    # cumulative distance from i0 round the closed course
    pts, dist = [course[i0]], [0.0]
    for k in range(1, n + 1):
        p, q = course[(i0 + k - 1) % n], course[(i0 + k) % n]
        e, nn = metres(p, q)
        pts.append(q)
        dist.append(dist[-1] + math.hypot(e, nn))

    def at(s):
        for k in range(1, len(dist)):
            if dist[k] >= s:
                f = (s - dist[k - 1]) / max(dist[k] - dist[k - 1], 1e-6)
                p, q = pts[k - 1], pts[k]
                e, nn = metres(p, q)
                lat = p[0] + (q[0] - p[0]) * f
                lon = p[1] + (q[1] - p[1]) * f
                return lat, lon, math.degrees(math.atan2(e, nn)) % 360.0
        raise ValueError("past the course end")

    offsets = [float(x) for x in a.offsets.split(",")]
    poses = []
    s = a.start
    k = 0
    while s <= a.end + 1e-6:
        lat, lon, hdg = at(s)
        for o in offsets:
            # to the right of the heading is +o
            r = math.radians(hdg + 90.0)
            dlat = o * math.cos(r) / mlat
            dlon = o * math.sin(r) / mlon
            name = f"bake{k:03d}"
            poses.append(f"{name},{lat + dlat:.7f},{lon + dlon:.7f},{hdg:.1f},{a.hfov:.0f},-,{a.pitch:.0f}")
            k += 1
        s += a.step
    print("+".join(poses))


if __name__ == "__main__":
    main()

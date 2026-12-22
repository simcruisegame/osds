"""Roof form from the aerial photo with no network: the sun-split test (hypothesis H2 of the aerial
detection layer design).

A pitched roof's slopes face the sun differently, so they differ in brightness in a top-down photo.
For each mapped outline the roof's pixels are fitted with four piecewise-constant models in the
outline's own box frame: one tone (flat), two tones split along the long axis (a gable, ridge along),
two tones split across (a gable, ridge across), four tones by nearest box side (a hip). The model with
the lowest penalised residual wins.

Truth for scoring: OpenStreetMap roof:shape tags (ODbL, (c) OpenStreetMap contributors), used here to
measure only; nothing from them is shipped. They come from the cache, or the Overpass server in OSDS_OVERPASS_URL. Photos: USDA NAIP through the USGS National Map image service (US public domain).

    python -I lab/roofs/sun_split.py fetch --data C:/aiwork/roofs-data --place seattle-wa
    python -I lab/roofs/sun_split.py score --data C:/aiwork/roofs-data --fit seattle-wa --test portland-or
"""
import argparse, io, json, math, os, sys, time, urllib.parse, urllib.request

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import overpass_server  # noqa: E402

UA = {"User-Agent": "OSDS roof lab study (+https://github.com/simcruisegame/osds)"}
Z, PX = 16, 1024
ORIGIN = 20037508.342789244
PLACES = {"seattle-wa": (47.675, -122.32), "portland-or": (45.52, -122.63), "austin-tx": (30.29, -97.73),
          "lincoln-ne": (40.80, -96.68), "gilbert-az": (33.3528, -111.7890), "ankeny-ia": (41.7318, -93.6001),
          "marietta-ga": (33.9526, -84.5499), "minneapolis-mn": (44.93, -93.27), "raleigh-nc": (35.80, -78.65),
          "sandiego-ca": (32.75, -117.13), "boston-ma": (42.31, -71.115), "denver-co": (39.74, -104.95)}
FORM = {"gabled": "gable", "hipped": "hip", "pyramidal": "hip", "half-hipped": "hip", "flat": "flat"}


def get(url, cache, data=None, tries=5):
    if os.path.exists(cache):
        with open(cache, "rb") as f:
            return f.read()
    err = None
    for k in range(tries):
        try:
            body = urllib.request.urlopen(urllib.request.Request(url, data=data, headers=UA), timeout=120).read()
            os.makedirs(os.path.dirname(cache), exist_ok=True)
            with open(cache, "wb") as f:
                f.write(body)
            time.sleep(0.5)  # polite: under 2 requests a second
            return body
        except Exception as e:  # noqa: BLE001
            err = e
            time.sleep(5 * (k + 1))
    raise RuntimeError(f"{url}: {err}")


def gpx(lat, lon):
    """Global pixel of a lat/lon at zoom Z with PX pixels a tile."""
    n = 2 ** Z * PX
    return (lon + 180) / 360 * n, (1 - math.asinh(math.tan(math.radians(lat))) / math.pi) / 2 * n


def tile(root, x, y):
    size = 2 * ORIGIN / 2 ** Z
    b = (x * size - ORIGIN, ORIGIN - (y + 1) * size, (x + 1) * size - ORIGIN, ORIGIN - y * size)
    # The NAIP image service, not the USGSImageryOnly basemap: the basemap is blurred to about 1.5 m here
    # and a house roof shows no slopes in it; NAIP is the 0.6 m source photo (and has a near-infrared band).
    url = ("https://imagery.nationalmap.gov/arcgis/rest/services/USGSNAIPImagery/ImageServer/exportImage?bbox="
           + ",".join("%.3f" % v for v in b) + f"&bboxSR=3857&imageSR=3857&size={PX},{PX}&format=png&f=image")
    return np.asarray(Image.open(io.BytesIO(get(url, os.path.join(root, "naip", f"{Z}-{x}-{y}.png")))).convert("RGB"))


def buildings(root, place, d=0.02):
    la, lo = PLACES[place]
    q = f'[out:json][timeout:90];way["building"]["roof:shape"]({la-d},{lo-d},{la+d},{lo+d});out tags geom;'
    cache = os.path.join(root, "osm", place + ".json")
    raw = get("" if os.path.exists(cache) else overpass_server.server(), cache,
              data=urllib.parse.urlencode({"data": q}).encode())
    out = []
    for e in json.loads(raw)["elements"]:
        form = FORM.get(e["tags"].get("roof:shape"))
        g = e.get("geometry")
        if form and g and len(g) >= 4:
            out.append({"id": e["id"], "form": form, "ring": [gpx(p["lat"], p["lon"]) for p in g[:-1]]})
    return out


def box_frame(ring):
    """The smallest box round the outline: centre, unit long axis u, half sizes (hu >= hv)."""
    p = np.asarray(ring, dtype=float)
    best = None
    for i in range(len(p)):
        e = p[(i + 1) % len(p)] - p[i]
        n = np.hypot(*e)
        if n < 1e-6:
            continue
        u = e / n
        v = np.array([-u[1], u[0]])
        a, b = p @ u, p @ v
        area = (a.max() - a.min()) * (b.max() - b.min())
        if best is None or area < best[0]:
            best = (area, u, v, a.min(), a.max(), b.min(), b.max())
    _, u, v, a0, a1, b0, b1 = best
    if a1 - a0 < b1 - b0:
        u, v, a0, a1, b0, b1 = v, -u, b0, b1, -a1, -a0
    c = u * (a0 + a1) / 2 + v * (b0 + b1) / 2
    return c, u, v, (a1 - a0) / 2, (b1 - b0) / 2


def features(root, b, cache):
    """Penalised fits of the four models to the roof's luminance. None when the roof is too small."""
    ring = np.asarray(b["ring"])
    x0, y0 = np.floor(ring.min(0)).astype(int) - 2
    x1, y1 = np.ceil(ring.max(0)).astype(int) + 2
    w, h = x1 - x0, y1 - y0
    img = np.zeros((h, w, 3), np.float32)
    for ty in range(y0 // PX, (y1 - 1) // PX + 1):
        for tx in range(x0 // PX, (x1 - 1) // PX + 1):
            if (tx, ty) not in cache:
                cache[(tx, ty)] = tile(root, tx, ty)
            t = cache[(tx, ty)]
            sx0, sy0 = max(x0, tx * PX), max(y0, ty * PX)
            sx1, sy1 = min(x1, (tx + 1) * PX), min(y1, (ty + 1) * PX)
            img[sy0 - y0:sy1 - y0, sx0 - x0:sx1 - x0] = t[sy0 - ty * PX:sy1 - ty * PX, sx0 - tx * PX:sx1 - tx * PX]
    m = Image.new("L", (w, h), 0)
    ImageDraw.Draw(m).polygon([(float(px - x0), float(py - y0)) for px, py in ring], fill=255)
    mask = np.asarray(m.filter(ImageFilter.MinFilter(3))) > 0  # one pixel in from the edge: no wall or ground mix
    c, u, v, hu, hv = box_frame(ring)
    mpp = 2 * ORIGIN / 2 ** Z / PX * math.cos(math.radians(PLACES[b["place"]][0]))
    if mask.sum() < 60 or 2 * hv * mpp < 5.0:
        return None
    yy, xx = np.nonzero(mask)
    lum = (img[yy, xx] @ np.array([0.2126, 0.7152, 0.0722], np.float32)).astype(np.float64)
    # Trees and their shadows over a roof: drop the darkest and brightest 3 %.
    lo, hi = np.percentile(lum, [3, 97])
    keep = (lum >= lo) & (lum <= hi)
    yy, xx, lum = yy[keep], xx[keep], lum[keep]
    pu = (xx + x0 + 0.5 - c[0]) * u[0] + (yy + y0 + 0.5 - c[1]) * u[1]
    pv = (xx + x0 + 0.5 - c[0]) * v[0] + (yy + y0 + 0.5 - c[1]) * v[1]

    def fit(labels, k):
        rss, means = 0.0, []
        for i in range(k):
            s = lum[labels == i]
            if len(s) < 8:
                return None, None
            means.append(s.mean())
            rss += ((s - s.mean()) ** 2).sum()
        return rss, means

    n = len(lum)
    rss0 = ((lum - lum.mean()) ** 2).sum()
    side = np.argmin(np.stack([hv - pv, hv + pv, hu - pu, hu + pu]), 0)  # nearest box side: 0,1 long slopes; 2,3 hip ends
    out = {"n": n, "sd": float(lum.std()), "aspect": float(hu / max(hv, 1e-6)), "fill": float(mask.sum() / max(4 * hu * hv, 1.0))}
    for name, labels, k in (("along", (pv > 0).astype(int), 2), ("across", (pu > 0).astype(int), 2), ("hip", side, 4)):
        rss, means = fit(labels, k)
        if rss is None:
            out[name] = 0.0
            out[name + "_d"] = 0.0
            continue
        out[name] = float(1.0 - rss / max(rss0, 1e-9))   # share of the roof's variance the model explains
        out[name + "_d"] = float(max(means) - min(means))  # tone step between facets, grey levels of 255
    if out["hip"] > 0:
        _, hm = fit(side, 4)
        out["hip_end_d"] = float(abs((hm[2] + hm[3]) / 2 - (hm[0] + hm[1]) / 2) + abs(hm[2] - hm[3]))
    else:
        out["hip_end_d"] = 0.0
    return out


def classify(f, t):
    """Flat when no model explains the roof; a hip when the end facets carry their own tone; else a gable."""
    best = max(f["along"], f["across"], f["hip"])
    if best < t["explain"] or max(f["along_d"], f["across_d"], f["hip_d"]) < t["step"]:
        return "flat"
    if f["hip"] - max(f["along"], f["across"]) > t["hip_gain"] and f["hip_end_d"] > t["hip_step"]:
        return "hip"
    return "gable"


def load(root, place):
    cache, rows = {}, []
    for b in buildings(root, place):
        b["place"] = place
        f = features(root, b, cache)
        if f:
            f["form"] = b["form"]
            rows.append(f)
        if len(cache) > 40:
            cache.clear()
    return rows


def accuracy(rows, t):
    """Mean of the per-form hit rates (forms are unbalanced), and the confusion counts."""
    conf = {a: {p: 0 for p in ("flat", "gable", "hip")} for a in ("flat", "gable", "hip")}
    for f in rows:
        conf[f["form"]][classify(f, t)] += 1
    rates = [conf[a][a] / sum(conf[a].values()) for a in conf if sum(conf[a].values())]
    return sum(rates) / len(rates), conf


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["fetch", "score"])
    ap.add_argument("--data", required=True)
    ap.add_argument("--place")
    ap.add_argument("--fit")
    ap.add_argument("--test")
    a = ap.parse_args()
    if a.cmd == "fetch":
        rows = load(a.data, a.place)
        with open(os.path.join(a.data, a.place + "-features.json"), "w") as f:
            json.dump(rows, f)
        print(a.place, len(rows), "roofs", {k: sum(r["form"] == k for r in rows) for k in ("flat", "gable", "hip")})
        return
    def read(p):
        with open(os.path.join(a.data, p + "-features.json")) as f:
            return json.load(f)
    fit_rows = [r for p in a.fit.split(",") for r in read(p)]
    best = None
    for explain in (0.03, 0.05, 0.08, 0.12, 0.16, 0.2):
        for step in (3, 5, 8, 12, 16):
            for hip_gain in (0.02, 0.05, 0.08, 0.12, 0.18):
                for hip_step in (4, 8, 12, 18, 26):
                    t = {"explain": explain, "step": step, "hip_gain": hip_gain, "hip_step": hip_step}
                    acc, _ = accuracy(fit_rows, t)
                    if best is None or acc > best[0]:
                        best = (acc, t)
    print("fit on", a.fit, "n", len(fit_rows), "balanced accuracy %.3f" % best[0], best[1])
    for p in a.test.split(","):
        rows = read(p)
        acc, conf = accuracy(rows, best[1])
        hits = sum(conf[k][k] for k in conf)
        print("test", p, "n", len(rows), "balanced %.3f" % acc, "plain %.3f" % (hits / max(len(rows), 1)))
        for k in conf:
            print("   true %-5s ->" % k, conf[k])


if __name__ == "__main__":
    main()

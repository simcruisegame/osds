"""Wall materials by state, age and use, counted from US government surveys (all public domain).

Writes Source/OSDS/Private/World/OsdsWallMixData.inl (read by OsdsWallMix.cpp). Inputs, downloaded by hand:
  recs  EIA Residential Energy Consumption Survey 2020, public microdata v7 (WALLTYPE, "major outside wall material")
        https://www.eia.gov/consumption/residential/data/2020/csv/recs2020_public_v7.csv
  cbecs EIA Commercial Buildings Energy Consumption Survey 2018, public microdata (WLCNS, "wall construction material")
        https://www.eia.gov/consumption/commercial/data/2018/xls/cbecs2018_final_public.csv
  shp   Census cartographic boundary file, states, 1:20,000,000 (cb_2020_us_state_20m.shp and .dbf beside it)
        https://www2.census.gov/geo/tiger/GENZ2020/shp/cb_2020_us_state_20m.zip

python -I make_wall_mix.py recs.csv cbecs.csv cb_2020_us_state_20m.shp ../../Source/OSDS/Private/World/OsdsWallMixData.inl

The surveys are samples: a state has 110 or more homes, one state and age sometimes under 10. Each share is therefore pulled
toward the state's own total times its division's trend with age (weight 40 homes, estimate).
"""
import collections
import csv
import struct
import sys

HOME_K, WORK_K = 40.0, 60.0
KINDS = 6  # homes: brick, wood, siding, stucco, stone, block
HOME = {1: 0, 2: 1, 3: 2, 5: 2, 4: 3, 6: 4, 7: 5}  # RECS 5 composition shingle counts as siding
WORK = {1: 0, 2: 1, 3: 2, 4: 3, 5: 4, 6: 5, 7: 5}  # CBECS: brick/stone/stucco, precast, block or poured, siding, sheet metal, glass
USES = ["office", "shop", "ware", "lodging", "other"]
PBA = {2: 0, 23: 1, 24: 1, 25: 1, 15: 1, 6: 1, 5: 2, 11: 2, 18: 3}


def num(x):
    try:
        return int(float(x))
    except ValueError:
        return None


def home_era(y):
    return 0 if y == 1 else 1 if y <= 4 else 2  # before 1950, 1950-1979, 1980 on


def work_era(y):
    return 0 if y <= 3 else 1 if y <= 5 else 2  # before 1960, 1960-1979, 1980 on


class Shares:
    def __init__(self):
        self.w = collections.defaultdict(lambda: [0.0] * KINDS)
        self.n = collections.Counter()

    def add(self, key, kind, weight):
        self.w[key][kind] += weight
        self.n[key] += 1

    def get(self, key):
        row = self.w[key]
        s = sum(row)
        return [v / s for v in row] if s > 0 else [0.0] * KINDS


def pull(own, n, prior, k):
    out = [(n * a + k * b) / (n + k) for a, b in zip(own, prior)]
    s = sum(out) or 1.0
    return [v / s for v in out]


def homes(path):
    s, div = Shares(), {}
    mob = Shares()
    for r in csv.DictReader(open(path, encoding="latin-1")):
        kind = HOME.get(num(r["WALLTYPE"]))
        if kind is None:
            continue
        st, era, g = r["state_postal"].strip(), home_era(num(r["YEARMADERANGE"])), float(r["NWEIGHT"])
        div[st] = r["DIVISION"].strip()
        t = num(r["TYPEHUQ"])
        if t == 1:
            mob.add("US", kind, g)
            continue
        t = 0 if t in (2, 3) else 1
        areas = [st]
        if st == "CA":  # the marine coast (IECC 3C, 4C: the Bay Area to Santa Barbara) builds in wood, the rest in stucco
            areas.append("C1" if r["IECC_climate_code"].strip() in ("3C", "4C") else "C2")
        for a in areas + [div[st], "US"]:
            s.add((a, t, era), kind, g)
            s.add((a, t, 3), kind, g)
    div["C1"] = div["C2"] = "Pacific"
    states = sorted(x for x in div if x not in ("CA", "C1", "C2")) + ["C1", "C2"]
    out = {}
    for a in states:
        for t in (0, 1):
            d = "CA" if a in ("C1", "C2") else div[a]
            whole = pull(s.get((a, t, 3)), s.n[(a, t, 3)], s.get((d, t, 3)), HOME_K)
            for era in range(3):
                d0, d1 = s.get((d, t, 3)), s.get((d, t, era))
                trend = [whole[k] * min(max((d1[k] + 0.01) / (d0[k] + 0.01), 0.2), 5.0) for k in range(KINDS)]
                ts = sum(trend)
                out[(a, t, era)] = pull(s.get((a, t, era)), s.n[(a, t, era)], [v / ts for v in trend], HOME_K)
            out[(a, t, 3)] = whole
    return states, out, mob.get("US"), div


def works(path):
    s = Shares()
    for r in csv.DictReader(open(path, encoding="latin-1")):
        kind = WORK.get(num(r["WLCNS"]))
        if kind is None:
            continue
        g, era, d = float(r["FINALWT"]), work_era(num(r["YRCONC"])), num(r["CENDIV"])
        u = PBA.get(num(r["PBA"]), 4)
        for e in (era, 3):
            s.add((d, u, e), kind, g)
            s.add(("US", u, e), kind, g)
            if num(r["NFLOOR"]) >= 6:
                s.add(("TALL", 0, e), kind, g)
    out = {}
    for d in range(1, 10):
        for u in range(5):
            for e in range(4):
                a, b, c = s.get(("US", u, e)), s.get((d, u, 3)), s.get(("US", u, 3))
                prior = [a[k] * min(max((b[k] + 0.02) / (c[k] + 0.02), 0.33), 3.0) for k in range(KINDS)]
                ps = sum(prior)
                out[(d, u, e)] = pull(s.get((d, u, e)), s.n[(d, u, e)], [v / ps for v in prior], WORK_K)
    return out, [s.get(("TALL", 0, e)) for e in range(4)], [s.n[("TALL", 0, e)] for e in range(4)]


def read_shapes(shp):
    raw, dbf = open(shp, "rb").read(), open(shp[:-3] + "dbf", "rb").read()
    nrec, hlen, rlen = struct.unpack("<IHH", dbf[4:12])
    fields, at, off = {}, 32, 1
    while dbf[at] != 0x0D:
        name, ln = dbf[at:at + 11].split(b"\0")[0].decode(), dbf[at + 16]
        fields[name] = (off, ln)
        off += ln
        at += 32
    o, ln = fields["STUSPS"]
    names = [dbf[hlen + i * rlen + o:hlen + i * rlen + o + ln].decode().strip() for i in range(nrec)]
    shapes, p = [], 100
    while p < len(raw):
        size = struct.unpack(">ii", raw[p:p + 8])[1] * 2
        rec = raw[p + 8:p + 8 + size]
        parts, pts = struct.unpack("<ii", rec[36:44])
        starts = list(struct.unpack(f"<{parts}i", rec[44:44 + 4 * parts])) + [pts]
        xy = struct.unpack(f"<{2 * pts}d", rec[44 + 4 * parts:44 + 4 * parts + 16 * pts])
        shapes.append([[(xy[2 * i], xy[2 * i + 1]) for i in range(starts[k], starts[k + 1])] for k in range(parts)])
        p += 8 + size
    return dict(zip(names, shapes))


def inside(rings, x, y):
    hit = False
    for r in rings:
        for (x0, y0), (x1, y1) in zip(r, r[1:]):
            if (y0 > y) != (y1 > y) and x < (x1 - x0) * (y - y0) / (y1 - y0) + x0:
                hit = not hit
    return hit


LAT0, LON0, STEP, ROWS, COLS = 24.25, -125.0, 0.25, 102, 234


def grid(shapes, states):
    lower = {k: v for k, v in shapes.items() if k not in ("AK", "HI", "PR")}
    boxes = {k: (min(x for r in v for x, _ in r), max(x for r in v for x, _ in r), min(y for r in v for _, y in r), max(y for r in v for _, y in r)) for k, v in lower.items()}
    g = [[None] * COLS for _ in range(ROWS)]
    for i in range(ROWS):
        for j in range(COLS):
            x, y = LON0 + (j + 0.5) * STEP, LAT0 + (i + 0.5) * STEP
            for k, rings in lower.items():
                b = boxes[k]
                if b[0] <= x <= b[1] and b[2] <= y <= b[3] and inside(rings, x, y):
                    g[i][j] = k
                    break
    g[int((38.9 - LAT0) / STEP)][int((-77.03 - LON0) / STEP)] = "DC"  # smaller than a cell
    while any(c is None for r in g for c in r):  # water and abroad: the nearest state
        new = [r[:] for r in g]
        for i in range(ROWS):
            for j in range(COLS):
                if g[i][j] is None:
                    near = [g[a][b] for a in range(max(i - 1, 0), min(i + 2, ROWS)) for b in range(max(j - 1, 0), min(j + 2, COLS)) if g[a][b]]
                    if near:
                        new[i][j] = collections.Counter(near).most_common(1)[0][0]
        g = new
    rows = []
    for r in g:
        s, j = "", 0
        while j < COLS:
            k = j
            while k < COLS and r[k] == r[j]:
                k += 1
            s += r[j] + str(k - j)
            j = k
        rows.append(s)
    return rows


DIV = {"New England": 1, "Middle Atlantic": 2, "East North Central": 3, "West North Central": 4, "South Atlantic": 5, "East South Central": 6,
       "West South Central": 7, "Mountain North": 8, "Mountain South": 8, "Pacific": 9}


def ints(v):
    return ",".join(str(int(round(x * 100))) for x in v)


def main():
    recs, cbecs, shp, out = sys.argv[1:5]
    states, h, mob, div = homes(recs)
    w, tall, talln = works(cbecs)
    L = ["// Made by lab/wall-mix/make_wall_mix.py from EIA RECS 2020, EIA CBECS 2018 and Census state outlines (public domain). Do not edit.",
         "// Homes, in hundredths: brick, wood, siding, stucco, stone, concrete block; one row per age (before 1950, 1950-1979, 1980 on, any).",
         "struct FHomeRow { const TCHAR* State; uint8 Division; uint8 House[4][6]; uint8 Flats[4][6]; };",
         "static const FHomeRow HomeRows[] = {"]
    for a in states:
        L.append("\t{ TEXT(\"%s\"), %d, { %s }, { %s } }," % (a, DIV[div[a]], ", ".join("{" + ints(h[(a, 0, e)]) + "}" for e in range(4)), ", ".join("{" + ints(h[(a, 1, e)]) + "}" for e in range(4))))
    L += ["};", "static const uint8 MobileRow[6] = { %s };" % ints(mob),
          "// Other buildings, [division - 1][office, shop, warehouse, lodging, other][age: before 1960, 1960-1979, 1980 on, any]:",
          "// brick/stone/stucco, precast concrete, block or poured concrete, siding, sheet metal, glass.",
          "static const uint8 WorkRows[9][5][4][6] = {"]
    for d in range(1, 10):
        L.append("\t{ " + ", ".join("{ " + ", ".join("{" + ints(w[(d, u, e)]) + "}" for e in range(4)) + " }" for u in range(5)) + " },")
    L += ["};", "// Six floors and more, the whole country (%s buildings sampled)." % "/".join(map(str, talln)),
          "static const uint8 TallRows[4][6] = { %s };" % ", ".join("{" + ints(t) + "}" for t in tall),
          "// The state under each %.2f degree cell, south to north from %.2f N, each row west to east from %.0f: state and run length." % (STEP, LAT0, LON0),
          "static constexpr double GridLat0 = %.2f, GridLon0 = %.1f, GridStep = %.2f;" % (LAT0, LON0, STEP),
          "static constexpr int32 GridCols = %d;" % COLS, "static const ANSICHAR* const GridRows[] = {"]
    L += ['\t"%s",' % r for r in grid(read_shapes(shp), states)]
    L.append("};")
    open(out, "w", newline="\n", encoding="utf-8").write("\n".join(L) + "\n")
    for a in ("C1", "C2", "GA", "AZ", "OH", "NY", "NE"):
        print(a, [ints(h[(a, 0, e)]) for e in range(4)], "flats", [ints(h[(a, 1, e)]) for e in range(4)])
    print("tall", talln, [ints(t) for t in tall])


main()

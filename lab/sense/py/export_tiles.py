"""Writes 40 saved zoom-16 tiles as plain text for the lot audit (sense_audit.cpp): the shared contract, part 7.

  set OSDS_SENSE_WORK=<scratch folder>
  python lab/sense/py/export_tiles.py [out folder, default OSDS_SENSE_WORK/../sense-tiles]

Map data stays out of git. Road half widths are the game's own class widths (helper/road-widths.mjs) over two: estimates
by class, not mapped. Roads and water reach a little past the tile's edge (up to 8 % of its side, as the saved map has them).
"""
import json, os, sys
import pack, tiles

# name: tile, metro, what it is. At most 3 a metro.
PICK = {
    'richmond_old_a': (18674, 25376, 'richmond', 'old city streets, houses close together'), 'richmond_old_b': (18671, 25375, 'richmond', 'old city streets'), 'richmond_suburb': (18634, 25407, 'richmond', 'newer suburb'),
    'portland_a': (10443, 23445, 'portland_or', 'pre-war street grid'), 'portland_b': (10441, 23443, 'portland_or', 'pre-war street grid'),
    'cheyenne_a': (13690, 24536, 'cheyenne', 'plains city, post-war houses'), 'cheyenne_b': (13684, 24537, 'cheyenne', 'plains city, old grid'),
    'indianapolis_a': (17067, 24861, 'indianapolis', 'old Midwest street with alleys'), 'indianapolis_b': (17070, 24856, 'indianapolis', 'post-war houses'),
    'austin_new': (14993, 27004, 'austin', 'new suburb'), 'austin_old': (14972, 26980, 'austin', 'old grid'),
    'kansas_town': (14785, 25192, 'great_bend', 'small town grid'),
    'miami_beach': (18179, 27906, 'miami', 'Florida, apartments and houses'), 'miami_city': (18168, 27905, 'miami', 'Florida, old city lots'), 'miami_islands': (18174, 27907, 'miami', 'Florida, homes on the water'),
    'chicago_rows': (16817, 24363, 'chicago', 'row houses by towers'), 'chicago_downtown': (16815, 24353, 'chicago', 'downtown'),
    'georgia_suburb_a': (17375, 26188, 'atlanta', 'suburb'), 'georgia_suburb_b': (17372, 26189, 'atlanta', 'suburb, larger lots'),
    'daytona_a': (18014, 27206, 'daytona', 'Florida, post-war houses'), 'daytona_b': (18011, 27215, 'daytona', 'Florida, newer suburb'),
    'rawlins': (13246, 24379, 'rawlins', 'high desert town'), 'iowa_town': (15853, 24472, 'iowa', 'small town'),
    'nashville_a': (16968, 25702, 'nashville', 'old grid with new infill'), 'nashville_downtown': (16970, 25698, 'nashville', 'downtown edge'),
    'bristol_a': (17788, 25617, 'bristol', 'hilly suburb'), 'bristol_b': (17795, 25615, 'bristol', 'hilly'),
    'sedona_a': (12422, 26006, 'sedona', 'desert, large lots'), 'sedona_b': (12420, 26006, 'sedona', 'desert, large lots'),
    'maine_town': (20351, 23732, 'bar_harbor', 'New England town'), 'maine_edge': (20352, 23732, 'bar_harbor', 'New England town edge'),
    'ohio_suburb': (17676, 24758, 'columbus', 'new suburb'), 'new_york': (19297, 24643, 'new_york', 'row houses, Brooklyn'),
    'telluride': (13141, 25293, 'telluride', 'steep mountain town'), 'wisconsin_rural': (16745, 23883, 'wisconsin', 'rural'),
    'monterey_hills': (10606, 25607, 'monterey', 'hills, very large lots'), 'florida_keys': (18071, 28093, 'florida_keys', 'homes on canals'),
    'hudson_valley': (19296, 24464, 'hudson_valley', 'hills, suburb'), 'new_hampshire': (19762, 23990, 'new_hampshire', 'rural New England'), 'virginia_town': (18228, 25595, 'martinsville', 'small southern town')}
SKIPPED = 'no saved buildings for Phoenix, Los Angeles, New Orleans, Texas cities other than Austin, Alaska; Las Vegas and Hawaii have a few buildings only'


def points(q):
    return ';'.join('%.2f,%.2f' % (x + 0.0, y + 0.0) for x, y in q)


def region_facts(lat, lon):
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', 'data', 'knowledge', 'place-graph.json')
    with open(root, encoding='utf-8') as f:
        graph = json.load(f)
    out = {}
    for r in graph['regions']:
        a, b, c, d = r['box']
        if a <= lat <= c and b <= lon <= d:
            for k, v in r['facts'].items():
                out[k] = max(out.get(k, 0), v)
    out[pack.area_fact(lat, lon)] = 1
    return out


def write(name, t, metro, folder):
    region = tiles.census_region(t['lat'], t['lon'])
    L = ['\t'.join(['TILE', '16', str(t['x']), str(t['y']), '%.6f' % t['lat'], '%.6f' % t['lon'], '%.4f' % t['side'], metro, region])]
    L += ['FACT\t%s\t%g' % f for f in sorted(region_facts(t['lat'], t['lon']).items())]
    for i, b in enumerate(t['b']):
        L.append('\t'.join(['B', str(i), '%.2f' % b['minh'], '%.2f' % b['h'], str(b['floors']), b['cls'] or '-', b['roof'] or '-', points(b['ring'])]))
    for i, (c, half, service, q) in enumerate(t['roads']):
        L.append('\t'.join(['S', str(i), c, '%.2f' % half, str(service), points(q)]))
    for i, q in enumerate(t['water']):
        L.append('W\t%d\t%s' % (i, points(q)))
    for i, (k, q) in enumerate(t['lines']):
        L.append('M\t%d\t%s\t%s' % (i, k, points(q)))
    with open(os.path.join(folder, name + '.tsv'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(L) + '\n')
    return region


def main():
    folder = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.environ['OSDS_SENSE_WORK'], '..', 'sense-tiles')
    os.makedirs(folder, exist_ok=True)
    T, per = tiles.cached(), {}
    group = tiles.metros(T)
    for name, (x, y, metro, what) in PICK.items():
        t = T[x, y]
        g = per.setdefault(group[x, y], [])
        g.append(name)
        if len(g) > 3:
            raise SystemExit('more than 3 tiles in ' + metro)
        r = write(name, t, metro, folder)
        homes = sum(60 <= b['area'] <= 600 for b in t['b'])
        print('%-20s %-10s %4d buildings, %4d of 60-600 m2, %3d roads, %2d water, %2d mapped lines%s  %s' % (name, r, len(t['b']), homes, len(t['roads']), len(t['water']), len(t['lines']), '' if t['has_base'] else ' (fence data not kept)', what))
    print(len(PICK), 'tiles in', os.path.abspath(folder))
    print('missing:', SKIPPED)


if __name__ == '__main__':
    main()

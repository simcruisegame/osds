"""Reads the saved map files of the game: vector tiles (MVT) and the kept pieces of a PMTiles archive. READ ONLY."""
import gzip, math, os, struct

CACHE = os.environ.get('OSDS_MAP_CACHE') or os.path.join(os.environ.get('LOCALAPPDATA', ''), 'OSDS', 'map-cache')


def varint(b, i):
    n = s = 0
    while True:
        c = b[i]
        i += 1
        n |= (c & 127) << s
        if c < 128:
            return n, i
        s += 7


def fields(b, i, e):
    while i < e:
        k, i = varint(b, i)
        w = k & 7
        if w == 0:
            v, i = varint(b, i)
        elif w == 2:
            l, i = varint(b, i)
            v = (i, i + l)
            i += l
        elif w == 5:
            v = struct.unpack_from('<f', b, i)[0]
            i += 4
        elif w == 1:
            v = struct.unpack_from('<d', b, i)[0]
            i += 8
        else:
            raise ValueError('wire type %d' % w)
        yield k >> 3, v


def value(b, s, e):
    for f, v in fields(b, s, e):
        if f == 1:
            return b[v[0]:v[1]].decode('utf8', 'replace')
        if f in (2, 3):
            return round(v, 4)
        if f in (4, 5):
            return v
        if f == 6:
            return (v >> 1) ^ -(v & 1)
        if f == 7:
            return bool(v)


def packed(b, s, e):
    out = []
    while s < e:
        v, s = varint(b, s)
        out.append(v)
    return out


def geometry(g):
    x = y = i = 0
    parts, cur = [], None
    while i < len(g):
        c, n = g[i] & 7, g[i] >> 3
        i += 1
        if c == 7:
            continue
        for _ in range(n):
            a, d = g[i], g[i + 1]
            i += 2
            x += (a >> 1) ^ -(a & 1)
            y += (d >> 1) ^ -(d & 1)
            if c == 1:
                cur = []
                parts.append(cur)
            cur.append((x, y))
    return parts


def layers(b, want=None):
    """{layer: (extent, [(type, properties, parts)])}"""
    if b[:2] == b'\x1f\x8b':
        b = gzip.decompress(b)
    out = {}
    for f, v in fields(b, 0, len(b)):
        if f != 3:
            continue
        name, extent, keys, vals, feats = None, 4096, [], [], []
        for g, w in fields(b, *v):
            if g == 1:
                name = b[w[0]:w[1]].decode()
            elif g == 2:
                feats.append(w)
            elif g == 3:
                keys.append(b[w[0]:w[1]].decode())
            elif g == 4:
                vals.append(value(b, *w))
            elif g == 5:
                extent = w
        if want and name not in want:
            continue
        rows = []
        for w in feats:
            t, tags, geom = 0, [], []
            for g, z in fields(b, *w):
                if g == 2:
                    tags = packed(b, *z)
                elif g == 3:
                    t = z
                elif g == 4:
                    geom = packed(b, *z)
            rows.append((t, {keys[tags[i]]: vals[tags[i + 1]] for i in range(0, len(tags) - 1, 2)}, geometry(geom)))
        out[name] = (extent, rows)
    return out


def tile_of(d):
    """PMTiles id to z, x, y."""
    acc = z = 0
    while acc + 4 ** z <= d:
        acc += 4 ** z
        z += 1
    p, x, y, s = d - acc, 0, 0, 1
    while s < 2 ** z:
        rx = 1 & (p // 2)
        ry = 1 & (p ^ rx)
        if ry == 0:
            if rx:
                x, y = s - 1 - x, s - 1 - y
            x, y = y, x
        x += s * rx
        y += s * ry
        p //= 4
        s *= 2
    return z, x, y


def directory(b):
    n, i = varint(b, 0)
    ids, run, length, at, a = [], [], [], [], 0
    for _ in range(n):
        v, i = varint(b, i)
        a += v
        ids.append(a)
    for _ in range(n):
        v, i = varint(b, i)
        run.append(v)
    for _ in range(n):
        v, i = varint(b, i)
        length.append(v)
    for k in range(n):
        v, i = varint(b, i)
        at.append(at[k - 1] + length[k - 1] if v == 0 and k else v - 1)
    return list(zip(ids, run, length, at))


def slurp(name):
    with open(os.path.join(CACHE, name), 'rb') as f:
        return f.read()


def archive(prefix):
    """{(z, x, y): file name} for the tiles of a PMTiles archive whose byte ranges the game kept."""
    parts = {}
    with os.scandir(CACHE) as it:
        for e in it:
            if e.name.startswith(prefix + '2') and e.name.count('-') == prefix.count('-') + 4:
                a = e.name.rsplit('-', 2)
                parts[int(a[1])] = (int(a[2]), e.name)
    head = slurp(parts[0][1])
    word = lambda i: struct.unpack_from('<Q', head, i)[0]
    plain = lambda b: gzip.decompress(b) if head[97] == 2 else b
    tiles = {}

    def walk(b):
        for i, run, length, at in directory(plain(b)):
            q = (word(40) if run == 0 else word(56)) + at
            if q in parts and parts[q][0] == length:
                if run == 0:
                    walk(slurp(parts[q][1]))
                else:
                    tiles[tile_of(i)] = parts[q][1]
    walk(head[word(8):word(8) + word(16)])
    return tiles


def lat_lon(z, x, y):
    n = 2 ** z
    return math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * y / n)))), x / n * 360 - 180

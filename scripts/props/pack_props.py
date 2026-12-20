"""Packs scanned models (Poly Haven, CC0) as small .glb files for data/art/props.
One mesh, metres, +Y up, foot at the origin, front to +X; maps 512 px; see-through parts left out.
  python scripts/props/pack_props.py <source folder> <output folder> [contact sheet.png]"""
import sys, os, json, struct, math
import numpy as np, cv2

# id -> (turn about the upright axis in degrees that brings its front to +X)
MODELS = {k: 90 for k in """Rockingchair_01 plastic_monobloc_chair_01 outdoor_table_chair_set_01 painted_wooden_bench planter_box_01
planter_box_02 planter_box_03 planter_pot_clay exterior_aircon_unit metal_trash_can propane_tank portable_generator old_tyre covered_car
utility_box_01 utility_box_02 wooden_picnic_table wine_barrel_01 Barrel_01 wooden_crate_01 plastic_crate_01 power_box_01 tree_stump_01
concrete_cat_statue compost_bag_02 standing_chalkboard_01 garden_hose_wall_mounted_01 garden_gnome potted_plant_02""".split()}
PX = 512
TYPES = {5121: np.uint8, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
WIDTH = {'SCALAR': 1, 'VEC2': 2, 'VEC3': 3, 'VEC4': 4}

def node_matrix(n):
    if 'matrix' in n: return np.array(n['matrix'], float).reshape(4, 4).T
    m = np.eye(4)
    x, y, z, w = n.get('rotation', [0, 0, 0, 1])
    m[:3, :3] = np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)], [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)], [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]]) @ np.diag(n.get('scale', [1, 1, 1]))
    m[:3, 3] = n.get('translation', [0, 0, 0])
    return m

def load(folder, name):
    g = json.load(open(os.path.join(folder, name + '.gltf'), encoding='utf8'))
    bufs = [open(os.path.join(folder, b['uri']), 'rb').read() for b in g['buffers']]
    def acc(i):
        a = g['accessors'][i]; v = g['bufferViews'][a['bufferView']]; t = TYPES[a['componentType']]; w = WIDTH[a['type']]
        o = v.get('byteOffset', 0) + a.get('byteOffset', 0); s = v.get('byteStride', 0) or w * t().itemsize
        raw = np.frombuffer(bufs[v['buffer']], np.uint8, count=s * (a['count'] - 1) + w * t().itemsize, offset=o)
        if s == w * t().itemsize: return raw.view(t).reshape(-1, w)
        return np.stack([raw[k * s:k * s + w * t().itemsize].view(t) for k in range(a['count'])])
    parts = {}
    def walk(i, m):
        n = g['nodes'][i]; m = m @ node_matrix(n)
        if 'mesh' in n:
            for p in g['meshes'][n['mesh']]['primitives']:
                mat = p.get('material', 0)
                if g['materials'][mat].get('alphaMode') == 'BLEND': continue
                at = p['attributes']; pos = acc(at['POSITION']) @ m[:3, :3].T + m[:3, 3]
                nor = acc(at['NORMAL']) @ np.linalg.inv(m[:3, :3]); nor = nor / np.maximum(np.linalg.norm(nor, axis=1, keepdims=True), 1e-9)
                parts.setdefault(mat, []).append((pos, nor, acc(at['TEXCOORD_0']).astype(np.float32), acc(p['indices']).reshape(-1).astype(np.uint32)))
        for c in n.get('children', []): walk(c, m)
    for r in g['scenes'][g.get('scene', 0)]['nodes']: walk(r, np.eye(4))
    out = []
    for mat, ps in parts.items():
        base = 0; P, N, U, I = [], [], [], []
        for a, b, c, d in ps: P.append(a); N.append(b); U.append(c); I.append(d + base); base += len(a)
        M = g['materials'][mat]; pbr = M.get('pbrMetallicRoughness', {})
        def img(ref):
            if not ref: return None
            return cv2.imread(os.path.join(folder, g['images'][g['textures'][ref['index']]['source']]['uri']))
        out.append(dict(name=M['name'], P=np.concatenate(P), N=np.concatenate(N), U=np.concatenate(U), I=np.concatenate(I), mask=M.get('alphaMode') == 'MASK',
            base=img(pbr.get('baseColorTexture')), orm=img(pbr.get('metallicRoughnessTexture')), nor=img(M.get('normalTexture'))))
    return out

def place(parts, deg):
    a = math.radians(deg); R = np.array([[math.cos(a), 0, math.sin(a)], [0, 1, 0], [-math.sin(a), 0, math.cos(a)]])
    for p in parts: p['P'] = p['P'] @ R.T; p['N'] = p['N'] @ R.T
    A = np.concatenate([p['P'] for p in parts]); lo, hi = A.min(0), A.max(0)
    for p in parts: p['P'] = p['P'] - [(lo[0] + hi[0]) / 2, lo[1], (lo[2] + hi[2]) / 2]
    return hi - lo

def write(parts, path, title):
    blob = bytearray(); views = []; accs = []; images = []; mats = []; prims = []
    def view(b):
        while len(blob) % 4: blob.append(0)
        views.append({'buffer': 0, 'byteOffset': len(blob), 'byteLength': len(b)}); blob.extend(b); return len(views) - 1
    def acc(a, ty, ct, mm=False):
        e = {'bufferView': view(a.tobytes()), 'componentType': ct, 'count': len(a), 'type': ty}
        if mm: e['min'] = a.min(0).tolist(); e['max'] = a.max(0).tolist()
        accs.append(e); return len(accs) - 1
    def tex(im, q):
        s = min(1.0, PX / max(im.shape[:2])); im = cv2.resize(im, None, fx=s, fy=s, interpolation=cv2.INTER_AREA) if s < 1 else im
        images.append({'mimeType': 'image/jpeg', 'bufferView': view(cv2.imencode('.jpg', im, [cv2.IMWRITE_JPEG_QUALITY, q])[1].tobytes())}); return {'index': len(images) - 1}
    for p in parts:
        m = {'name': p['name'], 'pbrMetallicRoughness': {}}
        if p['base'] is not None: m['pbrMetallicRoughness']['baseColorTexture'] = tex(p['base'], 88)
        if p['orm'] is not None: m['pbrMetallicRoughness']['metallicRoughnessTexture'] = m['occlusionTexture'] = tex(p['orm'], 85)
        if p['nor'] is not None: m['normalTexture'] = tex(p['nor'], 90)
        mats.append(m)
        prims.append({'attributes': {'POSITION': acc(p['P'].astype(np.float32), 'VEC3', 5126, True), 'NORMAL': acc(p['N'].astype(np.float32), 'VEC3', 5126), 'TEXCOORD_0': acc(p['U'], 'VEC2', 5126)},
            'indices': acc(p['I'].reshape(-1, 1), 'SCALAR', 5125), 'material': len(mats) - 1})
    while len(blob) % 4: blob.append(0)
    g = {'asset': {'version': '2.0', 'generator': 'OSDS pack_props.py', 'extras': {'title': title, 'author': 'Poly Haven', 'license': 'CC0-1.0', 'source': 'https://polyhaven.com/a/' + title}},
        'scene': 0, 'scenes': [{'nodes': [0]}], 'nodes': [{'mesh': 0, 'name': title}], 'meshes': [{'name': title, 'primitives': prims}], 'materials': mats,
        'textures': [{'source': i} for i in range(len(images))], 'images': images, 'accessors': accs, 'bufferViews': views, 'buffers': [{'byteLength': len(blob)}]}
    j = json.dumps(g, separators=(',', ':')).encode(); j += b' ' * (-len(j) % 4)
    open(path, 'wb').write(struct.pack('<4sII', b'glTF', 2, 28 + len(j) + len(blob)) + struct.pack('<I4s', len(j), b'JSON') + j + struct.pack('<I4s', len(blob), b'BIN\0') + bytes(blob))

def picture(parts, dims, px=300):
    """Seen from the front (+X), 25 degrees to one side and a little above."""
    a, e = math.radians(25), math.radians(18); f = np.array([math.cos(a) * math.cos(e), math.sin(e), math.sin(a) * math.cos(e)])
    r = np.cross([0, 1, 0], f); r /= np.linalg.norm(r); u = np.cross(f, r); s = px * 0.8 / np.linalg.norm(dims)
    img = np.full((px, px, 3), 205, np.uint8); zb = np.full((px, px), -1e9); L = np.array([0.6, 0.7, 0.35]); L = L / np.linalg.norm(L)
    for p in parts:
        Q = p['P'] - [0, dims[1] / 2, 0]; x = px / 2 + Q @ r * s; y = px / 2 - Q @ u * s; z = Q @ f; T = p['I'].reshape(-1, 3)
        b = p['base'] if p['base'] is not None else np.full((2, 2, 3), 128, np.uint8)
        for t in T:
            X, Y = x[t], y[t]; x0, x1, y0, y1 = int(max(X.min(), 0)), int(min(X.max() + 1, px - 1)), int(max(Y.min(), 0)), int(min(Y.max() + 1, px - 1))
            d = (X[1]-X[0])*(Y[2]-Y[0]) - (X[2]-X[0])*(Y[1]-Y[0])
            if abs(d) < 1e-9 or x1 < x0 or y1 < y0: continue
            gx, gy = np.meshgrid(np.arange(x0, x1 + 1), np.arange(y0, y1 + 1))
            w1 = ((gx-X[0])*(Y[2]-Y[0]) - (X[2]-X[0])*(gy-Y[0])) / d; w2 = ((X[1]-X[0])*(gy-Y[0]) - (gx-X[0])*(Y[1]-Y[0])) / d; w0 = 1 - w1 - w2
            zz = w0*z[t[0]] + w1*z[t[1]] + w2*z[t[2]]; ok = (w0 >= -.01) & (w1 >= -.01) & (w2 >= -.01) & (zz > zb[y0:y1+1, x0:x1+1])
            if not ok.any(): continue
            uv = p['U'][t].mean(0) % 1; c = b[int(uv[1] * (b.shape[0]-1)), int(uv[0] * (b.shape[1]-1))]
            c = c * (0.45 + 0.65 * max(0, float(p['N'][t].mean(0) @ L)))
            zb[y0:y1+1, x0:x1+1][ok] = zz[ok]; img[y0:y1+1, x0:x1+1][ok] = np.clip(c, 0, 255)
    return img

if __name__ == '__main__':
    src, dst = sys.argv[1:3]; os.makedirs(dst, exist_ok=True); tiles = []
    for k, deg in MODELS.items():
        parts = load(os.path.join(src, k), k); dims = place(parts, deg); tri = sum(len(p['I']) for p in parts) // 3
        path = os.path.join(dst, k.lower() + '.glb'); write(parts, path, k)
        print(f"{k:30s} {tri:6d} tri  {dims[0]:.2f} deep {dims[2]:.2f} wide {dims[1]:.2f} high  {os.path.getsize(path)//1024} KB")
        if len(sys.argv) > 3:
            im = picture(parts, dims); cv2.putText(im, f"{k[:26]}", (6, 16), cv2.FONT_HERSHEY_SIMPLEX, 0.45, (0, 0, 0), 1); tiles.append(im)
    if tiles:
        while len(tiles) % 6: tiles.append(np.full_like(tiles[0], 205))
        cv2.imwrite(sys.argv[3], np.vstack([np.hstack(tiles[i:i + 6]) for i in range(0, len(tiles), 6)]))

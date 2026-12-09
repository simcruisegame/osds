// Split the fitted model into its parts (body and four wheels) and role
// materials, reduce the triangle count, and write a glTF with outside files
// (body.gltf, body.bin, textures): the game's loader on main reads images from
// files, not from inside a .glb.
import { Document } from '@gltf-transform/core';
import { MeshoptSimplifier } from 'meshoptimizer';
import { encode as encodePng } from 'fast-png';
import { decodeImage, makeIO } from './load.mjs';
import { ROLES, R, PART_NAMES } from './fit.mjs';

const TEXTURED = new Set([R.authored, R.lamp_rear, R.lamp_front, R.lamp_amber]);
const MAX_TEX = 2048;

function srgbToLinear(c) {
  return c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
}
export function hexToLinear(hex) {
  return [1, 3, 5].map((i) => srgbToLinear(parseInt(hex.slice(i, i + 2), 16) / 255));
}

/** Halve an RGBA8 image until both sides fit in MAX_TEX; returns PNG bytes, or the original. */
function fitTexture(tex) {
  if (!tex) return null;
  const img = tex.decoded || decodeImage(tex.bytes, tex.mime);
  if (!img || (img.width <= MAX_TEX && img.height <= MAX_TEX)) return { bytes: tex.bytes, mime: tex.mime, w: img?.width, h: img?.height };
  let { width: w, height: h, data } = img;
  while (w > MAX_TEX || h > MAX_TEX) {
    const nw = w >> 1, nh = h >> 1, next = new Uint8Array(nw * nh * 4);
    for (let y = 0; y < nh; y++)
      for (let x = 0; x < nw; x++)
        for (let c = 0; c < 4; c++) {
          const i = (k, l) => data[((y * 2 + l) * w + (x * 2 + k)) * 4 + c];
          next[(y * nw + x) * 4 + c] = (i(0, 0) + i(1, 0) + i(0, 1) + i(1, 1) + 2) >> 2;
        }
    w = nw; h = nh; data = next;
  }
  return { bytes: encodePng({ width: w, height: h, data, channels: 4 }), mime: 'image/png', w, h, resized: true };
}

/** One part's triangles as an indexed mesh with a vertex per (vertex, material key). */
function gatherPart(model, part, roles, keyOf, partId) {
  const map = new Map();
  const P = [], N = [], U = [], K = [], I = [];
  const nt = model.idx.length / 3;
  for (let t = 0; t < nt; t++) {
    if (part[t] !== partId) continue;
    const key = keyOf(t);
    for (let j = 0; j < 3; j++) {
      const v = model.idx[t * 3 + j];
      const id = v * 256 + key;
      let nv = map.get(id);
      if (nv === undefined) {
        nv = K.length;
        map.set(id, nv);
        P.push(model.pos[v * 3], model.pos[v * 3 + 1], model.pos[v * 3 + 2]);
        N.push(model.nrm[v * 3], model.nrm[v * 3 + 1], model.nrm[v * 3 + 2]);
        U.push(model.uv[v * 2], model.uv[v * 2 + 1]);
        K.push(key);
      }
      I.push(nv);
    }
  }
  return { pos: Float32Array.from(P), nrm: Float32Array.from(N), uv: Float32Array.from(U), key: Int32Array.from(K), idx: Uint32Array.from(I) };
}

async function simplifyTo(mesh, targetTris) {
  const tris = mesh.idx.length / 3;
  if (tris <= targetTris) return { idx: mesh.idx, error: 0 };
  await MeshoptSimplifier.ready;
  let best = null;
  for (const err of [0.002, 0.005, 0.01, 0.02, 0.05]) {
    const [idx, e] = MeshoptSimplifier.simplify(mesh.idx, mesh.pos, 3, targetTris * 3, err, []);
    best = { idx, error: e };
    if (idx.length / 3 <= targetTris * 1.1) break;
  }
  return best;
}

/**
 * Write the car body. opts: {outDir, triangles, paintHex, keepPaintTexture}.
 * Returns {file, triangles: {before, after, perPart}, materials: {name: role}, textures: [...]}.
 */
export async function writeBody(model, fit, opts) {
  const { part, roles, hubsM } = fit;
  const keyOf = (t) => {
    const r = roles[t];
    const src = model.mat[model.idx[t * 3]];
    return TEXTURED.has(r) ? r * 16 + Math.min(src, 15) : r * 16;
  };
  const doc = new Document();
  const buffer = doc.createBuffer('body');
  const materialFor = new Map();
  const texCache = new Map();
  const roleOfName = {};
  const textures = [];
  const texture = (tex, kind, srcSlot) => {
    if (!tex) return null;
    const id = `${kind}:${srcSlot}`;
    if (texCache.has(id)) return texCache.get(id);
    const fitted = fitTexture(tex);
    const ext = fitted.mime === 'image/png' ? 'png' : fitted.mime === 'image/jpeg' ? 'jpg' : 'webp';
    const uri = `body_${kind}${srcSlot ? '_' + srcSlot : ''}.${ext}`;
    const t = doc.createTexture(uri).setImage(fitted.bytes).setMimeType(fitted.mime).setURI(uri);
    textures.push({ uri, w: fitted.w, h: fitted.h, resized: !!fitted.resized });
    texCache.set(id, t);
    return t;
  };
  const material = (key) => {
    if (materialFor.has(key)) return materialFor.get(key);
    const role = key >> 4, src = key & 15;
    const name = TEXTURED.has(role) && src ? `${ROLES[role]}.${src}` : ROLES[role];
    const m = doc.createMaterial(name).setMetallicFactor(0).setRoughnessFactor(0.6);
    const srcMat = model.materials[src] || model.materials[0];
    if (TEXTURED.has(role)) {
      if (srcMat.image) m.setBaseColorTexture(texture(srcMat.image, 'basecolor', src));
      else m.setBaseColorFactor(srcMat.factor);
      if (srcMat.normal) m.setNormalTexture(texture(srcMat.normal, 'normal', src));
      if (role === R.authored && srcMat.mr) {
        m.setMetallicRoughnessTexture(texture(srcMat.mr, 'metallicroughness', src));
        m.setMetallicFactor(srcMat.metallic ?? 1).setRoughnessFactor(srcMat.roughness ?? 1);
      }
    } else if (role === R.paint) {
      m.setBaseColorFactor([...hexToLinear(opts.paintHex), 1]);
      if (srcMat.normal) m.setNormalTexture(texture(srcMat.normal, 'normal', src));
    } else if (role === R.tyre) m.setBaseColorFactor([0.03, 0.03, 0.03, 1]).setRoughnessFactor(0.9);
    else if (role === R.wheel_alloy) m.setBaseColorFactor([0.56, 0.57, 0.58, 1]).setMetallicFactor(1).setRoughnessFactor(0.3);
    else if (role === R.glass_dark || role === R.glass) m.setBaseColorFactor([0.02, 0.02, 0.02, 1]).setRoughnessFactor(0.05);
    roleOfName[name] = ROLES[role];
    materialFor.set(key, m);
    return m;
  };

  const scene = doc.createScene('car');
  const root = doc.createNode('osds_car');
  scene.addChild(root);
  const totalBefore = Array.from(part).filter((p) => p >= 0).length;
  const counts = PART_NAMES.map((_, p) => Array.from(part).filter((x) => x === p).length);
  const wheelBudget = Math.min(8000, Math.floor(opts.triangles * 0.06));
  const budgets = counts.map((c, p) => (p === 0 ? opts.triangles - counts.slice(1).reduce((a, n) => a + Math.min(n, wheelBudget), 0) : wheelBudget));
  const perPart = {};
  let after = 0;
  for (let p = 0; p < PART_NAMES.length; p++) {
    if (!counts[p]) continue;
    const mesh = gatherPart(model, part, roles, keyOf, p);
    const { idx } = await simplifyTo(mesh, budgets[p]);
    // Compact the kept vertices and group triangles by material key.
    const remap = new Int32Array(mesh.key.length).fill(-1);
    let nv = 0;
    for (const v of idx) if (remap[v] < 0) remap[v] = nv++;
    const origin = p === 0 ? [0, 0, 0] : hubsM[p - 1];
    const pos = new Float32Array(nv * 3), nrm = new Float32Array(nv * 3), uv = new Float32Array(nv * 2);
    for (let v = 0; v < remap.length; v++) {
      const r = remap[v];
      if (r < 0) continue;
      for (let k = 0; k < 3; k++) { pos[r * 3 + k] = mesh.pos[v * 3 + k] - origin[k]; nrm[r * 3 + k] = mesh.nrm[v * 3 + k]; }
      uv[r * 2] = mesh.uv[v * 2]; uv[r * 2 + 1] = mesh.uv[v * 2 + 1];
    }
    const groups = new Map();
    for (let t = 0; t < idx.length; t += 3) {
      const key = mesh.key[idx[t]];
      if (!groups.has(key)) groups.set(key, []);
      groups.get(key).push(remap[idx[t]], remap[idx[t + 1]], remap[idx[t + 2]]);
    }
    const aPos = doc.createAccessor().setType('VEC3').setArray(pos).setBuffer(buffer);
    const aNrm = doc.createAccessor().setType('VEC3').setArray(nrm).setBuffer(buffer);
    const aUv = doc.createAccessor().setType('VEC2').setArray(uv).setBuffer(buffer);
    const gm = doc.createMesh(PART_NAMES[p]);
    for (const [key, list] of [...groups].sort((a, b) => a[0] - b[0])) {
      const arr = nv < 65536 ? Uint16Array.from(list) : Uint32Array.from(list);
      gm.addPrimitive(
        doc.createPrimitive()
          .setAttribute('POSITION', aPos).setAttribute('NORMAL', aNrm).setAttribute('TEXCOORD_0', aUv)
          .setIndices(doc.createAccessor().setType('SCALAR').setArray(arr).setBuffer(buffer))
          .setMaterial(material(key)),
      );
    }
    const node = doc.createNode(PART_NAMES[p]).setMesh(gm).setTranslation(origin);
    root.addChild(node);
    perPart[PART_NAMES[p]] = { before: counts[p], after: idx.length / 3 };
    after += idx.length / 3;
  }
  doc.getRoot().getAsset().generator = 'OSDS scripts/meshy-car';
  buffer.setURI('body.bin');
  const file = `${opts.outDir}/body.gltf`;
  await (await makeIO()).write(file, doc);
  return { file, triangles: { before: totalBefore, after, perPart }, materials: roleOfName, textures };
}

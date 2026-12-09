// Test input: turn one of the game's own car models into what Meshy exports:
// one fused mesh, one material with one atlas texture (flat colours with baked
// highlights), arbitrary size and facing. Used by test/run.mjs.
//
//   bun scripts/meshy-car/test/make-meshy-like.mjs <scene.gltf> <out.glb> [--paint=#1f4a36] [--front=+x|-x|+z|-z] [--size=2]
import { Document } from '@gltf-transform/core';
import { encode as encodePng } from 'fast-png';
import { loadModel, makeIO } from '../lib/load.mjs';

const args = process.argv.slice(2);
const opt = Object.fromEntries(args.filter((a) => a.startsWith('--')).map((a) => a.slice(2).split('=')));
const [src, out] = args.filter((a) => !a.startsWith('--'));
if (!src || !out) {
  console.log('usage: make-meshy-like.mjs <scene.gltf> <out.glb> [--paint=#rrggbb] [--front=+x] [--size=2]');
  process.exit(2);
}
const hex = (h) => [1, 3, 5].map((i) => parseInt(h.slice(i, i + 2), 16) / 255);
const paint = hex(opt.paint || '#1f4a36');
const m = await loadModel(src);

// Meshy paints glass and lenses opaque. Map each source material to an sRGB colour.
const colourOf = (mat) => {
  const n = mat.name.toLowerCase();
  if (/carpaint|^material$/.test(n)) return paint;
  if (/windowglass/.test(n)) return [0.1, 0.13, 0.13];
  if (/clearglass/.test(n)) return [0.85, 0.85, 0.83];
  if (/redglass/.test(n)) return [0.62, 0.06, 0.05];
  if (/orangeglass/.test(n)) return [0.85, 0.45, 0.05];
  const f = mat.factor;
  return [f[0], f[1], f[2]].map((c) => (c <= 0.0031308 ? c * 12.92 : 1.055 * c ** (1 / 2.4) - 0.055));
};
const colours = m.materials.map(colourOf);

// Stand the source up (+Y, its shortest axis, top at the positive end, as this
// game model is) and find its front: away from its red lamps.
const n = m.pos.length / 3;
const lo = [Infinity, Infinity, Infinity], hi = [-Infinity, -Infinity, -Infinity];
for (let v = 0; v < n; v++) for (let k = 0; k < 3; k++) { lo[k] = Math.min(lo[k], m.pos[v * 3 + k]); hi[k] = Math.max(hi[k], m.pos[v * 3 + k]); }
const size = hi.map((h, k) => h - lo[k]);
const upAxis = size.indexOf(Math.min(...size));
const flat = [0, 1, 2].filter((k) => k !== upAxis);
const longAxis = size[flat[0]] >= size[flat[1]] ? flat[0] : flat[1];
let redSum = 0, redN = 0;
for (let v = 0; v < n; v++) if (/redglass/.test(m.materials[m.mat[v]].name)) { redSum += m.pos[v * 3 + longAxis]; redN++; }
const mid = (lo[longAxis] + hi[longAxis]) / 2;
const U = [0, 0, 0], F = [0, 0, 0];
U[upAxis] = 1;
F[longAxis] = redN && redSum / redN > mid ? -1 : 1;
const Lv = [U[1] * F[2] - U[2] * F[1], U[2] * F[0] - U[0] * F[2], U[0] * F[1] - U[1] * F[0]];
const want = opt.front || '+x';
const dst = want.endsWith('x') ? [want.startsWith('-') ? -1 : 1, 0] : [0, want.startsWith('-') ? -1 : 1];
const theta = Math.atan2(dst[0], dst[1]); // from +Z to the wanted front, about +Y
const cs = Math.cos(theta), sn = Math.sin(theta);
const scale = Number(opt.size || 2) / Math.max(...size);
const centre = lo.map((l, k) => (l + hi[k]) / 2);
function place(x, y, z, isDir) {
  const p = isDir ? [x, y, z] : [x - centre[0], y - centre[1], z - centre[2]];
  const cx = Lv[0] * p[0] + Lv[1] * p[1] + Lv[2] * p[2];
  const cy = U[0] * p[0] + U[1] * p[1] + U[2] * p[2];
  const cz = F[0] * p[0] + F[1] * p[1] + F[2] * p[2];
  const X = cx * cs + cz * sn, Z = -cx * sn + cz * cs;
  return isDir ? [X, cy, Z] : [X * scale, cy * scale, Z * scale];
}

// Atlas: one row per source material; u runs from shade to baked highlight.
const W = 256, H = Math.max(8, colours.length * 8);
const tex = new Uint8Array(W * H * 4);
colours.forEach((c, i) => {
  for (let y = i * 8; y < i * 8 + 8; y++)
    for (let x = 0; x < W; x++) {
      const s = x / (W - 1);
      const k = 0.55 + 0.75 * s + (s > 0.85 ? (s - 0.85) * 6 : 0); // shade .. glare
      for (let ch = 0; ch < 3; ch++) tex[(y * W + x) * 4 + ch] = Math.min(255, Math.round(c[ch] * k * 255));
      tex[(y * W + x) * 4 + 3] = 255;
    }
});

const pos = new Float32Array(n * 3), nrm = new Float32Array(n * 3), uv = new Float32Array(n * 2);
for (let v = 0; v < n; v++) {
  const p = place(m.pos[v * 3], m.pos[v * 3 + 1], m.pos[v * 3 + 2], false);
  const d = place(m.nrm[v * 3], m.nrm[v * 3 + 1], m.nrm[v * 3 + 2], true);
  pos.set(p, v * 3);
  nrm.set(d, v * 3);
  const shade = Math.max(0, Math.min(1, 0.5 + 0.5 * d[1] + 0.15 * d[0])); // sky from above, sun from the front-left
  uv[v * 2] = (shade * (W - 2) + 1) / W;
  uv[v * 2 + 1] = (m.mat[v] * 8 + 4) / H;
}

const doc = new Document();
const buf = doc.createBuffer();
const image = doc.createTexture('texture_0').setMimeType('image/png').setImage(encodePng({ width: W, height: H, data: tex, channels: 4 }));
const material = doc.createMaterial('Material_0').setBaseColorTexture(image).setRoughnessFactor(0.5).setMetallicFactor(0);
const prim = doc.createPrimitive()
  .setAttribute('POSITION', doc.createAccessor().setType('VEC3').setArray(pos).setBuffer(buf))
  .setAttribute('NORMAL', doc.createAccessor().setType('VEC3').setArray(nrm).setBuffer(buf))
  .setAttribute('TEXCOORD_0', doc.createAccessor().setType('VEC2').setArray(uv).setBuffer(buf))
  .setIndices(doc.createAccessor().setType('SCALAR').setArray(m.idx).setBuffer(buf))
  .setMaterial(material);
const mesh = doc.createMesh('mesh_0').addPrimitive(prim);
doc.createScene('scene').addChild(doc.createNode('mesh_0').setMesh(mesh));
doc.getRoot().getAsset().generator = 'OSDS meshy-car test input (one fused mesh, one atlas)';
await (await makeIO()).write(out, doc);
console.log(`wrote ${out}: ${m.idx.length / 3} triangles, one material, front along ${want}, ${Number(opt.size || 2)} units long`);

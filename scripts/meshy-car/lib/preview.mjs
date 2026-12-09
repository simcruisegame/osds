// A check picture of the written car, drawn in software: the left side with
// its texture, the left side by material role, the top view by role (with the
// hubs and an arrow to the front), and the front by role. Same scale in every
// panel; a grid line every metre; the ground is the bottom line.
import { encode as encodePng } from 'fast-png';
import { loadModel } from './load.mjs';
import { hexToLinear } from './build.mjs';

const ROLE_COLOUR = {
  paint: null, authored: [150, 150, 150], glass_dark: [40, 70, 130], glass: [140, 190, 240],
  lamp_rear: [230, 20, 20], lamp_front: [255, 250, 170], lamp_amber: [255, 140, 0],
  tyre: [70, 40, 90], wheel_alloy: [210, 215, 225],
};

export async function writePreview(gltfPath, pngPath, fit, paintHex) {
  const m = await loadModel(gltfPath);
  const nt = m.idx.length / 3;
  const roleOf = m.materials.map((mm) => mm.name.split('.')[0]);
  const paintSrgb = hexToLinear(paintHex).map((c) => Math.round((c <= 0.0031308 ? c * 12.92 : 1.055 * c ** (1 / 2.4) - 0.055) * 255));
  const S = 110; // pixels per metre
  const lo = [Infinity, Infinity, Infinity], hi = [-Infinity, -Infinity, -Infinity];
  for (let i = 0; i < m.pos.length; i += 3) for (let k = 0; k < 3; k++) { lo[k] = Math.min(lo[k], m.pos[i + k]); hi[k] = Math.max(hi[k], m.pos[i + k]); }
  const pad = 20;
  const sideW = Math.ceil((hi[2] - lo[2]) * S) + pad * 2, sideH = Math.ceil(Math.max(hi[1], 0) * S) + pad * 2;
  const topH = Math.ceil((hi[0] - lo[0]) * S) + pad * 2, frontW = Math.ceil((hi[0] - lo[0]) * S) + pad * 2;
  const W = sideW * 2 + 10, H = sideH + Math.max(topH, sideH) + 10;
  const img = new Uint8Array(W * H * 4).fill(255);
  const zbuf = new Float32Array(W * H);

  const colourOf = (t, mode) => {
    const role = roleOf[m.mat[m.idx[t * 3]]];
    if (mode === 'role') return role === 'paint' ? paintSrgb : ROLE_COLOUR[role] || [255, 0, 255];
    if (role === 'paint') return paintSrgb;
    const mat = m.materials[m.mat[m.idx[t * 3]]];
    const d = mat.image && mat.image.decoded;
    if (!d) return mat.factor.slice(0, 3).map((c) => Math.round(Math.min(1, c <= 0.0031308 ? c * 12.92 : 1.055 * c ** (1 / 2.4) - 0.055) * 255));
    let r = 0, g = 0, b = 0;
    for (let j = 0; j < 3; j++) {
      const v = m.idx[t * 3 + j];
      const u = m.uv[v * 2], w = m.uv[v * 2 + 1];
      const x = Math.min(d.width - 1, Math.max(0, Math.floor((u - Math.floor(u)) * d.width)));
      const y = Math.min(d.height - 1, Math.max(0, Math.floor((w - Math.floor(w)) * d.height)));
      const p = (y * d.width + x) * 4;
      r += d.data[p]; g += d.data[p + 1]; b += d.data[p + 2];
    }
    return [r / 3, g / 3, b / 3];
  };

  // project(x,y,z) -> [px, py, depth] for a panel
  const panel = (ox, oy, w, h, project, light, mode) => {
    zbuf.fill(-Infinity);
    for (let gx = 0; gx < w; gx++) for (let gy = 0; gy < h; gy++) {
      const p = ((oy + gy) * W + ox + gx) * 4;
      img[p] = img[p + 1] = img[p + 2] = 246;
    }
    for (let t = 0; t < nt; t++) {
      const P = [0, 1, 2].map((j) => { const v = m.idx[t * 3 + j]; return project(m.pos[v * 3], m.pos[v * 3 + 1], m.pos[v * 3 + 2]); });
      const ax = P[1][0] - P[0][0], ay = P[1][1] - P[0][1], bx = P[2][0] - P[0][0], by = P[2][1] - P[0][1];
      const area = ax * by - ay * bx;
      if (Math.abs(area) < 1e-9) continue;
      const v0 = m.idx[t * 3];
      const nl = Math.abs(m.nrm[v0 * 3] * light[0] + m.nrm[v0 * 3 + 1] * light[1] + m.nrm[v0 * 3 + 2] * light[2]);
      const shade = 0.45 + 0.55 * nl;
      const c = colourOf(t, mode);
      const minX = Math.max(0, Math.floor(Math.min(P[0][0], P[1][0], P[2][0]))), maxX = Math.min(w - 1, Math.ceil(Math.max(P[0][0], P[1][0], P[2][0])));
      const minY = Math.max(0, Math.floor(Math.min(P[0][1], P[1][1], P[2][1]))), maxY = Math.min(h - 1, Math.ceil(Math.max(P[0][1], P[1][1], P[2][1])));
      for (let y = minY; y <= maxY; y++)
        for (let x = minX; x <= maxX; x++) {
          const px = x + 0.5 - P[0][0], py = y + 0.5 - P[0][1];
          const b1 = (px * by - py * bx) / area, b2 = (ax * py - ay * px) / area, b0 = 1 - b1 - b2;
          if (b0 < 0 || b1 < 0 || b2 < 0) continue;
          const z = b0 * P[0][2] + b1 * P[1][2] + b2 * P[2][2];
          const zi = (oy + y) * W + ox + x;
          if (z <= zbuf[zi]) continue;
          zbuf[zi] = z;
          img[zi * 4] = Math.min(255, c[0] * shade); img[zi * 4 + 1] = Math.min(255, c[1] * shade); img[zi * 4 + 2] = Math.min(255, c[2] * shade);
        }
    }
  };
  const dot = (ox, oy, x, y, rgb, r = 3) => {
    for (let dy = -r; dy <= r; dy++) for (let dx = -r; dx <= r; dx++) {
      const X = Math.round(ox + x + dx), Y = Math.round(oy + y + dy);
      if (X < 0 || Y < 0 || X >= W || Y >= H) continue;
      img.set([...rgb, 255], (Y * W + X) * 4);
    }
  };
  const hline = (ox, oy, w, y, rgb) => { for (let x = 0; x < w; x++) img.set([...rgb, 255], ((oy + y) * W + ox + x) * 4); };
  const vline = (ox, oy, h, x, rgb) => { for (let y = 0; y < h; y++) img.set([...rgb, 255], ((oy + y) * W + ox + x) * 4); };

  // Side from the left (+X): screen right = front (+Z), up = +Y.
  const side = (x, y, z) => [pad + (z - lo[2]) * S, sideH - pad - y * S, x];
  const light = [0.5, 0.7, 0.5];
  panel(0, 0, sideW, sideH, side, light, 'texture');
  panel(sideW + 10, 0, sideW, sideH, side, light, 'role');
  for (const ox of [0, sideW + 10]) {
    hline(ox, 0, sideW, sideH - pad, [0, 0, 0]);
    for (let mz = Math.ceil(lo[2]); mz <= hi[2]; mz++) vline(ox, 0, sideH - pad, Math.round(pad + (mz - lo[2]) * S), [215, 215, 215]);
    for (const h of fit.hubsM) if (h[0] > 0) dot(ox, 0, pad + (h[2] - lo[2]) * S, sideH - pad - h[1] * S, [0, 160, 0]);
  }
  // Top: screen right = front, screen down = right side (-X).
  const top = (x, y, z) => [pad + (z - lo[2]) * S, pad + (hi[0] - x) * S, y];
  panel(0, sideH + 10, sideW, topH, top, [0, 1, 0], 'role');
  for (const h of fit.hubsM) dot(0, sideH + 10, pad + (h[2] - lo[2]) * S, pad + (hi[0] - h[0]) * S, [0, 160, 0], 4);
  // Arrow to the front along the centreline.
  const cy = sideH + 10 + pad + hi[0] * S;
  for (let i = 0; i < 40; i++) dot(0, 0, sideW - pad - 50 + i, cy, [0, 120, 255], 1);
  for (let i = 0; i < 10; i++) { dot(0, 0, sideW - pad - 10 - i, cy - i, [0, 120, 255], 1); dot(0, 0, sideW - pad - 10 - i, cy + i, [0, 120, 255], 1); }
  // Front view: looking at the nose; screen right = car's left (+X).
  const front = (x, y, z) => [pad + (x - lo[0]) * S, sideH - pad - y * S, z];
  panel(sideW + 10, sideH + 10, frontW, sideH, front, [0.3, 0.6, 0.75], 'role');
  hline(sideW + 10, sideH + 10, frontW, sideH - pad, [0, 0, 0]);

  const fs = await import('node:fs');
  fs.writeFileSync(pngPath, encodePng({ width: W, height: H, data: img, channels: 4 }));
  return { width: W, height: H };
}

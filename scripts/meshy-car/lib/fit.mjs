// Fit a fused car mesh (Meshy and the like) to a car file: stand it up, find the
// four wheels, scale it to the published wheelbase and track, cut the wheels
// out and sort the surfaces into the game's material roles.
//
// Frames. "Canonical" is the model's own units with +Y up, +Z toward the front
// and +X to the car's left (glTF's frame, car contract v1 section 2.1). The
// output is that frame in metres, origin on the ground midway between the axles.

export const ROLES = ['authored', 'paint', 'glass_dark', 'glass', 'lamp_rear', 'lamp_front', 'lamp_amber', 'tyre', 'wheel_alloy'];
export const R = Object.fromEntries(ROLES.map((r, i) => [r, i]));
export const PART = { body: 0, fl: 1, fr: 2, rl: 3, rr: 4 };
export const PART_NAMES = ['body', 'wheel_fl', 'wheel_fr', 'wheel_rl', 'wheel_rr'];

const clamp = (x, a, b) => Math.min(b, Math.max(a, x));
const median = (arr) => {
  if (!arr.length) return NaN;
  const s = Float64Array.from(arr).sort();
  return s[s.length >> 1];
};

/** Tyre free radius from the car file (rim diameter / 2 + sidewall). */
export function carDims(car) {
  const need = ['wheelbase_m', 'track_front_m', 'track_rear_m', 'tire_width_m', 'tire_aspect_ratio', 'rim_in'];
  const missing = need.filter((k) => typeof car[k] !== 'number');
  if (missing.length) throw new Error(`the car file lacks ${missing.join(', ')}`);
  return {
    wheelbase: car.wheelbase_m,
    trackF: car.track_front_m,
    trackR: car.track_rear_m,
    tyreW: car.tire_width_m,
    tyreR: (car.rim_in * 0.0254) / 2 + car.tire_width_m * car.tire_aspect_ratio,
    hubHeight: typeof car.mount_height_m === 'number' && typeof car.static_length_m === 'number' ? car.mount_height_m - car.static_length_m : NaN,
  };
}

function bounds(pos) {
  const lo = [Infinity, Infinity, Infinity], hi = [-Infinity, -Infinity, -Infinity];
  for (let i = 0; i < pos.length; i += 3)
    for (let k = 0; k < 3; k++) {
      const v = pos[i + k];
      if (v < lo[k]) lo[k] = v;
      if (v > hi[k]) hi[k] = v;
    }
  return { lo, hi, size: hi.map((h, k) => h - lo[k]) };
}

/** Rotate the model into the canonical frame. axes = {up:[k,sign], fwd:[k,sign]}. */
function applyAxes(model, up, fwd) {
  const U = [0, 0, 0], F = [0, 0, 0];
  U[up[0]] = up[1];
  F[fwd[0]] = fwd[1];
  const L = [U[1] * F[2] - U[2] * F[1], U[2] * F[0] - U[0] * F[2], U[0] * F[1] - U[1] * F[0]]; // left = up x forward
  for (const arr of [model.pos, model.nrm]) {
    for (let i = 0; i < arr.length; i += 3) {
      const x = arr[i], y = arr[i + 1], z = arr[i + 2];
      arr[i] = L[0] * x + L[1] * y + L[2] * z;
      arr[i + 1] = U[0] * x + U[1] * y + U[2] * z;
      arr[i + 2] = F[0] * x + F[1] * y + F[2] * z;
    }
  }
}

/** Which axis is up and which is the length, before the front is known. */
function orient(model, notes) {
  const { size, lo, hi } = bounds(model.pos);
  let up = 1; // glTF and Meshy are +Y up
  const maxS = Math.max(...size);
  if (size[1] > 0.75 * maxS) {
    up = size.indexOf(Math.min(...size));
    notes.push(`up axis: Y is too tall for a car, using axis ${'XYZ'[up]} (the shortest)`);
  }
  const others = [0, 1, 2].filter((k) => k !== up);
  const len = size[others[0]] >= size[others[1]] ? others[0] : others[1];
  // Up sign: the wheels touch the ground at the far ends of the length; the roof sits mid-length.
  const spread = (fromTop) => {
    const band = size[up] * 0.05;
    const mid = (lo[len] + hi[len]) / 2, half = size[len] / 2;
    let s = 0, n = 0;
    for (let i = 0; i < model.pos.length; i += 3) {
      const h = model.pos[i + up];
      if (fromTop ? h > hi[up] - band : h < lo[up] + band) {
        s += Math.abs(model.pos[i + len] - mid) / half;
        n++;
      }
    }
    return n ? s / n : 0;
  };
  const upSign = spread(false) >= spread(true) ? 1 : -1;
  if (upSign < 0) notes.push(`up axis: the model was upside down; turned over`);
  applyAxes(model, [up, upSign], [len, 1]);
  return { up: `${upSign > 0 ? '+' : '-'}${'xyz'[up]}`, len: 'xyz'[len] };
}

/** Least-squares circle through 2-D points (Kasa fit). */
function fitCircle(pts) {
  let sx = 0, sy = 0, n = pts.length;
  for (const [x, y] of pts) { sx += x; sy += y; }
  const mx = sx / n, my = sy / n;
  let suu = 0, svv = 0, suv = 0, suuu = 0, svvv = 0, suvv = 0, svuu = 0;
  for (const [x, y] of pts) {
    const u = x - mx, v = y - my;
    suu += u * u; svv += v * v; suv += u * v;
    suuu += u * u * u; svvv += v * v * v; suvv += u * v * v; svuu += v * u * u;
  }
  const a = (suuu + suvv) / 2, b = (svvv + svuu) / 2;
  const det = suu * svv - suv * suv;
  if (Math.abs(det) < 1e-18) return null;
  const uc = (a * svv - b * suv) / det, vc = (b * suu - a * suv) / det;
  return { x: uc + mx, y: vc + my, r: Math.sqrt(uc * uc + vc * vc + (suu + svv) / n) };
}

/** Hubs in canonical model units: [{x (tyre centre plane), y, z, r, outer}] fl, fr, rl, rr. Front is +Z. */
function findHubs(model, dims, notes) {
  const { pos } = model;
  const { lo, hi, size } = bounds(pos);
  const zc = (lo[2] + hi[2]) / 2, xc = (lo[0] + hi[0]) / 2;
  const band = lo[1] + size[2] * 0.015;
  const Q = [[], [], [], []]; // fl(+z,+x) fr(+z,-x) rl rr
  for (let i = 0; i < pos.length; i += 3) {
    if (pos[i + 1] > band) continue;
    const q = (pos[i + 2] >= zc ? 0 : 2) + (pos[i] >= xc ? 0 : 1);
    Q[q].push(i);
  }
  if (Q.some((q) => q.length < 3)) throw new Error('could not find four wheels: no ground contact under one corner of the model');
  const contact = Q.map((q) => ({ z: median(q.map((i) => pos[i + 2])), x: median(q.map((i) => pos[i])) }));
  const wb0 = (contact[0].z + contact[1].z - contact[2].z - contact[3].z) / 2;
  const unit = wb0 / dims.wheelbase; // model units per metre (provisional)
  const r0 = dims.tyreR * unit, w0 = dims.tyreW * unit;
  const hubs = contact.map((c, w) => {
    // Tyre slab across the car: points near the contact plane.
    let hub = { x: c.x, y: lo[1] + r0, z: c.z, r: r0 };
    for (let pass = 0; pass < 4; pass++) {
      const bins = new Array(24).fill(null);
      for (let i = 0; i < pos.length; i += 3) {
        if (Math.abs(pos[i] - hub.x) > w0 * 0.75) continue;
        const dz = pos[i + 2] - hub.z, dy = pos[i + 1] - hub.y;
        if (dy >= 0) continue;
        const d = Math.hypot(dz, dy);
        if (d > hub.r * 1.15) continue;
        const ang = Math.atan2(-dy, dz); // 0..pi below the hub
        if (ang < Math.PI / 4 || ang > (3 * Math.PI) / 4) continue;
        const b = Math.min(23, Math.floor(((ang - Math.PI / 4) / (Math.PI / 2)) * 24));
        if (!bins[b] || d > bins[b][2]) bins[b] = [pos[i + 2], pos[i + 1], d];
      }
      const pts = bins.filter(Boolean);
      if (pts.length < 8) break;
      const c2 = fitCircle(pts);
      if (!c2 || c2.r < r0 * 0.6 || c2.r > r0 * 1.6) break;
      hub = { x: hub.x, y: c2.y, z: c2.x, r: c2.r };
    }
    // Outer face: the outermost tyre point inside the circle.
    const sign = w === 0 || w === 2 ? 1 : -1; // left wheels are at +X
    let outer = -Infinity;
    for (let i = 0; i < pos.length; i += 3) {
      if (Math.abs(pos[i] - hub.x) > w0 * 1.2) continue;
      if (Math.hypot(pos[i + 2] - hub.z, pos[i + 1] - hub.y) > hub.r * 0.98) continue;
      outer = Math.max(outer, sign * pos[i]);
    }
    const outerX = sign * outer;
    return { ...hub, outer: outerX, x: outerX - (sign * w0) / 2, sign };
  });
  const rs = hubs.map((h) => h.r / unit);
  notes.push(`wheels found from the ground contacts; tyre radius on the model ${rs.map((r) => (r * 1000).toFixed(0)).join(', ')} mm at the provisional scale (car file ${(dims.tyreR * 1000).toFixed(0)} mm)`);
  return hubs;
}

// ---------- colour ----------

function rgb2hsv(r, g, b) {
  const mx = Math.max(r, g, b), mn = Math.min(r, g, b), d = mx - mn;
  let h = 0;
  if (d > 1e-6) {
    if (mx === r) h = ((g - b) / d) % 6;
    else if (mx === g) h = (b - r) / d + 2;
    else h = (r - g) / d + 4;
    h *= 60;
    if (h < 0) h += 360;
  }
  return [h, mx > 0 ? d / mx : 0, mx];
}

/** Per-triangle sRGB colour (0..1) sampled from the base colour texture; null when unreadable. */
function triangleColours(model) {
  const { idx, uv, mat, materials } = model;
  const nt = idx.length / 3;
  const col = new Float32Array(nt * 3);
  let any = false;
  const tmp = [0, 0, 0];
  for (let t = 0; t < nt; t++) {
    const a = idx[t * 3], b = idx[t * 3 + 1], c = idx[t * 3 + 2];
    const m = materials[mat[a]];
    const f = m.factor;
    const img = m.image && m.image.decoded;
    if (!img) {
      for (let k = 0; k < 3; k++) col[t * 3 + k] = f[k] <= 0.0031308 ? f[k] * 12.92 : 1.055 * f[k] ** (1 / 2.4) - 0.055;
      continue;
    }
    any = true;
    tmp[0] = tmp[1] = tmp[2] = 0;
    const us = [uv[a * 2], uv[b * 2], uv[c * 2]], vs = [uv[a * 2 + 1], uv[b * 2 + 1], uv[c * 2 + 1]];
    const samples = [[us[0], vs[0]], [us[1], vs[1]], [us[2], vs[2]], [(us[0] + us[1] + us[2]) / 3, (vs[0] + vs[1] + vs[2]) / 3]];
    for (const [u, v] of samples) {
      let x = Math.floor((u - Math.floor(u)) * img.width), y = Math.floor((v - Math.floor(v)) * img.height);
      x = clamp(x, 0, img.width - 1); y = clamp(y, 0, img.height - 1);
      const p = (y * img.width + x) * 4;
      tmp[0] += img.data[p]; tmp[1] += img.data[p + 1]; tmp[2] += img.data[p + 2];
    }
    // The factor multiplies in linear space; Meshy's is white, so apply it roughly.
    for (let k = 0; k < 3; k++) col[t * 3 + k] = (tmp[k] / 4 / 255) * Math.sqrt(f[k]);
  }
  return { col, textured: any };
}

function triangleGeometry(model) {
  const { idx, pos } = model;
  const nt = idx.length / 3;
  const cen = new Float32Array(nt * 3), nrm = new Float32Array(nt * 3), area = new Float32Array(nt);
  for (let t = 0; t < nt; t++) {
    const a = idx[t * 3] * 3, b = idx[t * 3 + 1] * 3, c = idx[t * 3 + 2] * 3;
    for (let k = 0; k < 3; k++) cen[t * 3 + k] = (pos[a + k] + pos[b + k] + pos[c + k]) / 3;
    const ux = pos[b] - pos[a], uy = pos[b + 1] - pos[a + 1], uz = pos[b + 2] - pos[a + 2];
    const vx = pos[c] - pos[a], vy = pos[c + 1] - pos[a + 1], vz = pos[c + 2] - pos[a + 2];
    const nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    const l = Math.hypot(nx, ny, nz);
    area[t] = l / 2;
    if (l > 0) { nrm[t * 3] = nx / l; nrm[t * 3 + 1] = ny / l; nrm[t * 3 + 2] = nz / l; }
  }
  return { cen, nrm, area };
}

/** Welded-position id per vertex (exact float match), for neighbour votes. */
function weldIds(pos) {
  const map = new Map();
  const ids = new Uint32Array(pos.length / 3);
  const f = new Float32Array(3), u = new Uint32Array(f.buffer);
  for (let v = 0; v < ids.length; v++) {
    f[0] = pos[v * 3]; f[1] = pos[v * 3 + 1]; f[2] = pos[v * 3 + 2];
    const key = `${u[0]},${u[1]},${u[2]}`;
    let id = map.get(key);
    if (id === undefined) { id = map.size; map.set(key, id); }
    ids[v] = id;
  }
  return { ids, count: map.size };
}

/** Majority vote of neighbouring triangles for the labels in `soft` (others stay). */
function smooth(labels, idx, weld, soft, passes) {
  const nl = ROLES.length;
  const isSoft = new Uint8Array(nl + 1);
  for (const s of soft) isSoft[s] = 1;
  const nt = labels.length;
  for (let p = 0; p < passes; p++) {
    const votes = new Uint32Array(weld.count * nl);
    for (let t = 0; t < nt; t++) {
      const l = labels[t];
      if (l < 0 || !isSoft[l]) continue;
      for (let k = 0; k < 3; k++) votes[weld.ids[idx[t * 3 + k]] * nl + l]++;
    }
    const next = labels.slice();
    for (let t = 0; t < nt; t++) {
      if (labels[t] >= 0 && !isSoft[labels[t]]) continue;
      let best = -1, bestN = 0;
      for (const s of soft) {
        let n = 0;
        for (let k = 0; k < 3; k++) n += votes[weld.ids[idx[t * 3 + k]] * nl + s];
        if (n > bestN) { bestN = n; best = s; }
      }
      if (best >= 0) next[t] = best;
    }
    labels.set(next);
  }
}

/**
 * Triangles on the outside of the car: their centre lies within `tol` of the
 * outermost surface seen from above, either side, the front or the back.
 * Interior trim, seats and the insides of double-skinned panels fail it.
 */
function outerShell(model, geo) {
  const { pos } = model;
  const B = bounds(pos);
  const L = Math.max(...B.size);
  const c = L / 300, tol = L * 0.006;
  const nx = Math.ceil(B.size[0] / c) + 1, ny = Math.ceil(B.size[1] / c) + 1, nz = Math.ceil(B.size[2] / c) + 1;
  const top = new Float32Array(nx * nz).fill(-Infinity);
  const left = new Float32Array(ny * nz).fill(-Infinity), right = new Float32Array(ny * nz).fill(Infinity);
  const front = new Float32Array(nx * ny).fill(-Infinity), rear = new Float32Array(nx * ny).fill(Infinity);
  const ix = (x) => Math.floor((x - B.lo[0]) / c), iy = (y) => Math.floor((y - B.lo[1]) / c), iz = (z) => Math.floor((z - B.lo[2]) / c);
  for (let i = 0; i < pos.length; i += 3) {
    const x = pos[i], y = pos[i + 1], z = pos[i + 2];
    const a = ix(x), b = iy(y), d = iz(z);
    if (y > top[a * nz + d]) top[a * nz + d] = y;
    if (x > left[b * nz + d]) left[b * nz + d] = x;
    if (x < right[b * nz + d]) right[b * nz + d] = x;
    if (z > front[a * ny + b]) front[a * ny + b] = z;
    if (z < rear[a * ny + b]) rear[a * ny + b] = z;
  }
  const look = (map, w, h, i, j, max) => {
    let v = max ? -Infinity : Infinity;
    for (let di = -1; di <= 1; di++) for (let dj = -1; dj <= 1; dj++) {
      const I = i + di, J = j + dj;
      if (I < 0 || J < 0 || I >= w || J >= h) continue;
      const m = map[I * h + J];
      v = max ? Math.max(v, m) : Math.min(v, m);
    }
    return v;
  };
  const nt = geo.area.length;
  const outer = new Uint8Array(nt);
  for (let t = 0; t < nt; t++) {
    const x = geo.cen[t * 3], y = geo.cen[t * 3 + 1], z = geo.cen[t * 3 + 2];
    const a = ix(x), b = iy(y), d = iz(z);
    if (look(top, nx, nz, a, d, true) - y < tol || look(left, ny, nz, b, d, true) - x < tol || x - look(right, ny, nz, b, d, false) < tol ||
        look(front, nx, ny, a, b, true) - z < tol || z - look(rear, nx, ny, a, b, false) < tol) outer[t] = 1;
  }
  return outer;
}

/**
 * The whole fit. opts: {flip, front:'auto'|'+z'|'-z', height_m, paint (hex) , keepPaintTexture, clearGlass}
 * Returns {parts: Int8Array per triangle (-1 = deleted), roles: Int8Array, hubsM, paint, report}.
 */
export function fitCar(model, car, opts = {}) {
  const notes = [];
  const warnings = [];
  const dims = carDims(car);
  const axes = orient(model, notes);
  let hubs = findHubs(model, dims, notes);
  const nt = model.idx.length / 3;
  const { col, textured } = triangleColours(model);
  if (!textured) warnings.push('No readable texture: surfaces are sorted by shape only (no paint, glass or lamp roles).');
  let geo = triangleGeometry(model);
  let outer = outerShell(model, geo);

  // --- wheels: which triangles spin ---
  const cutWheels = () => {
    const part = new Int8Array(nt);
    const unit = ((hubs[0].z + hubs[1].z - hubs[2].z - hubs[3].z) / 2) / dims.wheelbase;
    const w = dims.tyreW * unit;
    const { pos, idx } = model;
    const inside = (v, h, rf) => {
      const x = pos[v * 3], y = pos[v * 3 + 1], z = pos[v * 3 + 2];
      const across = h.sign * (h.outer - x); // 0 at the outer face, growing inward
      return across > -0.15 * w && across < 1.3 * w && Math.hypot(z - h.z, y - h.y) <= h.r * rf;
    };
    let deleted = 0;
    for (let t = 0; t < nt; t++) {
      for (let wi = 0; wi < 4; wi++) {
        const h = hubs[wi];
        let n = 0, deep = 0;
        for (let k = 0; k < 3; k++) {
          const v = idx[t * 3 + k];
          if (inside(v, h, 1.03)) n++;
          if (inside(v, h, 0.97)) deep++;
        }
        if (n === 3) { part[t] = wi + 1; break; }
        if (deep > 0) { part[t] = -1; deleted++; break; } // a web joining tyre and body
      }
    }
    return { part, deleted };
  };

  // --- paint colour: the commonest hue on the door panels ---
  const { lo, hi, size } = bounds(model.pos);
  const groundY = lo[1], heightU = size[1];
  const zFront = (hubs[0].z + hubs[1].z) / 2, zRear = (hubs[2].z + hubs[3].z) / 2;
  const hsv = new Float32Array(nt * 3);
  for (let t = 0; t < nt; t++) hsv.set(rgb2hsv(col[t * 3], col[t * 3 + 1], col[t * 3 + 2]), t * 3);
  const binOf = (t) => {
    const s = hsv[t * 3 + 1], v = hsv[t * 3 + 2];
    if (v < 0.06) return -1;
    if (s < 0.14) return 1000 + Math.min(5, Math.floor(v * 6)); // neutrals by lightness
    return Math.floor(hsv[t * 3] / 15) * 6 + Math.min(5, Math.floor(s * 6));
  };
  const hist = new Map();
  for (let t = 0; t < nt; t++) {
    const c = geo.cen, n = geo.nrm;
    const y = (c[t * 3 + 1] - groundY) / heightU, z = c[t * 3 + 2];
    if (!outer[t] || Math.abs(n[t * 3]) < 0.6 || y < 0.25 || y > 0.6 || z > zFront || z < zRear) continue;
    const b = binOf(t);
    if (b < 0) continue;
    hist.set(b, (hist.get(b) || 0) + geo.area[t]);
  }
  let paintBin = -1, best = 0;
  for (const [b, a] of hist) if (a > best) { best = a; paintBin = b; }
  const near = (b) => {
    if (b < 0 || paintBin < 0) return false;
    if (paintBin >= 1000) return b >= 1000 && Math.abs(b - paintBin) <= 1;
    if (b >= 1000) return false;
    const h1 = Math.floor(b / 6), s1 = b % 6, h0 = Math.floor(paintBin / 6), s0 = paintBin % 6;
    const dh = Math.min(Math.abs(h1 - h0), 24 - Math.abs(h1 - h0));
    return dh <= 1 && Math.abs(s1 - s0) <= 1;
  };
  const paintSamples = [];
  for (let t = 0; t < nt; t++) if (outer[t] && binOf(t) === paintBin && Math.abs(geo.nrm[t * 3]) > 0.6) paintSamples.push(t);
  const vs = paintSamples.map((t) => hsv[t * 3 + 2]).sort((a, b) => a - b);
  const vLo = vs[Math.floor(vs.length * 0.3)] ?? 0, vHi = vs[Math.floor(vs.length * 0.7)] ?? 1;
  const mid = paintSamples.filter((t) => hsv[t * 3 + 2] >= vLo && hsv[t * 3 + 2] <= vHi);
  const measured = [0, 1, 2].map((k) => median(mid.map((t) => col[t * 3 + k])));
  const paintHsv = rgb2hsv(...measured);
  const paintIsRed = paintBin >= 0 && paintBin < 1000 && (paintHsv[0] < 25 || paintHsv[0] > 335) && paintHsv[1] > 0.35;
  const paintIsWhite = paintHsv[1] < 0.18 && paintHsv[2] > 0.7;
  const paintIsAmber = paintBin >= 0 && paintBin < 1000 && paintHsv[0] >= 20 && paintHsv[0] <= 50 && paintHsv[1] > 0.45;

  // --- which end is the front ---
  const endCue = () => {
    const L = size[2];
    let red = [0, 0], white = [0, 0]; // [+z end, -z end]
    for (let t = 0; t < nt; t++) {
      const z = geo.cen[t * 3 + 2], y = (geo.cen[t * 3 + 1] - groundY) / heightU;
      const end = z > hi[2] - 0.2 * L ? 0 : z < lo[2] + 0.2 * L ? 1 : -1;
      if (end < 0 || !outer[t]) continue;
      const [h, s, v] = [hsv[t * 3], hsv[t * 3 + 1], hsv[t * 3 + 2]];
      if (!paintIsRed && (h < 20 || h > 340) && s > 0.45 && v > 0.25 && y > 0.3 && y < 0.85) red[end] += geo.area[t];
      // Head lamps sit off the centreline; a white number plate sits on it.
      if (!paintIsWhite && s < 0.2 && v > 0.75 && y > 0.2 && y < 0.7 && Math.abs(geo.cen[t * 3] - (lo[0] + hi[0]) / 2) > 0.18 * size[0]) white[end] += geo.area[t];
    }
    const total = red[0] + red[1] + white[0] + white[1];
    const frontPlus = white[0] + red[1], frontMinus = white[1] + red[0];
    return { frontPlus, frontMinus, total, red, white };
  };
  let frontSign = 1, frontHow = 'assumed (+Z, Meshy default; check the preview)';
  if (opts.front === '+z' || opts.front === '-z') {
    frontSign = opts.front === '+z' ? 1 : -1;
    frontHow = `given (${opts.front})`;
  } else if (textured) {
    const cue = endCue();
    const sumAll = cue.frontPlus + cue.frontMinus;
    if (sumAll > 0) {
      frontSign = cue.frontPlus >= cue.frontMinus ? 1 : -1;
      const conf = Math.abs(cue.frontPlus - cue.frontMinus) / sumAll;
      frontHow = `from the lamps (red rear, white head lamps), confidence ${(conf * 100).toFixed(0)} %`;
      if (conf < 0.3) warnings.push(`Front/back is uncertain (${(conf * 100).toFixed(0)} %): check the preview and rerun with --flip if the car faces backwards.`);
    } else warnings.push('No lamp colours found to tell the front from the back: check the preview and rerun with --flip if needed.');
  }
  if (opts.flip) { frontSign = -frontSign; frontHow += ', then flipped by --flip'; }
  if (frontSign < 0) {
    // Turn half round about Y: x -> -x, z -> -z.
    for (const arr of [model.pos, model.nrm]) for (let i = 0; i < arr.length; i += 3) { arr[i] = -arr[i]; arr[i + 2] = -arr[i + 2]; }
    hubs = findHubs(model, dims, []);
    geo = triangleGeometry(model);
    outer = outerShell(model, geo);
  }
  notes.push(`front: ${frontHow}`);
  const frame = { up: axes.up, front: `${frontSign > 0 ? '+' : '-'}${axes.len}` };
  notes.push(`the model's ${frame.up} is up and its ${frame.front} is the front`);
  const B = bounds(model.pos);

  // --- the roof: a dark roof that is not paint (a soft top, a black roof) looks like
  // glass to a colour test, so then the windows stay the model's own texture ---
  const roofArea = new Map();
  let roofTotal = 0, roofV = 0;
  for (let t = 0; t < nt; t++) {
    if (!outer[t] || geo.nrm[t * 3 + 1] < 0.9 || (geo.cen[t * 3 + 1] - B.lo[1]) / B.size[1] < 0.9) continue;
    const bin = binOf(t);
    roofArea.set(bin, (roofArea.get(bin) || 0) + geo.area[t]);
    roofTotal += geo.area[t];
    roofV += hsv[t * 3 + 2] * geo.area[t];
  }
  let roofBin = -1, roofBest = 0;
  for (const [bin, a] of roofArea) if (a > roofBest) { roofBest = a; roofBin = bin; }
  const roofDark = roofTotal > 0 && ((roofBin >= 1000 && roofBin <= 1001) || roofV / roofTotal < 0.35);
  let glassOn = !opts.noGlass && !(roofDark && !near(roofBin));
  if (!glassOn && !opts.noGlass) notes.push('windows: the roof is dark and not the paint colour (a soft top or black roof), so the windows keep the model\'s own texture');

  // --- cut the wheels, then roles ---
  const { part, deleted } = cutWheels();
  const roles = new Int8Array(nt).fill(-1);
  const zF = (hubs[0].z + hubs[1].z) / 2, zR = (hubs[2].z + hubs[3].z) / 2;
  const L = B.size[2];
  for (let t = 0; t < nt; t++) {
    if (part[t] < 0) continue;
    const [h, s, v] = [hsv[t * 3], hsv[t * 3 + 1], hsv[t * 3 + 2]];
    if (part[t] > 0) {
      const hb = hubs[part[t] - 1];
      const d = Math.hypot(geo.cen[t * 3 + 2] - hb.z, geo.cen[t * 3 + 1] - hb.y) / hb.r;
      const dark = !textured || v < 0.3;
      roles[t] = d > 0.7 && dark ? R.tyre : !textured || (s < 0.2 && v > 0.45) ? R.wheel_alloy : R.authored;
      continue;
    }
    if (!textured) { roles[t] = R.authored; continue; }
    const y = (geo.cen[t * 3 + 1] - B.lo[1]) / B.size[1], z = geo.cen[t * 3 + 2];
    const atFront = z > B.hi[2] - 0.2 * L, atRear = z < B.lo[2] + 0.2 * L;
    if (outer[t] && !paintIsRed && atRear && (h < 20 || h > 340) && s > 0.45 && v > 0.25 && y > 0.3 && y < 0.85) roles[t] = R.lamp_rear;
    else if (outer[t] && !paintIsWhite && atFront && s < 0.2 && v > 0.75 && y > 0.2 && y < 0.7) roles[t] = R.lamp_front;
    else if (outer[t] && !paintIsAmber && (atFront || atRear) && h >= 20 && h <= 50 && s > 0.6 && v > 0.5 && y < 0.7) roles[t] = R.lamp_amber;
    else if (near(binOf(t)) && !opts.noPaint) roles[t] = R.paint;
    else if (glassOn && outer[t] && y > 0.5 && v < 0.35 && s < 0.4 && z < zF + 0.05 * L && z > zR - 0.15 * L && Math.abs(geo.nrm[t * 3 + 1]) < 0.97) roles[t] = opts.clearGlass ? R.glass : R.glass_dark;
    else if (hsv[t * 3 + 2] < 0.06) roles[t] = -1; // too dark to tell: neighbours decide
    else roles[t] = R.authored;
  }
  const weld = weldIds(model.pos);
  const bodyIdx = model.idx;
  smooth(roles, bodyIdx, weld, [R.paint, R.authored, opts.clearGlass ? R.glass : R.glass_dark], 2);
  for (let t = 0; t < nt; t++) if (roles[t] < 0) roles[t] = R.authored;

  // Sanity: a lamp role that covers too much of the body is a mistake.
  const areaBy = new Float64Array(ROLES.length);
  let bodyArea = 0;
  for (let t = 0; t < nt; t++) if (part[t] === 0) { areaBy[roles[t]] += geo.area[t]; bodyArea += geo.area[t]; }
  for (const [role, cap] of [[R.lamp_rear, 0.04], [R.lamp_front, 0.04], [R.lamp_amber, 0.02], [R.glass_dark, 0.35], [R.glass, 0.35]]) {
    if (areaBy[role] / bodyArea > cap) {
      warnings.push(`${ROLES[role]} covered ${(100 * areaBy[role] / bodyArea).toFixed(1)} % of the body (over ${cap * 100} %): kept as the model's own texture instead.`);
      for (let t = 0; t < nt; t++) if (roles[t] === role) roles[t] = R.authored;
      areaBy[R.authored] += areaBy[role];
      areaBy[role] = 0;
    }
  }
  if (paintIsRed) warnings.push('The paint is red, so red rear lamps cannot be told from it: no lamp_rear surfaces (brake lamps will not glow).');
  if (paintIsWhite) warnings.push('The paint is white or silver, so head lamps cannot be told from it: no lamp_front surfaces.');
  if (opts.keepPaintTexture) for (let t = 0; t < nt; t++) if (roles[t] === R.paint) roles[t] = R.authored; // paint stays the texture

  // --- scale to the car file ---
  const wbModel = ((hubs[0].z - hubs[2].z) + (hubs[1].z - hubs[3].z)) / 2;
  const s = dims.wheelbase / wbModel;
  const trackModel = ((hubs[0].x - hubs[1].x) * s + (hubs[2].x - hubs[3].x) * s) / 2;
  const trackCar = (dims.trackF + dims.trackR) / 2;
  let lat = trackCar / trackModel;
  if (Math.abs(lat - 1) > 0.1) warnings.push(`The model's track is ${(trackModel).toFixed(3)} m against the car file's ${trackCar.toFixed(3)} m (${((1 / lat - 1) * 100).toFixed(0)} %): scaled across by the 10 % limit only. Check the model is this car.`);
  lat = clamp(lat, 0.9, 1.1);
  const tyreModel = (hubs.reduce((a, h) => a + h.r, 0) / 4) * s;
  let k = dims.tyreR / tyreModel;
  if (Math.abs(k - 1) > 0.15) warnings.push(`The model's tyres are ${(tyreModel * 1000).toFixed(0)} mm in radius against the car file's ${(dims.tyreR * 1000).toFixed(0)} mm: wheels resized by the 15 % limit only.`);
  k = clamp(k, 0.85, 1.15);
  const hubYModel = hubs.reduce((a, h) => a + h.y, 0) / 4;
  let v = 1;
  const heightModel = (B.hi[1] - B.lo[1]) * s;
  if (opts.height_m) {
    v = opts.height_m / heightModel;
    if (Math.abs(v - 1) > 0.1) warnings.push(`The model is ${heightModel.toFixed(3)} m tall against the published ${opts.height_m} m: scaled up/down by the 10 % limit only.`);
    v = clamp(v, 0.9, 1.1);
  }
  const zMid = (zF + zR) / 2;
  const xMid = hubs.reduce((a, h) => a + h.x, 0) / 4;
  const toOut = (x, y, z) => [(x - xMid) * s * lat, (y - hubYModel) * s * v + dims.tyreR, (z - zMid) * s];
  const hubsM = hubs.map((h) => toOut(h.x, h.y, h.z));
  // The physics puts each hub at the same height, so level the hubs.
  for (const hm of hubsM) hm[1] = dims.tyreR;

  // Transform vertices. Wheel vertices: about their hub, wheel scale k.
  const nv = model.pos.length / 3;
  const vpart = new Int8Array(nv).fill(-1);
  for (let t = 0; t < nt; t++) for (let j = 0; j < 3; j++) { const vi = model.idx[t * 3 + j]; if (part[t] >= 0 && vpart[vi] < 0) vpart[vi] = part[t]; }
  const out = new Float32Array(model.pos.length);
  const outN = new Float32Array(model.nrm.length);
  for (let vi = 0; vi < nv; vi++) {
    const [x, y, z] = [model.pos[vi * 3], model.pos[vi * 3 + 1], model.pos[vi * 3 + 2]];
    let p = toOut(x, y, z);
    const w = vpart[vi];
    if (w > 0) {
      const h = hubs[w - 1], hm = hubsM[w - 1];
      const hp = toOut(h.x, h.y, h.z);
      p = [hm[0] + (p[0] - hp[0]) * k, hm[1] + (p[1] - hp[1]) * k, hm[2] + (p[2] - hp[2]) * k];
    }
    out.set(p, vi * 3);
    const nx = model.nrm[vi * 3] / lat, ny = model.nrm[vi * 3 + 1] / v, nz = model.nrm[vi * 3 + 2];
    const l = Math.hypot(nx, ny, nz) || 1;
    outN.set([nx / l, ny / l, nz / l], vi * 3);
  }
  model.pos = out;
  model.nrm = outN;

  // A vertex shared by a wheel and the body (or two roles) is split later, per part and role.
  const ob = bounds(out);
  let bodyMinY = Infinity;
  for (let t = 0; t < nt; t++) if (part[t] === 0) for (let j = 0; j < 3; j++) bodyMinY = Math.min(bodyMinY, out[model.idx[t * 3 + j] * 3 + 1]);

  const paintHex = '#' + measured.map((c) => Math.round(clamp(c, 0, 1) * 255).toString(16).padStart(2, '0')).join('');
  const roleArea = Object.fromEntries(ROLES.map((r, i) => [r, areaBy[i] / bodyArea]).filter(([, a]) => a > 0));
  const report = {
    notes,
    warnings,
    frame,
    deletedTriangles: deleted,
    scale: { metresPerUnit: s, across: lat, wheels: k, vertical: v },
    model: {
      length_m: ob.size[2], width_m: ob.size[0], height_m: ob.size[1],
      wheelbase_m: dims.wheelbase,
      track_m: trackModel, track_after_m: trackModel * lat,
      tyre_radius_m: tyreModel, tyre_radius_after_m: tyreModel * k,
      ground_clearance_m: bodyMinY,
      height_before_m: heightModel,
    },
    car: { wheelbase_m: dims.wheelbase, track_front_m: dims.trackF, track_rear_m: dims.trackR, tyre_radius_m: dims.tyreR, hub_height_m: dims.hubHeight },
    paintMeasured: paintHex,
    roleShareOfBody: roleArea,
    hubs_m: hubsM,
  };
  return { part, roles, hubsM, paintHex, report };
}

// Read a glTF/GLB and flatten every triangle primitive into one triangle soup in
// world space, keeping each vertex's UV and the material it came from.
import { NodeIO } from '@gltf-transform/core';
import { ALL_EXTENSIONS } from '@gltf-transform/extensions';
import { MeshoptDecoder } from 'meshoptimizer';
import { decode as decodePng } from 'fast-png';
import jpeg from 'jpeg-js';

export async function makeIO() {
  await MeshoptDecoder.ready;
  return new NodeIO().registerExtensions(ALL_EXTENSIONS).registerDependencies({ 'meshopt.decoder': MeshoptDecoder });
}

function mat4MulPoint(m, x, y, z) {
  return [m[0] * x + m[4] * y + m[8] * z + m[12], m[1] * x + m[5] * y + m[9] * z + m[13], m[2] * x + m[6] * y + m[10] * z + m[14]];
}
function mat4MulDir(m, x, y, z) {
  return [m[0] * x + m[4] * y + m[8] * z, m[1] * x + m[5] * y + m[9] * z, m[2] * x + m[6] * y + m[10] * z];
}
function det3(m) {
  return m[0] * (m[5] * m[10] - m[9] * m[6]) - m[4] * (m[1] * m[10] - m[9] * m[2]) + m[8] * (m[1] * m[6] - m[5] * m[2]);
}

/** Decode an embedded image to RGBA8, or null when the format is not readable here. */
export function decodeImage(bytes, mime) {
  if (!bytes) return null;
  try {
    const isPng = mime === 'image/png' || (bytes[0] === 0x89 && bytes[1] === 0x50);
    const isJpeg = mime === 'image/jpeg' || (bytes[0] === 0xff && bytes[1] === 0xd8);
    if (isPng) {
      const p = decodePng(bytes);
      const n = p.width * p.height;
      const out = new Uint8Array(n * 4);
      const ch = p.channels;
      const src = p.data;
      const scale = p.depth === 16 ? 1 / 257 : 1;
      for (let i = 0; i < n; i++) {
        const r = src[i * ch] * scale;
        out[i * 4] = r;
        out[i * 4 + 1] = ch >= 3 ? src[i * ch + 1] * scale : r;
        out[i * 4 + 2] = ch >= 3 ? src[i * ch + 2] * scale : r;
        out[i * 4 + 3] = ch === 4 ? src[i * ch + 3] * scale : ch === 2 ? src[i * ch + 1] * scale : 255;
      }
      return { width: p.width, height: p.height, data: out };
    }
    if (isJpeg) {
      const j = jpeg.decode(bytes, { useTArray: true, formatAsRGBA: true, maxMemoryUsageInMB: 2048 });
      return { width: j.width, height: j.height, data: j.data };
    }
  } catch (e) {
    return null;
  }
  return null;
}

/**
 * Load a model. Returns {pos: Float32Array(n*3), nrm: Float32Array(n*3) | null per vertex,
 * uv: Float32Array(n*2), mat: Int32Array(n) (material slot), idx: Uint32Array(t*3),
 * materials: [{name, factor:[r,g,b,a], image:{bytes,mime,decoded}|null, normal:{bytes,mime}|null, mr:{bytes,mime}|null}],
 * warnings: []}.
 */
export async function loadModel(path) {
  const io = await makeIO();
  const doc = await io.read(path);
  const root = doc.getRoot();
  const warnings = [];
  const matSlots = new Map();
  const materials = [];
  const slotFor = (material) => {
    if (matSlots.has(material ?? null)) return matSlots.get(material ?? null);
    const slot = materials.length;
    matSlots.set(material ?? null, slot);
    const tex = (t) => (t ? { bytes: t.getImage(), mime: t.getMimeType(), name: t.getName() || t.getURI() } : null);
    if (!material) {
      materials.push({ name: 'default', factor: [0.8, 0.8, 0.8, 1], image: null, normal: null, mr: null });
    } else {
      const image = tex(material.getBaseColorTexture());
      if (image) {
        image.decoded = decodeImage(image.bytes, image.mime);
        if (!image.decoded) warnings.push(`Material "${material.getName()}": its base colour image (${image.mime}) cannot be read here, so surfaces are sorted by shape only.`);
      }
      materials.push({
        name: material.getName() || `material_${slot}`,
        factor: material.getBaseColorFactor(),
        image,
        normal: tex(material.getNormalTexture()),
        mr: tex(material.getMetallicRoughnessTexture()),
        metallic: material.getMetallicFactor(),
        roughness: material.getRoughnessFactor(),
      });
    }
    return slot;
  };

  const P = [], N = [], U = [], M = [], I = [];
  let base = 0;
  let missingNormals = false;
  for (const scene of root.listScenes().length ? [root.getDefaultScene() || root.listScenes()[0]] : []) {
    scene.traverse((node) => {
      const mesh = node.getMesh();
      if (!mesh) return;
      const m = node.getWorldMatrix();
      const flip = det3(m) < 0;
      for (const prim of mesh.listPrimitives()) {
        if (prim.getMode() !== 4) {
          warnings.push(`Skipped a primitive with draw mode ${prim.getMode()} (only triangle lists are read).`);
          continue;
        }
        const pa = prim.getAttribute('POSITION');
        if (!pa) continue;
        const na = prim.getAttribute('NORMAL');
        const ua = prim.getAttribute('TEXCOORD_0');
        const slot = slotFor(prim.getMaterial());
        const count = pa.getCount();
        const t = [0, 0, 0];
        for (let v = 0; v < count; v++) {
          pa.getElement(v, t);
          P.push(...mat4MulPoint(m, t[0], t[1], t[2]));
          if (na) {
            na.getElement(v, t);
            const d = mat4MulDir(m, t[0], t[1], t[2]);
            const l = Math.hypot(d[0], d[1], d[2]) || 1;
            N.push(d[0] / l, d[1] / l, d[2] / l);
          } else {
            N.push(0, 0, 0);
            missingNormals = true;
          }
          if (ua) {
            const uv = ua.getElement(v, [0, 0]);
            U.push(uv[0], uv[1]);
          } else U.push(0, 0);
          M.push(slot);
        }
        const ia = prim.getIndices();
        const tri = ia ? ia.getCount() : count;
        for (let k = 0; k + 2 < tri; k += 3) {
          const a = ia ? ia.getScalar(k) : k, b = ia ? ia.getScalar(k + 1) : k + 1, c = ia ? ia.getScalar(k + 2) : k + 2;
          if (flip) I.push(base + a, base + c, base + b);
          else I.push(base + a, base + b, base + c);
        }
        base += count;
      }
    });
  }
  if (I.length === 0) throw new Error(`${path}: no triangles found`);
  const model = {
    pos: Float32Array.from(P),
    nrm: Float32Array.from(N),
    uv: Float32Array.from(U),
    mat: Int32Array.from(M),
    idx: Uint32Array.from(I),
    materials,
    warnings,
    generator: root.getAsset().generator || '',
  };
  if (missingNormals) computeNormals(model);
  return model;
}

/** Area-weighted vertex normals over welded positions (for models without normals). */
export function computeNormals(model) {
  const { pos, idx } = model;
  const nrm = new Float32Array(pos.length);
  for (let t = 0; t < idx.length; t += 3) {
    const a = idx[t] * 3, b = idx[t + 1] * 3, c = idx[t + 2] * 3;
    const ux = pos[b] - pos[a], uy = pos[b + 1] - pos[a + 1], uz = pos[b + 2] - pos[a + 2];
    const vx = pos[c] - pos[a], vy = pos[c + 1] - pos[a + 1], vz = pos[c + 2] - pos[a + 2];
    const nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    for (const v of [a, b, c]) {
      nrm[v] += nx; nrm[v + 1] += ny; nrm[v + 2] += nz;
    }
  }
  for (let v = 0; v < nrm.length; v += 3) {
    const l = Math.hypot(nrm[v], nrm[v + 1], nrm[v + 2]) || 1;
    nrm[v] /= l; nrm[v + 1] /= l; nrm[v + 2] /= l;
  }
  model.nrm = nrm;
}

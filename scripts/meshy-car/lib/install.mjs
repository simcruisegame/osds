// Install an imported car into a game folder: a checkout or an installed OSDS
// (both read data/cars/<id>.json and Content/Vehicles/CarPresentation.json from
// disk; see scripts/package.ps1). The presentation file is edited as text so
// every other car's entry keeps its exact formatting.
import fs from 'node:fs';
import path from 'node:path';

export const MARK = 'scripts/meshy-car';

export function findGameRoot(start) {
  let dir = path.resolve(start);
  for (;;) {
    if (fs.existsSync(path.join(dir, 'data', 'cars')) && fs.existsSync(path.join(dir, 'Content', 'Vehicles', 'CarPresentation.json'))) return dir;
    const up = path.dirname(dir);
    if (up === dir) throw new Error('no game folder found (data/cars and Content/Vehicles/CarPresentation.json); pass --game <dir>');
    dir = up;
  }
}

/** End index (exclusive) of the JSON value that starts at text[start] ('{'). */
function valueEnd(text, start) {
  let depth = 0, inStr = false;
  for (let i = start; i < text.length; i++) {
    const c = text[i];
    if (inStr) {
      if (c === '\\') i++;
      else if (c === '"') inStr = false;
    } else if (c === '"') inStr = true;
    else if (c === '{' || c === '[') depth++;
    else if (c === '}' || c === ']') {
      depth--;
      if (depth === 0) return i + 1;
    }
  }
  throw new Error('unbalanced JSON');
}

const indent = (json, pad) => json.split('\n').map((l, i) => (i ? pad + l : l)).join('\n');

export function setPresentationEntry(text, id, profile, force) {
  const doc = JSON.parse(text);
  if (!doc.cars || typeof doc.cars !== 'object') throw new Error('CarPresentation.json has no "cars" object');
  const existing = doc.cars[id];
  if (existing && !String(existing._comment || '').includes(MARK) && !force)
    throw new Error(`"${id}" is already a car in the game that this tool did not make; give the car file another id (or --force)`);
  const value = indent(JSON.stringify(profile, null, 1), '  ');
  let next;
  if (existing) {
    const re = new RegExp(`\\n(\\s*)"${id}"\\s*:\\s*\\{`);
    const m = re.exec(text);
    if (!m) throw new Error(`could not find the "${id}" entry in CarPresentation.json`);
    const start = m.index + m[0].length - 1;
    next = text.slice(0, start) + value + text.slice(valueEnd(text, start));
  } else {
    const m = /"cars"\s*:\s*\{/.exec(text);
    const empty = Object.keys(doc.cars).length === 0;
    next = text.slice(0, m.index + m[0].length) + `\n  "${id}": ${value}${empty ? '\n ' : ','}` + text.slice(m.index + m[0].length);
  }
  // Every other entry must be unchanged.
  const after = JSON.parse(next);
  const strip = (d) => JSON.stringify({ ...d, cars: Object.fromEntries(Object.entries(d.cars).filter(([k]) => k !== id)) });
  if (strip(after) !== strip(doc) || JSON.stringify(after.cars[id]) !== JSON.stringify(profile)) throw new Error('editing CarPresentation.json went wrong; nothing was written');
  return next;
}

export function installCar({ game, id, car, carPath, profile, collision, rel, force }) {
  const warnings = [];
  const files = [];
  const carTarget = path.join(game, 'data', 'cars', `${id}.json`);
  const presPath = path.join(game, 'Content', 'Vehicles', 'CarPresentation.json');
  const presText = fs.readFileSync(presPath, 'utf8');
  const nextPres = setPresentationEntry(presText, id, profile, force); // checks the id first
  if (fs.existsSync(carTarget) && path.resolve(carTarget) !== path.resolve(carPath)) {
    const old = JSON.parse(fs.readFileSync(carTarget, 'utf8'));
    if (old._imported_by !== MARK && !force) throw new Error(`data/cars/${id}.json already exists and this tool did not make it; give the car another id (or --force)`);
  }
  const out = { ...car };
  out._imported_by = MARK;
  out.model_scene = `${rel}/body.gltf`;
  out.drivable = true;
  out.collision_box = collision.box;
  out.collision_box_y = collision.y;
  out.sources = { ...(car.sources || {}) };
  out.sources.collision_box = `Fitted to the imported model's body by ${MARK}: 94 % of its width, 93 % of its length, the lower 62 % of its height above the ground clearance (estimate).`;
  fs.writeFileSync(carTarget, JSON.stringify(out, null, 1) + '\n');
  files.push(path.relative(game, carTarget).split(path.sep).join('/'));
  const backup = presPath + '.before-meshy-car';
  if (!fs.existsSync(backup)) fs.writeFileSync(backup, presText);
  fs.writeFileSync(presPath, nextPres);
  files.push('Content/Vehicles/CarPresentation.json');
  files.push(`${rel}/`);
  return { files, warnings };
}

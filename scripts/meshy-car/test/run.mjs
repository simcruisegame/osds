// Offline test of the Meshy importer on Meshy-like copies of the game's own NB
// model (one fused mesh, one atlas, other sizes and facings), whose true size
// is the nb2001 car file. Prints one line per case, one ERROR line per failure
// and the totals; full logs go to build/check-logs/meshy-car/.
//
//   bun scripts/meshy-car/test/run.mjs [--break=flip]   (--break=flip turns every car round: every case must fail)
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { spawnSync } from 'node:child_process';
import { loadModel } from '../lib/load.mjs';

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, '../../..');
const logs = path.join(root, 'build', 'check-logs', 'meshy-car');
const work = path.join(logs, 'work');
fs.rmSync(work, { recursive: true, force: true });
fs.mkdirSync(work, { recursive: true });
const breakFlip = process.argv.includes('--break=flip');
const bun = process.execPath;
const source = path.join(root, 'data/art/traffic/miata_nb-5d103c56/scene.gltf');
const nb = JSON.parse(fs.readFileSync(path.join(root, 'data/cars/nb2001.json'), 'utf8'));
const tyreR = (nb.rim_in * 0.0254) / 2 + nb.tire_width_m * nb.tire_aspect_ratio;

const cases = [
  { name: 'green, faces +x', paint: '#1f4a36', front: '+x', size: 2 },
  { name: 'red, faces -z', paint: '#a8121a', front: '-z', size: 1.3 },
  { name: 'white, faces -x', paint: '#e8e8e4', front: '-x', size: 1 },
];
let failed = 0, passed = 0;
const errors = [];
for (const c of cases) {
  const slug = c.name.replace(/\W+/g, '-');
  const glb = path.join(work, `${slug}.glb`);
  const game = path.join(work, slug);
  fs.mkdirSync(path.join(game, 'data/cars'), { recursive: true });
  fs.mkdirSync(path.join(game, 'Content/Vehicles'), { recursive: true });
  const pres = fs.readFileSync(path.join(root, 'Content/Vehicles/CarPresentation.json'), 'utf8');
  fs.writeFileSync(path.join(game, 'Content/Vehicles/CarPresentation.json'), pres);
  const car = { ...nb, id: 'meshy_test', name: 'Meshy test' };
  const carPath = path.join(work, `${slug}.json`);
  fs.writeFileSync(carPath, JSON.stringify(car, null, 1));
  const log = [];
  const run = (args) => {
    const r = spawnSync(bun, args, { encoding: 'utf8', cwd: root });
    log.push(`$ bun ${args.join(' ')}`, r.stdout, r.stderr);
    return r;
  };
  run([path.join(here, 'make-meshy-like.mjs'), source, glb, `--paint=${c.paint}`, `--front=${c.front}`, `--size=${c.size}`]);
  const r = run([path.join(here, '..', 'meshy-car.mjs'), '--car', carPath, '--glb', glb, '--game', game, '--steering-ratio', '15', ...(breakFlip ? ['--flip'] : [])]);
  const fails = [];
  if (r.status !== 0) fails.push(`the importer exited with ${r.status}`);
  else {
    const out = path.join(game, 'data/art/player/meshy_test');
    const imp = JSON.parse(fs.readFileSync(path.join(out, 'import.json'), 'utf8'));
    const m = await loadModel(path.join(out, 'body.gltf'));
    // Front: the fixture's own front axis must come out as +Z.
    if (imp.report.frame.front !== c.front || imp.report.frame.up !== '+y') fails.push(`faces the wrong way: the tool took the model's ${imp.report.frame.front} as the front, the fixture's front is ${c.front}`);
    // Role check: rear lamps behind the axles, head lamps ahead of them.
    const centroid = (role) => {
      let z = 0, n = 0;
      for (let t = 0; t < m.idx.length; t += 3) {
        if (m.materials[m.mat[m.idx[t]]].name.split('.')[0] !== role) continue;
        z += m.pos[m.idx[t] * 3 + 2]; n++;
      }
      return n ? z / n : NaN;
    };
    const rear = centroid('lamp_rear'), head = centroid('lamp_front');
    if (rear > 0 || head < 0) fails.push(`lamps on the wrong ends (rear lamps at z ${rear.toFixed(2)}, head lamps at z ${head.toFixed(2)})`);
    const rep = imp.report;
    const track = (nb.track_front_m + nb.track_rear_m) / 2;
    if (Math.abs(rep.model.track_after_m - track) / track > 0.02) fails.push(`track ${rep.model.track_after_m.toFixed(3)} m, car file ${track.toFixed(3)} m`);
    if (Math.abs(rep.model.tyre_radius_m - tyreR) / tyreR > 0.04) fails.push(`tyre radius found ${(rep.model.tyre_radius_m * 1000).toFixed(0)} mm, true ${(tyreR * 1000).toFixed(0)} mm`);
    // Length: the source model is 3.912 m long at the car file's wheelbase.
    if (Math.abs(rep.model.length_m - 3.912) > 0.04) fails.push(`length ${rep.model.length_m.toFixed(3)} m, expected 3.912 m`);
    if (imp.triangles.after > 150000 * 1.1) fails.push(`${imp.triangles.after} triangles, budget 150000`);
    for (const w of ['wheel_fl', 'wheel_fr', 'wheel_rl', 'wheel_rr']) if (!(imp.triangles.perPart[w]?.after > 500)) fails.push(`${w} has no triangles`);
        const hex = (h) => [1, 3, 5].map((i) => parseInt(h.slice(i, i + 2), 16));
    // The fixture shades a side panel by 0.81 to 1.04 (make-meshy-like.mjs), so the measured colour lies in that range.
    const src = hex(c.paint), got = hex(rep.paintMeasured);
    if (got.some((g, i) => g < src[i] * 0.78 - 8 || g > src[i] * 1.06 + 8)) fails.push(`paint ${rep.paintMeasured}, source ${c.paint} (x0.81 to x1.04 at side-panel shade)`);
    // Install: the other cars' entries are untouched.
    const before = JSON.parse(pres).cars, after = JSON.parse(fs.readFileSync(path.join(game, 'Content/Vehicles/CarPresentation.json'), 'utf8')).cars;
    for (const k of Object.keys(before)) if (JSON.stringify(before[k]) !== JSON.stringify(after[k])) fails.push(`CarPresentation.json entry ${k} changed`);
    if (!after.meshy_test || after.meshy_test.model !== 'data/art/player/meshy_test/body.gltf') fails.push('no presentation entry for the new car');
    const carOut = JSON.parse(fs.readFileSync(path.join(game, 'data/cars/meshy_test.json'), 'utf8'));
    if (!carOut.drivable || carOut.model_scene !== 'data/art/player/meshy_test/body.gltf') fails.push('the installed car file is not drivable or names the wrong model');
  }
  fs.writeFileSync(path.join(logs, `${slug}.log`), log.join('\n'));
  if (fails.length) {
    failed++;
    console.log(`${c.name.padEnd(22)} FAIL`);
    for (const f of fails) errors.push(`ERROR ${c.name}: ${f}`);
  } else {
    passed++;
    console.log(`${c.name.padEnd(22)} pass`);
  }
}
for (const e of errors) console.log(e);
console.log(`passed ${passed}, failed ${failed} (logs in ${logs})`);
process.exit(failed);

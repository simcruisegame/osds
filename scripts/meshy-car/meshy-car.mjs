#!/usr/bin/env bun
// Bring a Meshy car model (or any one-piece car .glb) into OSDS as a drivable car.
//
//   bun scripts/meshy-car/meshy-car.mjs --car <car.json> (--glb <model.glb> | --meshy-task <id>) [options]
//
// The car file holds the real car's data (wheelbase, track, tyres, mass, engine...);
// the /meshy-car skill writes it from published sources. This tool fits the model
// to it and installs both into the game folder. Run with --help for the options.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { loadModel } from './lib/load.mjs';
import { fitCar, carDims } from './lib/fit.mjs';
import { writeBody } from './lib/build.mjs';
import { writePreview } from './lib/preview.mjs';
import { installCar, findGameRoot } from './lib/install.mjs';

const HELP = `meshy-car: fit a Meshy car model to a car file and install it in OSDS.

Required
  --car <file>            car file (data/cars format) with the real car's data; its "id" names the car
  --glb <file>            the model (.glb or .gltf), or
  --meshy-task <id>       a Meshy task id; downloads its GLB with the key in MESHY_API_KEY

Fit
  --height-m <m>          published overall height: scales the body up or down (10 % limit)
  --front +z|-z           which way the model faces, if the lamps cannot tell
  --flip                  turn the car round (when the preview shows it backwards)
  --triangles <n>         triangle budget (default 150000, estimate from car contract v1)
  --paint <#rrggbb>       paint colour (default: measured from the model's texture)
  --paint-name <text>     paint name, e.g. "Emerald Mica (DU)"
  --paint-source <text>   where the paint colour comes from
  --metallic <0..1>       paint metallic (default 0.3, estimate)
  --keep-paint-texture    keep Meshy's painted texture on the body instead of the game's clear-coat paint
  --clear-glass           clear windows (default dark-tinted: Meshy cars are hollow inside)

Presentation
  --steering-ratio <n>    overall steering ratio, e.g. 15.2
  --steering-ratio-source <text>
  --credit <text>         who made the model and its licence, e.g. "Made with Meshy (meshy.ai) by <you>, CC BY 4.0"

Install
  --game <dir>            game folder: a checkout or an installed OSDS folder (default: this checkout)
  --no-install            only write the model, preview and report
  --force                 replace a car with the same id that this tool did not make
`;

function parseArgs(argv) {
  const o = {};
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (!a.startsWith('--')) continue;
    const k = a.slice(2);
    const flags = ['flip', 'keep-paint-texture', 'clear-glass', 'no-install', 'force', 'help'];
    if (flags.includes(k)) o[k] = true;
    else o[k] = argv[++i];
  }
  return o;
}

async function downloadMeshy(taskId, dest) {
  const key = process.env.MESHY_API_KEY;
  if (!key) throw new Error('set MESHY_API_KEY to download a Meshy task (or export the .glb from meshy.ai and pass --glb)');
  const headers = { Authorization: `Bearer ${key}` };
  const tries = [
    ['v2/tasks', (j) => j.output?.model_urls?.glb, (j) => j.status],
    ...['image-to-3d', 'multi-image-to-3d', 'text-to-3d', 'remesh', 'retexture'].map((t) => [`v1/${t}`, (j) => j.model_urls?.glb, (j) => j.status]),
  ];
  for (const [ep, glbOf, statusOf] of tries) {
    const res = await fetch(`https://api.meshy.ai/openapi/${ep}/${encodeURIComponent(taskId)}`, { headers });
    if (res.status === 404 || res.status === 400) continue;
    if (res.status === 401) throw new Error('Meshy refused the API key (401)');
    if (!res.ok) continue;
    const j = await res.json();
    if (statusOf(j) !== 'SUCCEEDED') throw new Error(`Meshy task ${taskId} is ${statusOf(j)}, not SUCCEEDED`);
    const url = glbOf(j);
    if (!url) throw new Error(`Meshy task ${taskId} has no GLB (ask for target_formats ["glb"])`);
    const glb = await fetch(url);
    if (!glb.ok) throw new Error(`downloading the GLB failed (${glb.status}); the link may have expired`);
    fs.mkdirSync(path.dirname(dest), { recursive: true });
    fs.writeFileSync(dest, Buffer.from(await glb.arrayBuffer()));
    return { endpoint: ep, task: j };
  }
  throw new Error(`no Meshy task ${taskId} found`);
}

async function main() {
  const o = parseArgs(process.argv.slice(2));
  if (o.help || !o.car || (!o.glb && !o['meshy-task'])) {
    console.log(HELP);
    process.exit(o.help ? 0 : 2);
  }
  const car = JSON.parse(fs.readFileSync(o.car, 'utf8'));
  const id = car.id;
  if (!/^[A-Za-z0-9_-]+$/.test(id || '')) throw new Error(`the car file's "id" must be letters, digits, _ or - (got ${JSON.stringify(id)})`);
  carDims(car); // fails early on missing fields
  const game = o.game ? path.resolve(o.game) : findGameRoot(path.dirname(fileURLToPath(import.meta.url)));
  const rel = `data/art/player/${id}`;
  const outDir = path.join(game, rel);
  fs.mkdirSync(outDir, { recursive: true });

  let source = o.glb, meshy = null;
  if (o['meshy-task']) {
    source = path.join(outDir, 'source', 'meshy.glb');
    meshy = await downloadMeshy(o['meshy-task'], source);
  }
  const t0 = Date.now();
  const model = await loadModel(source);
  const sourceTris = model.idx.length / 3;
  const fit = fitCar(model, car, {
    flip: !!o.flip, front: o.front, height_m: o['height-m'] ? Number(o['height-m']) : undefined,
    keepPaintTexture: !!o['keep-paint-texture'], clearGlass: !!o['clear-glass'],
  });
  const paintHex = o.paint || fit.paintHex;
  if (!/^#[0-9a-fA-F]{6}$/.test(paintHex)) throw new Error('--paint must be #rrggbb');
  const body = await writeBody(model, fit, { outDir, triangles: Number(o.triangles || 150000), paintHex });
  const previewPath = path.join(outDir, 'preview.png');
  await writePreview(body.file, previewPath, fit, paintHex);

  const r = fit.report;
  const warnings = [...model.warnings, ...r.warnings];
  const profile = {
    _comment: `Imported by scripts/meshy-car from ${meshy ? 'Meshy task ' + o['meshy-task'] : path.basename(source)} on ${new Date().toISOString().slice(0, 10)}. Report: ${rel}/import-report.md`,
    model: `${rel}/body.gltf`,
    credit: o.credit || 'Made with Meshy (meshy.ai); author and licence not given',
    steering_ratio: Number(o['steering-ratio'] || 15),
    steering_ratio_source: o['steering-ratio-source'] || (o['steering-ratio'] ? 'not given' : 'Typical rack for a passenger car (estimate; not looked up).'),
    auto_badges: true,
    paint: {
      name: o['paint-name'] || (o.paint ? 'Given colour' : 'Measured from the model'),
      base: paintHex,
      metallic: Number(o.metallic ?? 0.3),
      base_roughness: 0.38,
      flake: 0.3,
      clear_coat_roughness: 0.035,
      orange_peel: 0.3,
      source: o['paint-source'] || (o.paint ? 'given on the command line' : `median of the model's own door-panel colour (${fit.paintHex}), which carries Meshy's baked light (estimate)`),
    },
    roles: body.materials,
  };
  const collision = {
    // Godot frame [width, height, length], centre height above the ground (estimates from the fitted body)
    box: [round(r.model.width_m * 0.94), round((r.model.height_m - r.model.ground_clearance_m) * 0.62), round(r.model.length_m * 0.93)],
    y: round(r.model.ground_clearance_m + (r.model.height_m - r.model.ground_clearance_m) * 0.31),
  };
  const provenance = {
    contract: 1,
    body: {
      made_by: 'importer', tool: 'scripts/meshy-car', source: meshy ? `Meshy task ${o['meshy-task']} (${meshy.endpoint})` : path.basename(source),
      generator: model.generator, licence: o.credit ? o.credit : 'not given', date: new Date().toISOString().slice(0, 10),
    },
  };

  let installed = null;
  if (!o['no-install']) {
    installed = installCar({ game, id, car, carPath: path.resolve(o.car), profile, collision, rel, force: !!o.force });
    warnings.push(...installed.warnings);
  }
  fs.writeFileSync(path.join(outDir, 'provenance.json'), JSON.stringify(provenance, null, 2) + '\n');
  const report = makeReport({ id, car, r, body, warnings, sourceTris, paintHex, fit, installed, rel, seconds: (Date.now() - t0) / 1000 });
  fs.writeFileSync(path.join(outDir, 'import-report.md'), report);
  fs.writeFileSync(path.join(outDir, 'import.json'), JSON.stringify({ id, report: r, triangles: body.triangles, materials: body.materials, textures: body.textures, warnings, installed }, null, 2) + '\n');

  // Short output for an agent or a player.
  console.log(`meshy-car ${id}: ${sourceTris} -> ${body.triangles.after} triangles, scale ${r.scale.metresPerUnit.toFixed(4)} m/unit, across x${r.scale.across.toFixed(3)}, wheels x${r.scale.wheels.toFixed(3)}`);
  console.log(`  model ${r.model.length_m.toFixed(3)} x ${r.model.width_m.toFixed(3)} x ${r.model.height_m.toFixed(3)} m (L x W x H), tyre radius ${(r.model.tyre_radius_m * 1000).toFixed(0)} mm -> ${(r.car.tyre_radius_m * 1000).toFixed(0)}, track ${r.model.track_m.toFixed(3)} -> ${r.model.track_after_m.toFixed(3)} m`);
  console.log(`  ${r.notes.find((n) => n.startsWith('front')) || ''}; paint ${paintHex}`);
  console.log(`  roles: ${Object.entries(r.roleShareOfBody).map(([k, v]) => `${k} ${(v * 100).toFixed(1)}%`).join(', ')}`);
  for (const w of warnings) console.log(`WARNING ${w}`);
  if (installed) console.log(`  installed: ${installed.files.join(', ')}`);
  console.log(`  preview: ${previewPath}`);
  console.log(`  report:  ${path.join(outDir, 'import-report.md')}`);
}

const round = (x) => Math.round(x * 1000) / 1000;

function makeReport({ id, car, r, body, warnings, sourceTris, paintHex, installed, rel, seconds }) {
  const pct = (a, b) => `${(((a - b) / b) * 100).toFixed(1)} %`;
  const L = [];
  L.push(`# ${car.name || id}: Meshy import report`, '');
  L.push(`Made by scripts/meshy-car on ${new Date().toISOString().slice(0, 16).replace('T', ' ')} UTC in ${seconds.toFixed(1)} s. Model: \`${rel}/body.gltf\`. Check picture: \`preview.png\` (top left: left side as textured; top right: left side by role; bottom left: from above, front to the right, green dots are the hubs; bottom right: the nose by role; grid lines every metre).`, '');
  L.push('## Size against the car file', '');
  L.push('| | Model (after fit) | Car file | Note |', '|---|---|---|---|');
  L.push(`| Wheelbase | ${r.model.wheelbase_m.toFixed(3)} m | ${r.car.wheelbase_m.toFixed(3)} m | fitted exactly (${r.scale.metresPerUnit.toFixed(4)} m per model unit) |`);
  L.push(`| Track (mean) | ${r.model.track_m.toFixed(3)} m -> ${r.model.track_after_m.toFixed(3)} m | ${((r.car.track_front_m + r.car.track_rear_m) / 2).toFixed(3)} m | scaled across by ${r.scale.across.toFixed(3)} |`);
  L.push(`| Tyre radius | ${(r.model.tyre_radius_m * 1000).toFixed(0)} mm -> ${(r.model.tyre_radius_after_m * 1000).toFixed(0)} mm | ${(r.car.tyre_radius_m * 1000).toFixed(0)} mm | wheels scaled by ${r.scale.wheels.toFixed(3)} |`);
  L.push(`| Length | ${r.model.length_m.toFixed(3)} m | ${car.length_m ?? '-'} | ${car.length_m ? pct(r.model.length_m, car.length_m) : 'add the published length to check the proportions'} |`);
  L.push(`| Width | ${r.model.width_m.toFixed(3)} m | ${car.width_m ?? '-'} | ${car.width_m ? pct(r.model.width_m, car.width_m) : 'includes mirrors'} |`);
  L.push(`| Height | ${r.model.height_m.toFixed(3)} m | ${car.height_m ?? '-'} | vertical scale ${r.scale.vertical.toFixed(3)} |`);
  L.push(`| Ground clearance | ${(r.model.ground_clearance_m * 1000).toFixed(0)} mm | | lowest body point |`, '');
  if (Number.isFinite(r.car.hub_height_m) && Math.abs(r.car.hub_height_m - r.car.tyre_radius_m) > 0.02)
    warnings.push(`The car file's hub height (mount_height_m - static_length_m = ${r.car.hub_height_m.toFixed(3)} m) is not the tyre radius (${r.car.tyre_radius_m.toFixed(3)} m): the car will float or sink. Set mount_height_m = ${(r.car.tyre_radius_m + car.static_length_m).toFixed(4)}.`);
  L.push('## Mesh', '');
  L.push(`- Triangles: ${sourceTris} in the source, ${body.triangles.after} written (${Object.entries(body.triangles.perPart).map(([k, v]) => `${k} ${v.after}`).join(', ')}). ${r.deletedTriangles} triangles joining a tyre to the body were dropped.`);
  L.push(`- Textures: ${body.textures.map((t) => `${t.uri} ${t.w}x${t.h}${t.resized ? ' (reduced)' : ''}`).join(', ') || 'none'}.`);
  L.push(`- Materials and roles: ${Object.entries(body.materials).map(([k, v]) => `\`${k}\` ${v}`).join(', ')}.`);
  L.push(`- Share of the body by role: ${Object.entries(r.roleShareOfBody).map(([k, v]) => `${k} ${(v * 100).toFixed(1)} %`).join(', ')}.`);
  L.push(`- Paint: ${paintHex} (measured from the model: ${r.paintMeasured}). The paint surfaces use the game's clear-coat paint in this colour, not Meshy's texture, so the baked shine is gone there.`, '');
  L.push('## How it was fitted', '');
  for (const n of r.notes) L.push(`- ${n}`);
  L.push(`- Hubs (m, +X left, +Y up, +Z front): ${r.hubs_m.map((h) => `[${h.map((x) => x.toFixed(3)).join(', ')}]`).join(' ')}`, '');
  L.push('## Warnings', '');
  if (!warnings.length) L.push('- none');
  for (const w of warnings) L.push(`- ${w}`);
  L.push('', '## Installed', '');
  if (installed) for (const f of installed.files) L.push(`- \`${f}\``);
  else L.push('- not installed (--no-install)');
  L.push('', 'Start the game, pick the car with **Car** in the road atlas (Tab), or run with `-OsdsCar=' + id + '`. The model has no steering wheel or dials, so the driver view shows the chase view.', '');
  return L.join('\n');
}

main().catch((e) => {
  console.log(`ERROR ${e.message}`);
  process.exit(1);
});

// Replays the recorded Big Sur cache with the same tile command as the game.
// Usage: bun lab/check-tile-feature-cache.mjs <OfflineQA-MapCache> [atlas.exe]
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {gunzipSync} from 'node:zlib';

const fixture = process.argv[2];
assert.ok(fixture, 'Pass the recorded Big Sur OfflineQA-MapCache directory');
const root = fs.mkdtempSync(path.join(os.tmpdir(), 'osds-big-sur-features-'));
const atlas = fileURLToPath(new URL('../helper/atlas.mjs', import.meta.url));
const executable = process.argv[3];
const tiles = [[10576, 25653, 6], [10576, 25654, 4]];
const env = {...process.env, OSDS_MAP_OFFLINE:'1'};

function tile(x, y, ...flags) {
 const run = spawnSync(executable ?? process.execPath, [...(executable ? [] : [atlas]), 'tile', root, x, y, ...flags], {
  env, encoding:'utf8', maxBuffer:8*1024*1024,
 });
 assert.ifError(run.error);
 assert.equal(run.status, 0, run.stderr);
 const {tile_feature_cache: stats, ...payload} = JSON.parse(run.stdout);
 assert.equal(payload.requests, 0);
 return {stats, payload};
}

const generated = {hits:0, generated:1};
const reused = {hits:1, generated:0};
try {
 fs.cpSync(fixture, root, {recursive:true, filter:file=>!path.basename(file).startsWith('tile-features-')});
 const cold = tiles.map(([x,y,roads]) => {
  const result = tile(x,y);
  assert.equal(result.payload.roads.length, roads);
  assert.equal(result.payload.road_grade.source, 'USGS 3DEP 1/3 arc-second');
  assert.equal(result.payload.road_grade.measuredVertices, 4225);
  return result;
 });
 for (let i=0;i<tiles.length;i++) {
  const [x,y] = tiles[i];
  const warm = tile(x,y);
  assert.deepEqual(warm.payload, cold[i].payload);
  assert.deepEqual(cold[i].stats, generated, 'First visit should generate static features');
  assert.deepEqual(warm.stats, reused, 'Revisit should skip static feature generation');
 }

 const [x,y] = tiles[0];
 const variant = tile(x,y,'--without-lane-counts');
 assert.deepEqual(variant.stats, reused);
 assert.equal(variant.payload.road_lanes.status, 'off');

 const generatedDir = path.join(root,'.tile-features');
 const entry = path.join(generatedDir, fs.readdirSync(generatedDir).find(name => /^tile-features-v\d+-10576-25653\.json$/.test(name)));
 const record = JSON.parse(fs.readFileSync(entry,'utf8'));
 record.payload = '{}';
 fs.writeFileSync(entry, JSON.stringify(record));
 const repaired = tile(x,y);
 assert.deepEqual(repaired.stats, generated);
 assert.deepEqual(repaired.payload, cold[0].payload);
 assert.deepEqual(tile(x,y).stats, reused);

 // A changed vector payload must invalidate both generated entries for this
 // z14 source tile. Append an unknown protobuf field so the features stay equal.
 const vectorFile = path.join(root, 'v-2644-6413');
 const vector = fs.readFileSync(vectorFile);
 const plain = vector[0]===31 ? gunzipSync(vector) : vector;
 fs.writeFileSync(vectorFile, Buffer.concat([plain, Buffer.from([0x08, 0x01])]));
 for (let i=0;i<tiles.length;i++) {
  const changed = tile(...tiles[i].slice(0,2));
  assert.deepEqual(changed.stats, generated);
  assert.deepEqual(changed.payload.roads, cold[i].payload.roads);
 }
 console.log('PASS Big Sur: two cold generations, two reuse hits, full tile parity, optional lane status, corrupt entry recovery, source invalidation, zero requests');
} finally {
 fs.rmSync(root, {recursive:true, force:true});
}

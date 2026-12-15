// The towns of a map tile (helper/towns.mjs) on a made-up tile: no network.
//   bun test ./lab/test-towns.mjs
import assert from 'node:assert/strict';
import {test} from 'node:test';
import {towns, townsOfTile} from '../helper/towns.mjs';

const place = (cls, name, x, y) => ({properties: {class: cls, name}, extent: 4096, loadGeometry: () => [[{x, y}]]});
const tile = list => ({layers: {place: {length: list.length, feature: i => list[i]}}});

test('cities, towns and villages inside the tile, with their place', () => {
 const out = townsOfTile(tile([place('town', 'Middle', 2048, 2048), place('state', 'A State', 9, 9), place('suburb', 'Part', 9, 9),
  place('village', 'Next tile', 4100, 5), place('city', '', 5, 5)]), 512, 512);
 assert.deepEqual(out.map(t => t.title), ['Middle']);
 // Tile 512, 512 of zoom 10 starts at 0, 0 and is 0.3516 degrees wide.
 assert.ok(Math.abs(out[0].lon - 0.17578) < 1e-4 && Math.abs(out[0].lat + 0.17578) < 1e-4, JSON.stringify(out[0]));
});

test('a tile with no places has no towns', () => assert.deepEqual(townsOfTile({layers: {}}, 1, 1), []));

test('no network is an error, not an empty list', async () => {
 await assert.rejects(towns(-96, 40, async () => { throw Error('offline'); }), /offline/);
});

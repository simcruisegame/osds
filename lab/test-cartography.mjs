// bun test ./lab/test-cartography.mjs
import assert from 'node:assert/strict';
import {test} from 'node:test';
import Pbf from 'pbf';
import {cartography} from '../helper/cartography.mjs';

test('street labels use the visible part of a road crossing a tile edge', async () => {
 const tile = new Pbf();
 tile.writeMessage(3, (_, layer) => {
  layer.writeStringField(1, 'transportation_name');
  layer.writeMessage(2, (_, feature) => {
   feature.writePackedVarint(2, [0, 0]);
   feature.writeVarintField(3, 2);
   // Move to (3000, 1200), then draw to (4200, 1200) in the tile buffer.
   feature.writePackedVarint(4, [9, 6000, 2400, 10, 2400, 0]);
  });
  layer.writeStringField(3, 'name');
  layer.writeMessage(4, (_, value) => value.writeStringField(1, 'Maple Street'));
  layer.writeVarintField(5, 4096);
  layer.writeVarintField(15, 2);
 });
 const bytes = tile.finish();
 const read = async key => key === 'manifest'
  ? Buffer.from(JSON.stringify({tiles: ['https://example.test/{z}/{x}/{y}']}))
  : bytes;
 const map = await cartography(14, 1, 1, read);
 assert.deepEqual(map.names, [['Maple Street', 3548, 1200, 7, 0]]);
});

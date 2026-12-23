// Offline test of helper/crossings.mjs (the tile's `road_levels`). No network.
import assert from 'node:assert/strict';
import {roadLevel} from '../helper/crossings.mjs';

assert.equal(roadLevel({class:'minor'}),null);                                   // nothing to say
assert.deepEqual(roadLevel({class:'minor',brunnel:'bridge'}),[1,0]);             // a bridge without a layer
assert.deepEqual(roadLevel({class:'primary',brunnel:'bridge',layer:3}),[3,0]);   // a stack's top deck
assert.deepEqual(roadLevel({class:'primary',brunnel:'bridge',layer:-1}),[1,0]);  // a wrong layer: a bridge is never under the ground
assert.deepEqual(roadLevel({class:'primary',layer:2}),[2,0]);                    // a layer without the bridge tag
assert.deepEqual(roadLevel({class:'secondary',layer:-1}),[-1,0]);                // a sunken road
assert.deepEqual(roadLevel({class:'motorway',oneway:1}),[0,1]);                  // main lanes on the ground
assert.equal(roadLevel({class:'motorway',oneway:1,ramp:1}),null);                // a ramp may meet a street
assert.deepEqual(roadLevel({class:'motorway',ramp:1,brunnel:'bridge'}),[1,0]);
assert.deepEqual(roadLevel({class:'minor',brunnel:'bridge',layer:'x'}),[1,0]);   // not a number
console.log('crossing level checks passed');

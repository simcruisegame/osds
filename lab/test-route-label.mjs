// bun test ./lab/test-route-label.mjs
import assert from 'node:assert/strict';
import {test} from 'node:test';
import {routeLabel} from '../helper/route-label.mjs';

test('a bare number takes its network prefix', () => {
 assert.equal(routeLabel({ref: '95', network: 'us-interstate'}), 'I-95');
 assert.equal(routeLabel({ref: '1', network: 'us-highway'}), 'US 1');
 assert.equal(routeLabel({ref: '9', network: 'us-state'}), 'SR 9');
 assert.equal(routeLabel({ref: '12'}), '12');
});

test('a mapped route name stays itself, spaced the same way', () => {
 assert.equal(routeLabel({ref: 'I 95'}), 'I-95');
 assert.equal(routeLabel({ref: 'US  1'}), 'US 1');
 assert.equal(routeLabel({ref: 'FL A1A'}), 'FL A1A');
});

test('several refs give the first; no ref, no label', () => {
 assert.equal(routeLabel({ref: 'US 1;FL 5', network: 'us-highway'}), 'US 1');
 assert.equal(routeLabel({}), '');
 assert.equal(routeLabel({ref: '  '}), '');
 assert.equal(routeLabel(undefined), '');
});

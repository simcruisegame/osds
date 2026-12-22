import assert from 'node:assert/strict';
import {around} from '../helper/around.mjs';

const layerOf=list=>({length:list.length,feature:i=>list[i]});
const box=(x,y,w,back)=>{const r=[{x,y},{x:x+w,y},{x:x+w,y:y+w},{x,y:y+w}];return {type:3,extent:4096,properties:{},loadGeometry:()=>[back?r.reverse():r]}};
const way=(c,...p)=>({type:2,extent:4096,properties:{class:c},loadGeometry:()=>[p.map(([x,y])=>({x,y}))]});
// The equator's tile (0,0) of its zoom-14 cell: 1024 units and 611.5 m a tile, 2 x 2 tiles counted, 1.4957 km2.
const X=32768,Y=32768;
assert.deepEqual([X%4,Y%4],[0,0]);
const layers={
 building:layerOf([box(100,100,200),box(1500,1500,200),box(150,150,100,true),box(2100,100,200)]), // two, a courtyard, one past the neighbours
 transportation:layerOf([way('path',[0,0],[1024,0]),way('minor',[0,500],[2048,500]),way('service',[0,600],[2048,600]),way('motorway',[0,700],[2048,700]),way('path',[2100,0],[3000,0])]),
};
const a=around(layers,X,Y);
assert.equal(a.buildings,Math.round(2/1.4957));
assert.equal(a.built,.017);           // (2 x 200^2 - 100^2) of 2048^2 units
assert.equal(a.paths,+(.6115/1.4957).toFixed(1));
assert.equal(a.streets,+(1.223/1.4957).toFixed(1));
assert.deepEqual(around({},X,Y),{buildings:0,built:0,paths:0,streets:0},'nothing mapped');
// A tile in the middle counts all nine.
assert.equal(around({building:layerOf([box(100,100,50),box(2900,2900,50)])},X+1,Y+1).buildings,Math.round(2/(9*.6115**2)));
console.log('Around a tile: neighbours counted, courtyards off, service roads and motorways out.');

import assert from 'node:assert/strict';
import {streetItems} from '../helper/street-items.mjs';

const point=(x,y,subclass,props={},type=1)=>({type,extent:4096,properties:{subclass,...props},loadGeometry:()=>[[{x,y}]]});
const layerOf=list=>({length:list.length,feature:i=>list[i]});
// Tile (2,3) of its zoom-14 cell: 1024 units a tile, from (2048, 3072).
const X=16814,Y=24355;
assert.deepEqual([X%4,Y%4],[2,3]);
const rows=streetItems(layerOf([
 point(2048+512,3072+256,'waste_basket'),                     // no name: the pois rows drop it
 point(2048+100,3072+100,'bus_stop',{name:'Main & 1st'}),
 point(2048+100,3072+100,'post_office',{class:'post'}),       // a building, not a box
 point(1000,3072+100,'bicycle_parking'),                      // the next tile's
 point(3072,3072+100,'bollard'),                              // on the far edge: the next tile's too
 point(2048+10,3072+10,'shelter',{},3),                       // not a point
 point(2048,3072,'subway_entrance'),
]),X,Y);
assert.deepEqual(rows,[[[0.5,0.25],'waste_basket'],[[0.09766,0.09766],'bus_stop'],[[0,0],'subway_entrance']]);
assert.deepEqual(streetItems(undefined,X,Y),[]);
assert.equal(streetItems(layerOf(Array.from({length:900},()=>point(2100,3100,'bollard'))),X,Y).length,400,'a bounded reply');
console.log('Street items: unnamed kept, other tiles and shapes left out, bounded.');

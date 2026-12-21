import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {mappedParking,parkingRows} from '../helper/parking.mjs';

// A fake infrastructure layer: one surface lot in the tile, one garage, one lot in a neighbouring tile, one line.
const square=(x0,y0,s)=>[[{x:x0,y:y0},{x:x0+s,y:y0},{x:x0+s,y:y0+s},{x:x0,y:y0+s},{x:x0,y:y0}]];
const feature=(type,props,rings)=>({type,extent:4096,properties:props,bbox:()=>{const p=rings.flat();return[Math.min(...p.map(q=>q.x)),Math.min(...p.map(q=>q.y)),Math.max(...p.map(q=>q.x)),Math.max(...p.map(q=>q.y))]},loadGeometry:()=>rings});
const lot=feature(3,{class:'parking',source_tags:'{"amenity":"parking","parking":"surface"}'},square(1024+64,1536+64,128));
const garage=feature(3,{class:'parking',source_tags:'{"amenity":"parking","parking":"multi-storey"}'},square(1024+300,1536+100,64));
const away=feature(3,{class:'parking'},square(10,10,50));
const line=feature(2,{class:'parking'},[[{x:1100,y:1600},{x:1200,y:1600}]]);
const layer={length:4,feature:i=>[lot,garage,away,line][i]};
// Tile (2,3) of the zoom-13 cell: x%8 = 2, y%8 = 3; 512 units a tile.
const rows=parkingRows(layer,8*100+2,8*200+3);
assert.equal(rows.length,1,'only the surface lot of this tile');
assert.deepEqual(rows[0][0][0],[0.125,0.125]);
assert.deepEqual(rows[0][0][2],[0.375,0.375]);
assert.equal(rows[0][0].length,4,'the closing point is dropped');
assert.deepEqual(parkingRows(undefined,1,1),[]);
const dir=fs.mkdtempSync(path.join(os.tmpdir(),'osds-parking-check-'));
try{
 let calls=0;const offline=async()=>{calls++;throw Error('offline')};
 assert.equal((await mappedParking(800,1600,dir,offline)).status,'unavailable');
 assert.equal((await mappedParking(801,1600,dir,offline)).status,'unavailable','the same archive tile waits after a miss');
 assert.equal(calls,1);
 assert.equal((await mappedParking(-1,1600,dir,offline)).status,'unsupported');
}finally{fs.rmSync(dir,{recursive:true,force:true})}
console.log('Parking lots: tile clip, garages left out, lines left out, offline miss and its wait passed.');

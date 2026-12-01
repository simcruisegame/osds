// The offline atlas serves cached source bytes regardless of TTL, without
// starting requests or treating a cache miss as a provider outage.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {cacheReader} from '../helper/atlas-cache.mjs';
import {elevationGate,measuredGround,ELEVATION_TRIES} from '../helper/usgs-ground.mjs';

const directory=fs.mkdtempSync(path.join(os.tmpdir(),'osds-offline-'));
process.env.OSDS_MAP_OFFLINE='1';
try {
 const saved=path.join(directory,'expired');
 fs.writeFileSync(saved,'saved tile');
 fs.utimesSync(saved,0,0);
 let attempts=0;
 const read=cacheReader(directory,()=>attempts++,async()=>new Response('unexpected download'));
 const url='https://example.org/data';
 for(let i=0;i<2;i++){
  assert.equal((await read('expired',url,0)).toString(),'saved tile');
  await assert.rejects(read('missing',url,0),/^Error: Offline cache miss: missing$/);
 }

 // A missing Big Sur 3DEP header must keep failing consistently rather than
 // exhaust the transient retries and change the tile to coarse Terrarium.
 for(let i=0;i<=ELEVATION_TRIES;i++){
  await assert.rejects(async()=>{
   const measured=await measuredGround(10576,25653,directory,read);
   elevationGate(directory,10576,25653,measured);
  }, /^Error: Offline cache miss: usgs-dem-head-n37w122$/);
 }
 assert.equal(attempts,0);
 assert.deepEqual(fs.readdirSync(directory).sort(),['.source-state','expired']);
 assert.deepEqual(fs.readdirSync(path.join(directory,'.source-state')),[]);

 fs.writeFileSync(path.join(directory,'usgs-dem-head-n37w122'),'bad cached header');
 for(let i=0;i<=ELEVATION_TRIES;i++){
  await assert.rejects(async()=>{
   const measured=await measuredGround(10576,25653,directory,read);
   elevationGate(directory,10576,25653,measured);
  }, /Offline 3DEP data for n37w122: Invalid USGS product identity/);
 }
 assert.deepEqual(fs.readdirSync(path.join(directory,'.source-state')),[]);
 fs.writeFileSync(path.join(directory,'usgs-dem-miss-n37w122'),'unavailable');
 assert.equal(await measuredGround(10576,25653,directory,read),null);
 assert.equal(attempts,0);
 console.log('PASS offline atlas stale hit, cold miss, corrupt 3DEP data and confirmed source absence');
} finally {
 fs.rmSync(directory,{recursive:true,force:true});
}

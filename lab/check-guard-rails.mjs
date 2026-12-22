// Offline test of helper/guard-rails.mjs against a hand-written, synthetic
// Overpass-shaped answer (lab/fixtures/guard-rails-synthetic-overpass.json).
// No network: every request goes to an injected fetcher.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {cacheReader} from '../helper/atlas-cache.mjs';
import {guardRailRows,mappedGuardRails} from '../helper/guard-rails.mjs';
import {overpassServer} from '../helper/overpass.mjs';
const fixture=new URL('./fixtures/guard-rails-synthetic-overpass.json',import.meta.url);
const sample=fs.readFileSync(fixture,'utf8');
const X=18000,Y=26000;
const env={OSDS_OVERPASS_URL:'https://overpass.example.test/api/interpreter'};
const cache=fs.mkdtempSync(path.join(os.tmpdir(),'guard-rails-'));
try{
 // Projection, filtering, de-duplication and clipping.
 const rows=guardRailRows(JSON.parse(sample).elements,X,Y);
 assert.equal(rows.length,2);
 assert.equal(rows[0][0],'guard_rail');assert.equal(rows[0][1].length,3);
 assert.ok(Math.abs(rows[0][1][0][0]-.2)<1e-4&&Math.abs(rows[0][1][0][1]-.3)<1e-4);
 assert.equal(rows[1][0],'jersey_barrier');
 assert.ok(Math.abs(rows[1][1].at(-1)[0]-1.02)<1e-6,'clipped at the tile margin');

 // Only a server of the operator's own is asked, and never the OSM community's.
 for(const bad of ['','overpass','ftp://overpass.example.test/','https://overpass-api.de/api/interpreter','https://LZ4.overpass-api.de/api/interpreter'])assert.equal(overpassServer(bad),null,bad);
 assert.equal(overpassServer(env.OSDS_OVERPASS_URL).hostname,'overpass.example.test');
 let hosts=[],t=1e12;
 const clock={now:()=>t};
 const busy=async url=>{hosts.push(new URL(url).hostname);t+=300;return new Response('# 502 at capacity',{status:502})};
 const readBusy=cacheReader(cache,()=>{},busy);
 let r=await mappedGuardRails(X,Y,cache,readBusy,{env:{},...clock});
 assert.deepEqual(r,{status:'unavailable',rows:[]});
 assert.equal(hosts.length,0,'no server set: nothing is asked');
 assert.ok(!fs.readdirSync(cache).some(f=>f.endsWith('.miss')),'and no failure is noted');

 // A busy server: one attempt, then answers at once from the negative cache.
 r=await mappedGuardRails(X,Y,cache,readBusy,{env,...clock});
 assert.deepEqual(r,{status:'unavailable',rows:[]});
 assert.deepEqual(hosts,['overpass.example.test'],'one attempt');
 hosts=[];
 r=await mappedGuardRails(X+1,Y,cache,readBusy,{env,...clock});
 assert.equal(r.status,'unavailable');assert.equal(hosts.length,0,'neighbourhood negative cache');
 r=await mappedGuardRails(X+8,Y,cache,readBusy,{env,...clock});
 assert.equal(hosts.length,0,'provider-wide pause covers other neighbourhoods');

 // Overpass "remark" (partial answer) is a failure and is not cached.
 for(const f of fs.readdirSync(cache))if(f.endsWith('.miss'))fs.rmSync(path.join(cache,f));
 fs.rmSync(path.join(cache,'.source-state'),{recursive:true,force:true});
 let partials=0;
 const partial=async()=>{partials++;return new Response(JSON.stringify({elements:[],remark:'runtime error: Query timed out in "query" at line 1 after 21 seconds.'}))};
 r=await mappedGuardRails(X,Y,cache,cacheReader(cache,()=>{},partial),{env,...clock});
 assert.equal(r.status,'unavailable');assert.equal(partials,1);
 assert.ok(!fs.existsSync(path.join(cache,'guard-rails-v1-4500-6500')),'partial answer not cached');

 // A healthy server: rows come back, are cached for the neighbourhood and
 // the negative cache is cleared.
 for(const f of fs.readdirSync(cache))if(f.endsWith('.miss'))fs.rmSync(path.join(cache,f));
 // The failures above paused the server (atlas-cache's growing backoff); the healthy case starts clean.
 fs.rmSync(path.join(cache,'.source-state'),{recursive:true,force:true});
 let calls=0;
 const ok=async url=>{calls++;assert.match(decodeURIComponent(new URL(url).search),/barrier~"\^\(guard_rail\|jersey_barrier\)\$"/);return new Response(sample)};
 r=await mappedGuardRails(X,Y,cache,cacheReader(cache,()=>{},ok),{env,...clock});
 assert.equal(r.status,'mapped');assert.equal(r.rows.length,2);assert.equal(calls,1);
 r=await mappedGuardRails(X+1,Y+1,cache,cacheReader(cache,()=>{},ok),{env,...clock});
 assert.equal(r.status,'mapped');assert.equal(calls,1,'one query per z14 neighbourhood');
 // Offline mode and the fixture hook never touch the network.
 r=await mappedGuardRails(X+8,Y,cache,readBusy,{env:{OSDS_GUARD_RAILS:'offline'},...clock});
 assert.equal(r.status,'offline');
 r=await mappedGuardRails(X+8,Y,cache,readBusy,{env:{OSDS_GUARD_RAILS_FIXTURE:fixture.pathname.replace(/^\/(\w:)/,'$1')},...clock});
 assert.equal(r.status,'fixture');
 console.log('PASS mapped rails: projection and clipping, only the given server, one attempt, negative cache, partial answers, neighbourhood cache');
}finally{fs.rmSync(cache,{recursive:true,force:true})}

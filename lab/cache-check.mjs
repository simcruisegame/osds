import {atomic,cacheReader,backoffMs,hostCap,userAgent,spreadTtl,versionOf} from '../helper/atlas-cache.mjs';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
const dir=fs.mkdtempSync(path.join(os.tmpdir(),'drive-cache-'));
try {
 let calls=0;let limited=false;
 const fetcher=async()=>{await new Promise(r=>setTimeout(r,25));return limited?new Response('',{status:429,headers:{'Retry-After':'120'}}):new Response('tile')};
 const get=cacheReader(dir,()=>calls++,fetcher);
 const url='https://example.org/data';
 await Promise.all([get('v1',url,3600000),get('v1',url,3600000)]);
 assert.equal(calls,1);
 limited=true;
 assert.equal((await get('v1',url,0)).toString(),'tile');assert.equal(calls,2);
 await assert.rejects(get('v2',url,0),/pause: example\.org .*HTTP 429.*retry in/);assert.equal(calls,2);
 assert.equal((await get('v1',url,0)).toString(),'tile');assert.equal(calls,2);
 let started=0,active=0,peak=0;
 const limitedGet=cacheReader(dir,()=>started++,async()=>{active++;peak=Math.max(peak,active);await new Promise(r=>setTimeout(r,35));active--;return new Response('tile')});
 await Promise.all(Array.from({length:9},(_,i)=>limitedGet('of-'+i,'https://tiles.openfreemap.org/'+i,60000)));
 assert.equal(started,9);assert.equal(peak,4);
 await limitedGet('wx1','https://aviationweather.gov/api/data/metar',60000);
 await assert.rejects(limitedGet('wx2','https://aviationweather.gov/api/data/metar',60000),/interval/);
 assert.equal(started,10);
 // Every other host: at most two requests at a time.
 started=0;active=0;peak=0;
 await Promise.all(Array.from({length:7},(_,i)=>limitedGet('s3-'+i,'https://bucket.example.com/'+i,60000)));
 assert.equal(started,7);assert.equal(peak,2);assert.equal(hostCap('bucket.example.com'),2);
 // A failing host is paused for a time that grows with each failure in a row, and one success resets it.
 assert.equal(backoffMs(1,()=>0.5),15000);assert.equal(backoffMs(2,()=>0.5),30000);assert.equal(backoffMs(99,()=>0.5),6*3600000);
 let sent=0,down=true,agent='';
 const flaky=cacheReader(dir,()=>sent++,async(u,o)=>{agent=o.headers['User-Agent'];return down?new Response('',{status:502}):new Response('ok')});
 await assert.rejects(flaky('f1','https://flaky.example.net/a',0),/502/);assert.equal(sent,1);
 await assert.rejects(flaky('f2','https://flaky.example.net/b',0),/pause/);assert.equal(sent,1);
 const until=Number(fs.readFileSync(path.join(dir,'.source-state','flaky.example.net.until'),'utf8'));
 assert.ok(until-Date.now()>10000&&until-Date.now()<20000,'first pause about 15 s');
 fs.rmSync(path.join(dir,'.source-state','flaky.example.net.until'));
 await assert.rejects(flaky('f3','https://flaky.example.net/c',0),/502/);
 const until2=Number(fs.readFileSync(path.join(dir,'.source-state','flaky.example.net.until'),'utf8'));
 assert.ok(until2-Date.now()>22000,'second pause about 30 s');
 fs.rmSync(path.join(dir,'.source-state','flaky.example.net.until'));down=false;
 assert.equal((await flaky('f4','https://flaky.example.net/d',0)).toString(),'ok');
 assert.ok(!fs.existsSync(path.join(dir,'.source-state','flaky.example.net.fails')),'a success resets the count');
 // Windows can refuse to replace a file that another program has open for a moment: try again, but not for ever.
 const rename=fs.renameSync,target=path.join(dir,'held');let refusals=3;
 try{
  fs.renameSync=(...a)=>{if(refusals-->0)throw Object.assign(Error('held'),{code:'EPERM'});return rename(...a)};
  atomic(target,'saved');assert.equal(fs.readFileSync(target,'utf8'),'saved');
  refusals=Infinity;assert.throws(()=>atomic(target,'no'),{code:'EPERM'});assert.equal(fs.readFileSync(target,'utf8'),'saved');
  let tries=0;fs.renameSync=()=>{tries++;throw Object.assign(Error('gone'),{code:'ENOENT'})};
  assert.throws(()=>atomic(target,'no'),{code:'ENOENT'});assert.equal(tries,1,'another fault is not tried again');
 }finally{fs.renameSync=rename}
 assert.ok(!fs.readdirSync(dir).some(f=>f.endsWith('.tmp')),'no temporary file stays');
 // A missing tile (404) is not the host's fault: no pause.
 const missing=cacheReader(dir,()=>{},async()=>new Response('',{status:404}));
 await assert.rejects(missing('m1','https://tiles.example.org/x',0),/404/);
 assert.ok(!fs.existsSync(path.join(dir,'.source-state','tiles.example.org.until')));
 // An old copy is refreshed by asking whether it changed: "no" (304) costs no download and keeps it for another term.
 let full=0,asked=[],body='v1';
 const polite=cacheReader(dir,()=>{},async(u,o)=>{
  asked.push(o.headers['If-None-Match']);
  if(o.headers['If-None-Match']==='"'+body+'"')return new Response(null,{status:304});
  full++;return new Response(body,{headers:{ETag:'"'+body+'"'}});
 });
 const place='https://same.example.org/tile',day=86400000,kept=path.join(dir,'t1');
 const makeOld=()=>fs.utimesSync(kept,new Date(Date.now()-99*day),new Date(Date.now()-99*day));
 assert.equal((await polite('t1',place,7*day)).toString(),'v1');assert.equal(full,1);assert.equal(asked[0],undefined);
 await polite('t1',place,7*day);assert.equal(asked.length,1,'a fresh copy asks nothing');
 makeOld();
 assert.equal((await polite('t1',place,7*day)).toString(),'v1');assert.equal(full,1,'unchanged: nothing downloaded');assert.equal(asked.length,2);
 await polite('t1',place,7*day);assert.equal(asked.length,2,'and it counts as fresh again');
 makeOld();body='v2';
 assert.equal((await polite('t1',place,7*day)).toString(),'v2');assert.equal(full,2,'changed: downloaded once');
 makeOld();await polite('t1',place+'?new',7*day);
 assert.equal(asked.at(-1),undefined,'another address never uses the old note');
 makeOld();fs.writeFileSync(kept,'damaged');makeOld();await polite('t1',place+'?new',7*day);
 assert.equal(asked.at(-1),undefined,'a copy of another size is fetched whole');
 // Long-lived data comes back on different days on different computers, never early; live data keeps its time.
 const spread=Array.from({length:400},(_,i)=>spreadTtl(28*day,'v-1-2','pc'+i));
 assert.ok(Math.min(...spread)>=28*day&&Math.max(...spread)<=35*day);
 assert.ok(new Set(spread.map(v=>Math.floor(v/day))).size>=7,'spread over a week');
 assert.equal(spreadTtl(600000,'wx','pc'),600000);
 // One generic User-Agent naming the game, no person.
 assert.equal(agent,userAgent);assert.match(userAgent,/^OSDS\/\d+\.\d+\.\d+ \(open-source driving simulator; \+https:\/\/github\.com\/simcruisegame\/osds\)$/);
 // Its version is the project's own (issue #86), or the one the game that started the helper names.
 const project=/^ProjectVersion=(\S+)/m.exec(fs.readFileSync(new URL('../Config/DefaultGame.ini',import.meta.url),'utf8'))[1];
 assert.equal(versionOf(undefined),project);assert.equal(versionOf('9.8.7'),'9.8.7');assert.equal(versionOf('1.0\r\nX: y'),project,'no header can be slipped in');
 if(!process.env.OSDS_VERSION)assert.ok(userAgent.startsWith('OSDS/'+project+' ('));
 console.log('PASS concurrent miss, warm read, stale fallback, provider-wide Retry-After, per-host cap, growing backoff, only-if-changed, spread refresh days and User-Agent');
} finally {fs.rmSync(dir,{recursive:true,force:true})}

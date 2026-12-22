import fs from 'node:fs';
import path from 'node:path';
import {setTimeout as delay} from 'node:timers/promises';
// The project's version: Config/DefaultGame.ini is the only place that holds it. Bun builds the text into
// tools/atlas.exe; Node cannot import an .ini file, so there it is read from the checkout.
const gameIni=typeof Bun==='undefined'?fs.readFileSync(new URL('../Config/DefaultGame.ini',import.meta.url),'utf8')
 :(await import('../Config/DefaultGame.ini',{with:{type:'text'}})).default;

const minute = 60000;
// One User-Agent for the helper and the game (generic: the project and its public page, no person).
// The game passes its own version (OSDS_VERSION, OsdsAtlasClient.cpp), so an older atlas.exe still names the game it serves.
export function versionOf(given,ini=gameIni){
 return /^\d+(\.\d+){1,3}$/.test(given??'')?given:/^ProjectVersion=(\d+(?:\.\d+){1,3})\s*$/m.exec(ini)?.[1]??'0.0.0';
}
export const userAgent='OSDS/'+versionOf(process.env.OSDS_VERSION)+' (open-source driving simulator; +https://github.com/simcruisegame/osds)';
// A host that fails (a network error, a timeout, 429, 403 or a 5xx) is left alone for a while that
// grows with each failure in a row: 15 s, 30 s, 1 min ... up to 6 h, with a fifth of jitter so the
// players' helpers do not come back at once; one success resets it. Shared by every helper process
// through the cache's source-state files. 429 and 503 also honour Retry-After.
export function backoffMs(failures,random=Math.random){
 const base=Math.min(6*3600000,15000*2**Math.max(0,Math.min(failures-1,20)));
 return Math.round(base*(0.8+0.4*random()));
}
// Every host gets at most two requests at a time from this computer (OpenFreeMap four).
export function hostCap(host){return host==='tiles.openfreemap.org'?4:2}
// Players who start on the same day must not all come back on the same day: data kept for a day or more is kept
// up to a quarter longer, by this computer's own random number and the entry's name.
export function spreadTtl(ttl,id,seed){
 if(!(ttl>=86400000))return ttl;
 let h=2166136261;
 for(const c of seed+'|'+id)h=Math.imul(h^c.charCodeAt(0),16777619);
 return Math.round(ttl*(1+0.25*((h>>>0)/4294967296)));
}
function read(file) {
 try { return fs.readFileSync(file); }
 catch (error) { if (error.code !== 'ENOENT') throw error; }
}
// Windows refuses to replace a file while another helper or a virus scanner has it open, for a
// few milliseconds: try again for up to about a quarter second before this fails a whole tile.
const busy = new Set(['EPERM','EACCES','EBUSY']);
function replace(temp, file) {
 for (let wait=4;;wait*=2) {
  try { return fs.renameSync(temp, file); }
  catch (error) { if (!busy.has(error.code) || wait>128) throw error; }
  Atomics.wait(new Int32Array(new SharedArrayBuffer(4)),0,0,wait);
 }
}
export function atomic(file, bytes) {
 const temp = file + '.' + process.pid + '.' + crypto.randomUUID() + '.tmp';
 try { fs.writeFileSync(temp, bytes); replace(temp, file); }
 finally { fs.rmSync(temp, {force: true}); }
}
function age(file) {
 return Date.now() - (fs.statSync(file, {throwIfNoEntry:false})?.mtimeMs ?? 0);
}
// These gates are shared by the native helper processes using this cache.
async function acquireNetworkSlot(state, host) {
 const cap=hostCap(host);
 const federalImagery=host==='imagery.geoplatform.gov';
 const forestProvider=host==='prd-tnm.s3.amazonaws.com'||host==='index.nationalmap.gov'||host==='usgs-lidar-public.s3.amazonaws.com'||host==='lfps.usgs.gov'||host==='www.mrlc.gov'||host==='elevation.nationalmap.gov'||host==='basemap.nationalmap.gov'||host==='earth-search.aws.element84.com'||host==='gibs.earthdata.nasa.gov';
 const goes=/^noaa-goes(16|17|18|19)\.s3\.amazonaws\.com$/.test(host);
 const spacing=goes?180:(federalImagery||forestProvider)?1000:host==='aviationweather.gov'?60000:host==='mesonet.agron.iastate.edu'?61000:(host==='photon.komoot.io'||host==='api.panoramax.xyz')?1000:0;
 const stamp=path.join(state,host+'.last');
 for(let attempt=0;attempt<250;attempt++) {
  for(let i=0;i<cap;i++) {
   const slot=path.join(state,host+'.slot-'+i);
   try{fs.mkdirSync(slot)}catch(e){
    if(e.code!=='EEXIST')throw e;
    if(age(slot)>60000)fs.rmSync(slot,{recursive:true,force:true});
    continue;
   }
   const release=()=>fs.rmSync(slot,{recursive:true,force:true});
   try{
    if(spacing && age(stamp)<spacing){
     if(goes||federalImagery||forestProvider)await delay(spacing-age(stamp));
     else throw Error('Provider minimum request interval');
    }
    if(spacing)atomic(stamp,'1');
   }catch(e){release();throw e}
   return release;
  }
  await delay(40);
 }
 throw Error('Provider concurrency limit');
}
export class OfflineCacheMiss extends Error {
 constructor(id){super('Offline cache miss: '+id);}
}

export function cacheReader(directory, onRequest, fetcher=fetch) {
 const state=path.join(directory,'.source-state');
 fs.mkdirSync(state,{recursive:true});
 // A cache-only revisit keeps using saved source bytes after their online TTL.
 // A missing entry must not start a download or enter the provider retry state.
 if(process.env.OSDS_MAP_OFFLINE==='1')return async id=>{
  const bytes=read(path.join(directory,id));
  if(!bytes)throw new OfflineCacheMiss(id);
  return bytes;
 };
 const seedFile=path.join(state,'spread');
 let seed=read(seedFile)?.toString();
 if(!seed){seed=crypto.randomUUID();try{atomic(seedFile,seed)}catch{}}
 return async function data(id,url,ttl,range=null,timeout=9000,byteLimit=null,options={}) {
  const file=path.join(directory,id);
  const lock=path.join(state,id+'.lock');
  const host=new URL(url).hostname;
  const cooldown=path.join(state,host+'.until'),failures=path.join(state,host+'.fails');
  // A failure of the host itself (not a missing tile or a range it lacks) counts toward its pause.
  const reason=path.join(state,host+'.reason');
  const checkPause=()=>{
   const remaining=Number(read(cooldown)?.toString())-Date.now();
   if(remaining>0)throw Error('Provider pause: '+host+' ('+(read(reason)?.toString()||'prior failure')+', retry in '+Math.ceil(remaining/1000)+'s)');
  };
  const hostFailed=(why,retryUntil=0)=>{
   try{atomic(reason,why)}catch{}
   const n=(Number(read(failures)?.toString())||0)+1;
   try{atomic(failures,String(n))}catch{}
   const until=Math.max(Date.now()+backoffMs(n),retryUntil);
   try{atomic(cooldown,String(Math.max(until,Number(read(cooldown)?.toString())||0)))}catch{}
  };
  const keep=spreadTtl(ttl,id,seed);
  const fresh=()=>age(file)<keep ? read(file) : undefined;
  // The last visit, for the game's keep time (at most one note an hour); the download date stays.
  try{const st=fs.statSync(file,{throwIfNoEntry:false});if(st&&Date.now()-st.atimeMs>3600000)fs.utimesSync(file,new Date(),st.mtime)}catch{}
  let bytes=fresh();
  if(bytes) return bytes;
  for(let waits=0;;waits++) {
   try { fs.mkdirSync(lock); break; }
   catch(error) {
    if(error.code!=='EEXIST') throw error;
    bytes=read(file); if(bytes) return bytes;
    if(age(lock)>minute) { fs.rmSync(lock,{force:true,recursive:true}); continue; }
    if(waits>=100) throw Error('Map download already pending');
    await delay(100);
   }
  }
  let releaseSlot=()=>{};
  try {
   bytes=fresh(); if(bytes) return bytes;
   checkPause();
   releaseSlot=await acquireNetworkSlot(state,host);
   checkPause();
   onRequest();
   const headers={'User-Agent':userAgent};
   if(range)headers.Range='bytes='+range[0]+'-'+range[1];
   if(options.ifMatch)headers['If-Match']=options.ifMatch;
   // An old copy is here: ask for the file only if it changed (the same address, and the bytes we wrote).
   const plain=!range&&!options.ifMatch&&!options.includeETag;
   const tagFile=path.join(state,id+'.tag');
   const old=plain?read(file):undefined;
   if(old){
    try{
     const tag=JSON.parse(read(tagFile)?.toString()??'null');
     if(tag&&tag.url===url&&tag.size===old.length){
      if(tag.etag)headers['If-None-Match']=tag.etag;
      if(tag.modified)headers['If-Modified-Since']=tag.modified;
     }
    }catch{}
   }
   let response;
   try{response=await fetcher(url,{signal:AbortSignal.timeout(timeout),headers})}
   catch(error){
    // The network or the host (refused, reset, timed out), not a caller's own check on the reply.
    if(error?.name==='TimeoutError'||error?.name==='AbortError'||error?.name==='TypeError'||typeof error?.code==='string')hostFailed(error.name==='TimeoutError'?'timeout':'network failure');
    throw error;
   }
   if(response.status===429||response.status===503) {
    const retry=response.headers.get('retry-after');
    const date=retry===null?NaN:(/^\d+$/.test(retry)?Date.now()+Number(retry)*1000:Date.parse(retry));
    hostFailed('HTTP '+response.status,Number.isFinite(date)?Math.max(Date.now()+1000,date):Date.now()+minute);
   }
   else if(response.status===403||response.status>=500)hostFailed('HTTP '+response.status);
   else if(response.ok&&read(failures))fs.rmSync(failures,{force:true});
   if(response.status===304&&old&&(headers['If-None-Match']||headers['If-Modified-Since'])){
    // Nothing new: the old copy is good for another full term.
    const now=new Date();
    try{fs.utimesSync(file,now,now)}catch{atomic(file,old)}
    if(read(failures))fs.rmSync(failures,{force:true});
    return old;
   }
   if(!response.ok) throw Error('Map service returned '+response.status);
   if(options.ifMatch && response.headers.get('etag')!==options.ifMatch){
    await response.body?.cancel();throw Error('Geographic product changed');
   }
   // options.toEnd: the range may run past the end of the file; what is there is the answer.
   let last=range?.[1];
   if(range&&options.toEnd){
    const total=/^bytes \d+-(\d+)\/(\d+)$/.exec(response.headers.get('content-range')??'');
    if(total&&+total[1]===+total[2]-1)last=Math.min(last,+total[1]);
   }
   if(range && (response.status!==206 || !response.headers.get('content-range')?.startsWith('bytes '+range[0]+'-'+last+'/'))) {
    await response.body?.cancel();throw Error('Requested geographic range unavailable');
   }
   if (byteLimit == null) {
    bytes=Buffer.from(await response.arrayBuffer());
   } else {
    if (Number(response.headers.get('content-length'))>byteLimit) {
     await response.body?.cancel();throw Error('Map response exceeds byte budget');
    }
    const chunks=[];let total=0;
    for await (const chunk of response.body) {
     total+=chunk.byteLength;
     if (total>byteLimit) throw Error('Map response exceeds byte budget');
     chunks.push(chunk);
    }
    bytes=Buffer.concat(chunks,total);
   }
   if(range && bytes.length!==last-range[0]+1)throw Error('Truncated geographic range');
   if(!bytes.length) throw Error('Empty map response');
   // options.accept throws for a reply that is no answer (an error sent with code 200): it is not kept, an old copy stays.
   options.accept?.(bytes);
   if(options.includeETag){
    const tag=response.headers.get('etag');
    if(!tag||tag.length>128||/[\r\n]/.test(tag))throw Error('Missing geographic product identity');
    bytes=Buffer.concat([Buffer.from(tag+'\n'),bytes]);
   }
   atomic(file,bytes);
   if(plain)try{
    const clean=v=>v&&v.length<=200&&!/[\r\n]/.test(v)?v:undefined;
    const etag=clean(response.headers.get('etag')),modified=clean(response.headers.get('last-modified'));
    if(etag||modified)atomic(tagFile,JSON.stringify({url,size:bytes.length,etag,modified}));
    else fs.rmSync(tagFile,{force:true});
   }catch{}
   return bytes;
  } catch(error) {
   bytes=read(file);if(bytes) return bytes;
   throw error;
  } finally { releaseSlot();fs.rmSync(lock,{force:true,recursive:true}); }
 };
}

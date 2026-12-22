// A ground photograph for one zoom-16 tile out of large files on the web (data/imagery/sources.json, access
// "cog_index" and "zip_index"). Only the wanted part of a cloud-optimised TIFF is read, by HTTP ranges; a zip is
// fetched whole and kept. The part is turned from the file's own map projection to the game's square tile.
import fs from 'node:fs';
import path from 'node:path';
import {GeoTIFF,fromArrayBuffer} from 'geotiff';
import proj4 from 'proj4';
import {inflateRawSync} from 'node:zlib';
import {atomic} from './atlas-cache.mjs';

const half=20037508.342789244,side=2*half/65536,day=86400000;
const block=65536;              // small reads (the file's own index) come in pieces of this
const megabyte=1024*1024;
const hosts=/(^|\.)(amazonaws\.com|blob\.core\.windows\.net|storage\.googleapis\.com)$/;

export const tileBox=(x,y)=>{const west=x*side-half,north=half-y*side;return [west,north-side,west+side,north]};
const lonLat=(X,Y)=>[X/half*180,Math.atan(Math.sinh(Y/half*Math.PI))*180/Math.PI];
const fill=(text,values)=>text.replace(/\{([A-Za-z0-9_]+)\}/g,(all,key)=>key in values?values[key]:all);

/** The tile in the file's projection: a function from (0..1 east, 0..1 south) to map units, and its box. */
export function placed(proj,x,y){
 const forward=proj4('EPSG:4326',proj).forward,[w,,,n]=tileBox(x,y),N=16,nodes=[];
 for(let j=0;j<=N;j++)for(let i=0;i<=N;i++)nodes.push(forward(lonLat(w+side*i/N,n-side*j/N)));
 const at=(u,v)=>{
  const a=Math.min(N-1,Math.floor(u*N)),b=Math.min(N-1,Math.floor(v*N)),s=u*N-a,t=v*N-b,p=nodes[b*(N+1)+a],q=nodes[b*(N+1)+a+1],r=nodes[(b+1)*(N+1)+a],o=nodes[(b+1)*(N+1)+a+1];
  return [0,1].map(k=>(p[k]*(1-s)+q[k]*s)*(1-t)+(r[k]*(1-s)+o[k]*s)*t);
 };
 const X=nodes.map(p=>p[0]),Y=nodes.map(p=>p[1]);
 return {at,box:[Math.min(...X),Math.min(...Y),Math.max(...X),Math.max(...Y)]};
}

/** A list of files, read by parse. A reply that parse refuses is never kept: servers send their faults with code 200 too. */
async function listOf(read,id,url,timeout,limit,parse){
 return parse(await read(id,url,90*day,null,timeout,limit,{accept:parse}));
}
const noAnswer=()=>Error('The list of files gave no answer');

/** The addresses of the files that may touch the tile. */
export async function filesFor(source,x,y,read){
 const {index}=source,box=tileBox(x,y);
 let found=[];
 if(index.kind==='grid'){
  const b=placed(source.proj4,x,y).box,unit=index.unit??1,name=(v,o)=>String(Math.round((v-(o??0))/unit)).padStart(index.digits??0,'0');
  for(let n=Math.floor(b[1]/index.step)*index.step;n<b[3];n+=index.step)
   for(let e=Math.floor(b[0]/index.step)*index.step;e<b[2];e+=index.step)found.push(fill(source.endpoint,{e:name(e,index.e0),n:name(n,index.n0)}));
 }else if(index.kind==='stac'){
  const rows=await listOf(read,'photo-index-'+source.id+'.json',index.url,60000,40*megabyte,bytes=>{
   const text=bytes.toString();
   let all;
   try{all=index.url.endsWith('.ndjson')?text.split('\n').filter(l=>l.trim()).map(l=>JSON.parse(l)):JSON.parse(text).features}catch{throw noAnswer()}
   if(!Array.isArray(all)||!all.some(f=>f?.assets))throw noAnswer();
   return all;
  });
  const [w,n]=lonLat(box[0],box[3]),[e,s]=lonLat(box[2],box[1]);
  for(const f of rows){
   const b=f.bbox;
   if(!b||b[0]>=e||b[2]<=w||b[1]>=n||b[3]<=s)continue;
   const href=Object.values(f.assets??{}).map(a=>a.href).find(h=>/\.tif$/i.test(h??''));
   if(href)found.push(fill(source.endpoint,{href}));
  }
 }else if(index.kind==='arcgis'){
  const url=fill(index.url,{xmin:box[0].toFixed(3),ymin:box[1].toFixed(3),xmax:box[2].toFixed(3),ymax:box[3].toFixed(3)});
  const rows=await listOf(read,'photo-index-'+source.id+'-'+x+'-'+y+'.json',url,30000,4*megabyte,bytes=>{
   let reply;
   try{reply=JSON.parse(bytes.toString())}catch{throw noAnswer()}
   if(!reply||reply.error||!Array.isArray(reply.features))throw noAnswer();
   return reply.features;
  });
  // A place on the list whose file is not there yet has an empty address.
  const parts=[...source.endpoint.matchAll(/\{([A-Za-z0-9_]+)\}/g)].map(m=>m[1]);
  found=rows.filter(f=>parts.every(p=>f.attributes?.[p])).map(f=>fill(source.endpoint,f.attributes));
 }else throw Error('Unknown list of files');
 found=[...new Set(found)];
 for(const url of found){
  const at=new URL(url);
  if(at.protocol!=='https:'||at.username||at.password||!hosts.test(at.hostname)||/[{}]/.test(url))throw Error('Unexpected file address');
 }
 return found;
}

/**
 * A TIFF source that reads ranges: the small ones by whole blocks, neighbours together. readRange(first, last, toEnd):
 * toEnd says that the block may run past the end of the file. Two at a time, as many as the cache reader gives a host:
 * more would wait there, and it gives up after about ten seconds.
 */
export function rangeSource(readRange,budget){
 const blocks=new Map();
 let going=0;
 const line=[];
 const get=async(lo,length,toEnd=false)=>{
  budget.bytes+=length;
  if(budget.bytes>budget.max)throw Error('Too much to download for one tile');
  if(going>=2)await new Promise(next=>line.push(next));else going++;
  try{
   const b=await readRange(lo,lo+length-1,toEnd);
   return b.buffer.slice(b.byteOffset,b.byteOffset+b.byteLength);
  }finally{if(line.length)line.shift()();else going--}
 };
 let waiting=[],timer=null;
 const flush=()=>{
  const work=waiting.sort((a,b)=>a.lo-b.lo),groups=[];waiting=[];timer=null;
  for(const w of work){
   const g=groups.at(-1);
   if(g&&w.lo<=g.hi+4096&&w.hi-g.lo<8*megabyte){g.hi=Math.max(g.hi,w.hi);g.items.push(w)}else groups.push({lo:w.lo,hi:w.hi,items:[w]});
  }
  for(const g of groups)Promise.resolve().then(()=>get(g.lo,g.hi-g.lo)).then(b=>{for(const w of g.items)w.resolve(b.slice(w.lo-g.lo,w.hi-g.lo))},e=>{for(const w of g.items)w.reject(e)});
 };
 async function slice({offset,length}){
  if(!Number.isSafeInteger(offset)||!Number.isSafeInteger(length)||offset<0||length<1)throw Error('Broken picture file');
  if(length>=block)return new Promise((resolve,reject)=>{waiting.push({lo:offset,hi:offset+length,resolve,reject});timer??=setTimeout(flush,2)});
  const first=Math.floor(offset/block),last=Math.floor((offset+length-1)/block),out=new Uint8Array(length);
  for(let k=first;k<=last;k++){
   if(!blocks.has(k))blocks.set(k,get(k*block,block,true));
   const part=new Uint8Array(await blocks.get(k)),from=Math.max(offset,k*block),to=Math.min(offset+length,(k+1)*block);
   if(to>k*block+part.length)throw Error('Broken picture file'); // past the end
   out.set(part.subarray(from-k*block,to-k*block),from-offset);
  }
  return out.buffer;
 }
 return {fetch:slices=>Promise.all(slices.map(slice))};
}

/** The first entry of a zip that ends in .tif, unpacked. */
export function tifOfZip(zip,maxBytes=160*megabyte){
 let end=zip.length-22;
 while(end>=0&&zip.readUInt32LE(end)!==0x06054b50)end--;
 if(end<0)throw Error('Broken zip');
 let at=zip.readUInt32LE(end+16);
 for(let i=0,n=zip.readUInt16LE(end+10);i<n;i++){
  if(zip.readUInt32LE(at)!==0x02014b50)throw Error('Broken zip');
  const how=zip.readUInt16LE(at+10),packed=zip.readUInt32LE(at+20),size=zip.readUInt32LE(at+24),nameLength=zip.readUInt16LE(at+28);
  const local=zip.readUInt32LE(at+42),name=zip.toString('utf8',at+46,at+46+nameLength);
  if(/\.tiff?$/i.test(name)){
   if(size>maxBytes)throw Error('The picture in the zip is too large');
   const from=local+30+zip.readUInt16LE(local+26)+zip.readUInt16LE(local+28),body=zip.subarray(from,from+packed);
   if(how===0)return body;
   if(how===8)return inflateRawSync(body,{maxOutputLength:maxBytes});
   throw Error('Unknown packing in the zip');
  }
  at+=46+nameLength+zip.readUInt16LE(at+30)+zip.readUInt16LE(at+32);
 }
 throw Error('No picture in the zip');
}

/** Draws the part of a TIFF that lies in the tile into out (RGB, size square); seen marks what is drawn. */
export async function draw(tif,source,place,size,out,seen,budget){
 const first=await tif.getImage(0),origin=first.getOrigin(),res=first.getResolution();
 const groundPx=Math.max((place.box[2]-place.box[0])/size,(source.usedCm??source.cm)/100/(/us-ft/.test(source.proj4)?0.3048006:1));
 // The smaller copies inside the file (overviews): the smallest that is still sharp enough and not too much to fetch.
 const levels=[];
 for(let k=0,n=await tif.getImageCount();k<n;k++){
  const image=k?await tif.getImage(k):first,W=image.getWidth(),H=image.getHeight();
  if(k&&((image.fileDirectory.getValue('NewSubfileType')??0)&4||Math.abs(W/H-first.getWidth()/first.getHeight())>0.02))continue; // a mask, or something else
  levels.push({image,W,H,px:res[0]*first.getWidth()/W,py:res[1]*first.getHeight()/H});
 }
 levels.sort((a,b)=>b.px-a.px);
 const from=Math.max(0,levels.findIndex(l=>l.px<=groundPx*1.3)),order=levels.some(l=>l.px<=groundPx*1.3)?[...levels.slice(from,from+1),...levels.slice(0,from).reverse()]:levels.slice(-1);
 let chosen=null;
 for(const l of order){
  const x0=Math.max(0,Math.floor((place.box[0]-origin[0])/l.px)-2),x1=Math.min(l.W,Math.ceil((place.box[2]-origin[0])/l.px)+2);
  const y0=Math.max(0,Math.floor((place.box[3]-origin[1])/l.py)-2),y1=Math.min(l.H,Math.ceil((place.box[1]-origin[1])/l.py)+2);
  if(x1-x0<2||y1-y0<2)return false;
  const im=l.image,tw=im.getTileWidth(),th=im.getTileHeight(),counts=await im.fileDirectory.loadValue(im.isTiled?'TileByteCounts':'StripByteCounts'),across=Math.ceil(l.W/tw);
  let bytes=0;
  for(let b=Math.floor(y0/th);b<=Math.floor((y1-1)/th);b++)for(let a=Math.floor(x0/tw);a<=Math.floor((x1-1)/tw);a++)bytes+=Number(counts[b*across+a]??0);
  if(budget.bytes+bytes<=budget.max&&(x1-x0)*(y1-y0)<=8192*8192){chosen={...l,window:[x0,y0,x1,y1]};break}
 }
 if(!chosen)throw Error('Too much to download for one tile');
 const {image,window:[x0,y0,x1,y1],px,py}=chosen,w=x1-x0,h=y1-y0;
 const rgb=image.fileDirectory.getValue('PhotometricInterpretation')!==6,alpha=rgb&&source.alpha!==undefined&&source.alpha<image.getSamplesPerPixel();
 const n=alpha?4:3;
 const data=rgb?await image.readRasters({window:[x0,y0,x1,y1],samples:alpha?[0,1,2,source.alpha]:[0,1,2],interleave:true}):await image.readRGB({window:[x0,y0,x1,y1],interleave:true});
 let gain=1;
 if(image.getBitsPerSample(0)>8){
  // 16-bit: the 99.5th percentile becomes a bright 235. The game then pulls the colours to the photograph it draws already.
  const some=[];
  for(let i=0;i<w*h;i+=Math.max(1,Math.floor(w*h/40000)))some.push(Math.max(data[i*n],data[i*n+1],data[i*n+2]));
  some.sort((a,b)=>a-b);
  const top=some[Math.floor(some.length*.995)];
  gain=top>255?235/top:1;
 }
 for(let j=0;j<size;j++){
  // Between the ends of a row the map is straight to well under a pixel (16 steps a tile in placed).
  for(let i=0;i<size;i++){
   const o=j*size+i;
   if(seen[o])continue;
   const p=place.at((i+.5)/size,(j+.5)/size),c=(p[0]-origin[0])/px-.5-x0,r=(p[1]-origin[1])/py-.5-y0;
   const c0=Math.floor(c),r0=Math.floor(r);
   if(c0<-1||r0<-1||c0>=w||r0>=h)continue;
   const a0=Math.max(0,c0),a1=Math.min(w-1,c0+1),b0=Math.max(0,r0),b1=Math.min(h-1,r0+1),s=c-c0,t=r-r0;
   const q=[b0*w+a0,b0*w+a1,b1*w+a0,b1*w+a1],g=[(1-s)*(1-t),s*(1-t),(1-s)*t,s*t];
   const near=(b0===b1||t<.5?b0:b1)*w+(a0===a1||s<.5?a0:a1);
   if(alpha&&!data[near*n+3])continue;
   if(!data[near*n]&&!data[near*n+1]&&!data[near*n+2])continue; // no photograph here
   for(let k=0;k<3;k++)out[o*3+k]=Math.min(255,Math.round(gain*(data[q[0]*n+k]*g[0]+data[q[1]*n+k]*g[1]+data[q[2]*n+k]*g[2]+data[q[3]*n+k]*g[3])));
   seen[o]=1;
  }
 }
 return true;
}

/** {photo: file, bytes, share} or {none: why}; throws when the server fails (it may work later). */
export async function filePhoto(source,x,y,size,cache,read){
 if(!Number.isInteger(size)||![1024,2048,4096].includes(size))throw Error('Bad picture size');
 const files=await filesFor(source,x,y,read);
 if(!files.length)return {none:'no file there'};
 const place=placed(source.proj4,x,y),out=new Uint8Array(size*size*3),seen=new Uint8Array(size*size);
 const budget={bytes:0,max:(source.maxMB??32)*megabyte},parts=[];
 let missing=0;
 for(const [k,url] of files.slice(0,6).entries()){
  try{
   let tif;
   if(source.access==='zip_index'){
    const id='photo-zip-'+source.id+'-'+path.posix.basename(new URL(url).pathname).replace(/[^A-Za-z0-9._-]/g,'_');
    const zip=await read(id,url,365*day,null,180000,budget.max);
    budget.bytes=0;
    const body=tifOfZip(zip);
    tif=await fromArrayBuffer(body.buffer.slice(body.byteOffset,body.byteOffset+body.byteLength));
    budget.max=Infinity;
   }else{
    tif=await GeoTIFF.fromSource(rangeSource((lo,hi,toEnd)=>{
     const id='photo-part-'+source.id+'-'+x+'-'+y+'-'+k+'-'+lo+'-'+hi;
     parts.push(id);
     return read(id,url,day,[lo,hi],60000,hi-lo+1,{toEnd});
    },budget));
   }
   await draw(tif,source,place,size,out,seen,budget);
  }catch(error){
   if(!/returned (404|410)/.test(error?.message??''))throw error;
   missing++;
  }
 }
 for(const id of parts)fs.rmSync(path.join(cache,id),{force:true}); // the finished picture is what is kept
 let drawn=0;
 for(const s of seen)drawn+=s;
 const share=drawn/seen.length;
 if(share<.99)return {none:missing===files.length?'no file there':'covers '+Math.round(share*100)+' % of the tile'};
 const photo='photo-raw-'+source.id+'-'+x+'-'+y+'-'+size+'.rgb';
 atomic(path.join(cache,photo),out);
 return {photo,bytes:budget.bytes,share:Math.round(share*1000)/1000};
}

/** The helper's command: photo <x> <y> <size> <id> <sources.json>. */
export async function photoCommand([x,y,size,id,list],cache,read){
 const source=JSON.parse(fs.readFileSync(list,'utf8')).sources.find(s=>s.id===id);
 if(source?.off)throw Error('This photograph source is off');
 if(!source||!['cog_index','zip_index'].includes(source.access))throw Error('Unknown photograph source');
 return filePhoto(source,+x,+y,+size,cache,read);
}

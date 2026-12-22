// The part reader for ground photographs in large files (helper/photo-files.mjs): offline, with files made here.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {deflateRawSync} from 'node:zlib';
import {writeArrayBuffer} from 'geotiff';
import proj4 from 'proj4';
import {cacheReader} from '../helper/atlas-cache.mjs';
import {filePhoto,filesFor,placed,rangeSource,tileBox,tifOfZip} from '../helper/photo-files.mjs';

const list=JSON.parse(fs.readFileSync(new URL('../data/imagery/sources.json',import.meta.url),'utf8')).sources;
const tileOf=(lon,lat)=>[Math.floor((lon+180)/360*65536),Math.floor((1-Math.asinh(Math.tan(lat*Math.PI/180))/Math.PI)/2*65536)];
const dir=fs.mkdtempSync(path.join(os.tmpdir(),'osds-photo-files-'));
try{
 // The projections: NOAA's file 549000e4182000n is Oakland's port, and the row's file names come out of the grid.
 const bay=list.find(s=>s.id==='ca_sf_oakland_richmond_2025'),[bx,by]=tileOf(...bay.test);
 const names=await filesFor(bay,bx,by,()=>{throw Error('no list is needed')});
 assert.ok(names.length>=1&&names.length<=4&&names.every(n=>/\/\d{6}e\d{7}n\.tif$/.test(n)),names.join());
 // The corner of a 2025 New Jersey file by its own list: every projected row puts its test place in its own area.
 for(const s of list.filter(s=>s.proj4)){
  const p=proj4('EPSG:4326',s.proj4),back=p.inverse(p.forward(s.test));
  assert.ok(Math.abs(back[0]-s.test[0])<1e-6&&Math.abs(back[1]-s.test[1])<1e-6,s.id);
 }
 const shore=list.find(s=>s.id==='usace_nj_coast_2020'),shoreNames=await filesFor(shore,...tileOf(...shore.test),null);
 assert.ok(shoreNames.every(n=>/18TWK8\d{3}_RGB\.tif$/.test(n)),shoreNames.join());
 const coast=list.find(s=>s.id==='ca_coast_2010_utm10');
 assert.ok((await filesFor(coast,...tileOf(...coast.test),null)).every(n=>/\/C\d{4}_\d{5}\.tif$/.test(n)));

 // Kentucky: the state's own list puts the corner of N091E301 and N092E301 (east 5280000 to 5285000, north 3905000 feet) in this tile.
 const ky=list.find(s=>s.id==='ky_phase3'),[E,N]=proj4('EPSG:3857',ky.proj4).forward([-9405932,4585200]);
 assert.ok(E>5280000&&E<5285000&&Math.abs(N-3905000)<1000,'Kentucky: '+E+' '+N);

 // A made-up photograph: red grows to the east, green to the north, over a tile; two files that share it; one server.
 const [x,y]=[17085,24815],proj='+proj=utm +zone=16 +ellps=GRS80 +units=m +no_defs',box=placed(proj,x,y).box;
 const mid=Math.round((box[0]+box[2])/2);
 function file(west,north,w,h,scale=1,Type=Uint8Array){
  const data=new Type(w*h*3);
  for(let r=0;r<h;r++)for(let c=0;c<w;c++){
   const o=(r*w+c)*3,E=west+c+.5,N=north-r-.5;
   data[o]=scale*(40+(E-box[0])/5);data[o+1]=scale*(40+(N-box[1])/5);data[o+2]=scale*90;
  }
  return Buffer.from(writeArrayBuffer(data,{width:w,height:h,ModelPixelScale:[1,1,0],ModelTiepoint:[0,0,0,west,north,0],GTModelTypeGeoKey:1,ProjectedCSTypeGeoKey:26916,GeographicTypeGeoKey:4269,
   PhotometricInterpretation:2,SamplesPerPixel:3,BitsPerSample:Array(3).fill(8*Type.BYTES_PER_ELEMENT),SampleFormat:[1,1,1]}));
 }
 const west=Math.floor(box[0])-20,north=Math.ceil(box[3])+20,h=Math.ceil(box[3]-box[1])+40;
 const web={'https://a.s3.amazonaws.com/west.tif':file(west,north,mid-west+4,h),'https://a.s3.amazonaws.com/east.tif':file(mid,north,Math.ceil(box[2])+20-mid,h)};
 let asked=0,sent=0;
 const read=async(id,url,ttl,range,timeout,limit)=>{
  asked++;
  if(url.startsWith('https://list.invalid/'))return Buffer.from(JSON.stringify({features:Object.keys(web).map(u=>({attributes:{link:u}}))}));
  const all=web[url];
  if(!all)throw Error('Map service returned 404');
  const part=range?all.subarray(range[0],range[1]+1):all;
  assert.ok(part.length<=limit);
  sent+=part.length;fs.writeFileSync(path.join(dir,id),part);
  return Buffer.from(part);
 };
 const source={id:'made_up',access:'cog_index',endpoint:'{link}',cm:100,proj4:proj,index:{kind:'arcgis',url:'https://list.invalid/?box={xmin},{ymin},{xmax},{ymax}'}};
 const got=await filePhoto(source,x,y,1024,dir,read);
 assert.equal(got.share,1);
 const picture=fs.readFileSync(path.join(dir,got.photo));
 assert.equal(picture.length,1024*1024*3);
 const map=placed(proj,x,y);
 for(const [i,j] of [[5,5],[511,300],[513,700],[1000,1010]]){
  const [E,N]=map.at((i+.5)/1024,(j+.5)/1024),o=(j*1024+i)*3;
  assert.ok(Math.abs(picture[o]-(40+(E-box[0])/5))<1.6&&Math.abs(picture[o+1]-(40+(N-box[1])/5))<1.6,'pixel '+i+','+j);
 }
 assert.deepEqual(fs.readdirSync(dir).filter(n=>n.startsWith('photo-part-')),[],'the parts are not kept');

 // Half a tile is no picture; no file is no picture; 16 bits come out as 8; a budget is a budget; a stranger's address is refused.
 const east='https://a.s3.amazonaws.com/east.tif',kept=web[east];
 delete web[east];
 web['https://a.s3.amazonaws.com/other.tif']=web['https://a.s3.amazonaws.com/west.tif'];
 assert.match((await filePhoto(source,x,y,1024,dir,read)).none,/covers \d+ %/);
 for(const u in web)delete web[u];
 assert.equal((await filePhoto(source,x,y,1024,dir,read)).none,'no file there');
 web['https://a.s3.amazonaws.com/deep.tif']=file(west,north,Math.ceil(box[2])+20-west,h,200,Uint16Array);
 const deep=await filePhoto(source,x,y,1024,dir,read),dark=fs.readFileSync(path.join(dir,deep.photo));
 let top=0;for(const v of dark)top=Math.max(top,v);
 assert.ok(top>200&&top<=255,'16 bits: '+top);
 await assert.rejects(filePhoto({...source,maxMB:.1},x,y,1024,dir,read),/Too much/);
 await assert.rejects(filePhoto(source,x,y,1024,dir,async(id,url,...r)=>{if(!url.includes('invalid'))throw Error('Map service returned 503');return read(id,url,...r)}),/503/);
 web['https://elsewhere.example/x.tif']=kept;
 await assert.rejects(filePhoto(source,x,y,1024,dir,read),/Unexpected file address/);

 // A zip, whole.
 const tif=file(west,north,Math.ceil(box[2])+20-west,h),packed=deflateRawSync(tif),name=Buffer.from('12TVL240120.tif');
 const local=Buffer.alloc(30);local.writeUInt32LE(0x04034b50,0);local.writeUInt16LE(name.length,26);
 const entry=Buffer.alloc(46);entry.writeUInt32LE(0x02014b50,0);entry.writeUInt16LE(8,10);entry.writeUInt32LE(packed.length,20);entry.writeUInt32LE(tif.length,24);entry.writeUInt16LE(name.length,28);
 const end=Buffer.alloc(22);end.writeUInt32LE(0x06054b50,0);end.writeUInt16LE(1,10);end.writeUInt32LE(30+name.length+packed.length,16);
 const zip=Buffer.concat([local,name,packed,entry,name,end]);
 assert.ok(tifOfZip(zip).equals(tif));
 assert.throws(()=>tifOfZip(zip,1000),/too large/);
 for(const u in web)delete web[u];
 web['https://storage.googleapis.com/b/12TVL240120.zip']=zip;
 assert.equal((await filePhoto({...source,access:'zip_index'},x,y,1024,dir,read)).share,1);
 // With the real cache reader and a made-up server.
 delete process.env.OSDS_MAP_OFFLINE;
 const blob=Buffer.from(Array.from({length:200000},(_,i)=>i*7%251)),far='https://blob.s3.amazonaws.com/a.tif';
 let served=0;
 const server=answer=>cacheReader(fs.mkdtempSync(path.join(dir,'cache-')),()=>{served++},async(url,{headers})=>answer(url,headers.Range&&/^bytes=(\d+)-(\d+)$/.exec(headers.Range).slice(1).map(Number)));
 const ranged=(all,[lo,hi])=>new Response(all.subarray(lo,hi+1),{status:206,headers:{'content-range':'bytes '+lo+'-'+Math.min(hi,all.length-1)+'/'+all.length}});
 // A small read near the end: its block runs past the end of the file.
 const files=server((url,range)=>ranged(blob,range));
 const ends=rangeSource((lo,hi,toEnd)=>files('blob-'+lo,far,86400000,[lo,hi],5000,hi-lo+1,{toEnd}),{bytes:0,max:1e9});
 const [tail,middle]=await ends.fetch([{offset:180000,length:19000},{offset:60000,length:9000}]);
 assert.ok(Buffer.from(tail).equals(blob.subarray(180000,199000))&&Buffer.from(middle).equals(blob.subarray(60000,69000)),'the end of a file');
 await assert.rejects(ends.fetch([{offset:199000,length:2000}]),/Broken picture file/);
 // Only the end of the file may cut an answer short, and only where the reader was told.
 await assert.rejects(server(()=>ranged(blob,[131072,150000]))('cut',far,86400000,[131072,196607],5000,65536,{toEnd:true}),/range unavailable/);
 await assert.rejects(files('strict',far,86400000,[196608,262143],5000,65536),/range unavailable/);

 // Large parts wait here, not in the reader: never more than two under way, and one that fails holds up nobody.
 let now=0,most=0,parts=0;
 const slow=rangeSource(async(lo,hi)=>{most=Math.max(most,++now);await new Promise(r=>setTimeout(r,5));now--;if(!lo)throw Error('Map service returned 503');parts++;return Buffer.alloc(hi-lo+1,lo/1e7)},{bytes:0,max:1e9});
 const eight=await Promise.allSettled(Array.from({length:9},(_,i)=>slow.fetch([{offset:i*1e7,length:100000}])));
 assert.ok(most===2&&parts===8&&eight[0].status==='rejected'&&eight.slice(1).every((r,i)=>new Uint8Array(r.value[0])[0]===i+1),'two at a time: '+most+', '+parts);

 // An error with code 200 is not kept as the list; the next question gets the answer, and that one is kept.
 for(const [kind,url,good,bad] of [['arcgis','https://list.invalid/q',{features:[{attributes:{link:far}},{attributes:{link:null}}]},'{"error":{"code":500}}'],
  ['arcgis','https://list.invalid/q',{features:[{attributes:{link:far}}]},'<html>busy</html>'],
  ['stac','https://list.invalid/a.json',{features:[{bbox:[-180,-90,180,90],assets:{image:{href:far}}}]},'{"error":{"code":500}}']]){
  const says=[bad,JSON.stringify(good)],index=server(()=>new Response(says.shift()));
  const row={id:'made_up',endpoint:kind==='stac'?'{href}':'{link}',proj4:proj,index:{kind,url}};
  served=0;
  await assert.rejects(filesFor(row,x,y,index),/gave no answer/);
  assert.deepEqual(await filesFor(row,x,y,index),[far]);
  assert.deepEqual(await filesFor(row,x,y,index),[far]);
  assert.equal(served,2,kind+': asked again once');
 }
 assert.deepEqual(tileBox(32768,32768).map(Math.round),[0,-611,611,0]);
 console.log('photo files ok ('+asked+' made-up requests, '+sent+' bytes)');
}finally{fs.rmSync(dir,{recursive:true,force:true})}

// Mapped parking lots (OpenStreetMap amenity=parking, via Overture's base archive, ODbL 1.0) as tile outlines for
// the ground. One archive tile (zoom 13) serves 64 map tiles and is the one the signal controls already read.
import fs from 'node:fs';
import path from 'node:path';
import {classifyRings} from '@mapbox/vector-tile';
import {archiveTile} from './overture-archive.mjs';
import {vectorTile} from './vector-tile.mjs';

const day=86400000,catalog='https://stac.overturemaps.org/catalog.json',maxLots=400,limit=1536*1024;
const rounded=n=>Math.round(n*100000)/100000;

export function parkingRows(layer,x,y){
 const rows=[];
 if(!layer)return rows;
 const sx=x%8,sy=y%8;
 for(let i=0;i<layer.length&&rows.length<maxLots;i++){
  const f=layer.feature(i),p=f.properties;
  if(f.type!==3||p.class!=='parking')continue;
  // Garages and roof decks are buildings, not ground.
  const tags=String(p.source_tags??'');
  if(/"parking":"(multi-storey|underground|rooftop|sheds|carports)"/.test(tags))continue;
  const q=f.extent/8,box=f.bbox();
  if(box[2]<sx*q||box[0]>(sx+1)*q||box[3]<sy*q||box[1]>(sy+1)*q)continue;
  for(const poly of classifyRings(f.loadGeometry())){
   const rings=poly.map(r=>r.slice(0,-1).map(c=>[rounded(c.x/q-sx),rounded(c.y/q-sy)])).filter(r=>r.length>=3&&r.length<=500);
   if(rings.length)rows.push(rings);
  }
 }
 return rows;
}
export async function mappedParking(x,y,cache,read){
 if(![x,y].every(i=>Number.isInteger(i)&&i>=0&&i<65536))return {status:'unsupported',rows:[]};
 const mx=x>>3,my=y>>3,miss=path.join(cache,'ov-parking-miss-'+mx+'-'+my);
 if(Date.now()-(fs.statSync(miss,{throwIfNoEntry:false})?.mtimeMs??0)<15*60000)return {status:'unavailable',rows:[]};
 try{
  const release=JSON.parse(await read('ov-catalog-v1',catalog,day,null,2200,128*1024)).latest;
  if(!/^20\d\d-\d\d-\d\d\.\d{1,3}$/.test(release))throw Error('Invalid release');
  let used=0,calls=0;
  const bounded=(key,url,ttl,range,timeout)=>{
   const n=range[1]-range[0]+1;used+=n;
   if(++calls>5||used>limit)throw Error('Parking archive budget exceeded');
   return read(key,url,ttl,range,timeout,n);
  };
  const tile=await archiveTile(mx,my,release,bounded,'base');
  const rows=tile?parkingRows(vectorTile(tile).layers.infrastructure,x,y):[];
  return {status:rows.length?'available':'empty',rows};
 }catch{
  try{fs.writeFileSync(miss,'')}catch{}
  return {status:'unavailable',rows:[]};
 }
}

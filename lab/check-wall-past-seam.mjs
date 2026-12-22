// An oval's outside wall built past a tile's edge (osds.Track.WallSeamCarry, NobodyElses in OsdsTrackDetail.cpp)
// is checked against this tile's roads only, plus a straight 12 m run-on of those that end on the edge
// (FSeamOverhang::Covers). This looks at the mapped roads themselves: is there one the wall would stand on that
// the game does not see? Reads the helper's map cache only, no network; an oval whose map is not there is reported.
//   node lab/check-wall-past-seam.mjs [map cache folder]
// Run of 2026-12-21, all 22 ovals: only Michigan, where the loop crosses a tile corner; the wall end of the tile
// north-east of it stands on the outer 3 m of the crossing road course, which stays open.
// Exit 1 on such a road with the wall within 4 m of its middle; 2 when no oval could be checked.
import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {gunzipSync} from 'node:zlib';
import {vectorTile} from '../helper/vector-tile.mjs';
import {roadWidths} from '../helper/road-widths.mjs';

const root=path.dirname(path.dirname(fileURLToPath(import.meta.url)));
const cache=process.argv[2]||path.join(process.env.LOCALAPPDATA||'','OSDS','map-cache');
const AXIS=65536,LOOP_NEAR=30,LOOP_LEAST=4,REACH=12; // LoopNearM, LoopLeastM, OtherReachM
const STEP=0.25;      // metres between the points checked along the loop
const SLACK=3;        // the drawn, smoothed track may stand this far off the mapped loop (estimate)
const WALL=1.1;       // the barrier and the wall, out from the paved edge (SaferDepthM + WallDepthM)
const OPEN=4;         // wall this near an unseen road's middle blocks it; further out it only narrows the opening (estimate)
const ON_LOOP=4;      // a raceway line this near the mapped loop is the oval itself (estimate)

const merc=([lat,lon])=>[(lon+180)/360*AXIS,(1-Math.asinh(Math.tan(lat*Math.PI/180))/Math.PI)/2*AXIS];
const mix=(a,b,t)=>[a[0]+(b[0]-a[0])*t,a[1]+(b[1]-a[1])*t];
const unit=v=>{const l=Math.hypot(...v)||1;return [v[0]/l,v[1]/l]};
const nearest=(p,a,b)=>{const dx=b[0]-a[0],dy=b[1]-a[1],l=dx*dx+dy*dy;return mix(a,b,l?Math.max(0,Math.min(1,((p[0]-a[0])*dx+(p[1]-a[1])*dy)/l)):0)};
const gap=(p,q)=>Math.hypot(p[0]-q[0],p[1]-q[1]);

const read=new Map();
// The drawn roads of the zoom 14 map tile round a zoom 16 tile, in zoom 16 tile units; null when not in the cache.
function roadsAt(x,y){
 const key=(x>>2)+'-'+(y>>2);
 if(read.has(key))return read.get(key);
 const file=path.join(cache,'v-'+key);
 let out=null;
 if(fs.existsSync(file)){
  const raw=fs.readFileSync(file),layer=vectorTile(raw[0]===31?gunzipSync(raw):raw).layers.transportation;
  out=[];
  for(let i=0;layer&&i<layer.length;i++){
   const f=layer.feature(i),p=f.properties;
   if(f.type!==2||p.brunnel==='tunnel'||p.brunnel==='bridge'||Number(p.layer??0)>0||!roadWidths[p.class])continue;
   for(const line of f.loadGeometry())out.push({cls:p.class,half:roadWidths.of(f)/2,line:line.map(q=>[((x>>2)+q.x/f.extent)*4,((y>>2)+q.y/f.extent)*4])});
  }
 }
 read.set(key,out);
 return out;
}

const tracks=JSON.parse(fs.readFileSync(path.join(root,'data','tracks','tracks.json'),'utf8')).tracks;
let checked=0,bad=0;
for(const t of tracks){
 if(t.kind!=='oval'||(t.loop||[]).length<8)continue;
 const side=40075016.686/AXIS*Math.cos(t.start[0]*Math.PI/180),loop=t.loop.map(merc);
 if(gap(loop[0],loop.at(-1))<1e-7)loop.pop();
 const n=loop.length;
 let twice=0;
 for(let i=0;i<n;i++){const a=loop[i],b=loop[(i+1)%n];twice+=a[0]*b[1]-b[0]*a[1]}
 const out=i=>{const d=unit([loop[(i+1)%n][0]-loop[i%n][0],loop[(i+1)%n][1]-loop[i%n][1]]);return twice>0?[d[1],-d[0]]:[-d[1],d[0]]};
 const corner=i=>unit(mix(out((i+n-1)%n),out(i%n),.5));
 const walk=[];
 for(let i=0;i<n;i++){
  const a=loop[i],b=loop[(i+1)%n],long=gap(a,b)*side,steps=Math.ceil(long/STEP),n0=corner(i),n1=corner((i+1)%n);
  for(let k=0;k<steps;k++)walk.push({p:mix(a,b,k/steps),out:unit(mix(n0,n1,k/steps)),m:long/steps});
 }
 let past=0;
 const missing=new Set(),found=new Map();
 walk.forEach((w,i)=>{
  const home=w.p.map(Math.floor);
  let here=false;
  for(let off=-SLACK;off<=SLACK+WALL+1e-9;off+=0.5){
   const P=mix(w.p,[w.p[0]+w.out[0],w.p[1]+w.out[1]],(t.width_m/2+off)/side),tile=P.map(Math.floor);
   if(tile[0]===home[0]&&tile[1]===home[1])continue;
   let near=0;
   for(let d=-Math.ceil(300/STEP);d<=300/STEP;d++){
    const e=walk[(i+d+walk.length)%walk.length];
    if(Math.floor(e.p[0])===tile[0]&&Math.floor(e.p[1])===tile[1]&&gap(e.p,P)*side<LOOP_NEAR)near+=e.m;
   }
   if(near>=LOOP_LEAST)continue; // that tile builds this wall itself
   here=true;
   const roads=roadsAt(...tile);
   if(!roads){missing.add(tile.join(','));continue}
   for(const r of roads){
    const half=r.cls==='raceway'?t.width_m/2:r.half; // the game gives every raceway the track's width
    let on=Infinity,seen=false;
    for(let j=1;j<r.line.length;j++){
     const a=r.line[j-1],b=r.line[j],q=nearest(P,a,b);
     const d=gap(P,q)*side;
     if(d<half&&d<on&&!(r.cls==='raceway'&&walk.some(e=>gap(e.p,q)*side<ON_LOOP)))on=d;
    }
    if(on===Infinity)continue;
    // Seen from the home tile: the road ends on its edge, and its straight run-on from there covers the point.
    for(let j=1;j<r.line.length&&!seen;j++){
     const a=r.line[j-1],b=r.line[j];
     for(let axis=0;axis<2;axis++)for(const at of [home[axis],home[axis]+1]){
      if((a[axis]-at)*(b[axis]-at)>0||a[axis]===b[axis])continue;
      const c=mix(a,b,(at-a[axis])/(b[axis]-a[axis])),o=1-axis;
      if(c[o]<home[o]||c[o]>home[o]+1)continue;
      let d=unit([b[0]-a[0],b[1]-a[1]]);
      if((d[axis]>0)!==(at>home[axis]))d=[-d[0],-d[1]]; // out of the home tile
      const v=[(P[0]-c[0])*side,(P[1]-c[1])*side],along=v[0]*d[0]+v[1]*d[1];
      if(along>=0&&along<=REACH&&Math.abs(v[1]*d[0]-v[0]*d[1])<=half)seen=true;
     }
    }
    const key=r.cls+' in tile '+tile.join(',');
    const e=found.get(key)||{seen:0,unseen:0,middle:Infinity};
    if(seen)e.seen++;
    else{e.unseen++;e.middle=Math.min(e.middle,on)}
    found.set(key,e);
   }
  }
  if(here)past+=w.m;
 });
 if(missing.size)console.log(`${t.id}: NOT CHECKED, no map in the cache for ${[...missing].join(' ')}`);
 else checked++;
 let line=`${t.id}: ${past.toFixed(0)} m of wall may be built past a tile's edge`;
 for(const [key,e] of found){
  line+=`; ${key}: ${e.seen} points seen, ${e.unseen} not`+(e.unseen?` (nearest ${e.middle.toFixed(1)} m from its middle)`:'');
  if(e.middle<OPEN)bad++;
 }
 console.log(line);
}
console.log(`${checked} ovals checked, ${bad} roads the game would block with a wall without seeing them`);
process.exit(bad?1:checked?0:2);

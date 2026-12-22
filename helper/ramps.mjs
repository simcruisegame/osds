// Where a service road goes underground: the points at which an open service line meets a tunnel piece of one
// (OpenStreetMap, ODbL, by OpenFreeMap; the zoom-14 vector tile already read for the roads). The game builds no
// tunnels, and the elevation model has only a blurred dip at such a mouth: the game levels it (OsdsTileData).
// Rows [u, v] in the tile's units, up to MARGIN of a tile outside it, since a dip reaches over a seam.
const MARGIN=.1;
export function rampMouths(layers,X,Y){
 const ways=layers.transportation,open=[],under=[];
 for(let i=0;i<(ways?.length??0);i++){
  const f=ways.feature(i),p=f.properties;if(f.type!==2||p.class!=='service')continue;
  const k=4/f.extent,ends=p.brunnel==='tunnel'?under:p.brunnel==='bridge'?null:open;if(!ends)continue;
  for(const line of f.loadGeometry())for(const q of [line[0],line.at(-1)])ends.push([q.x*k-X%4,q.y*k-Y%4]);
 }
 const near=1.5*4/4096,mouths=[]; // a unit and a half of the vector tile's grid, under 1 m
 for(const m of under){
  if(m.some(v=>v<-MARGIN||v>1+MARGIN)||!open.some(o=>Math.hypot(o[0]-m[0],o[1]-m[1])<=near))continue;
  if(!mouths.some(o=>Math.hypot(o[0]-m[0],o[1]-m[1])<=near))mouths.push(m.map(v=>+v.toFixed(5)));
 }
 return mouths;
}

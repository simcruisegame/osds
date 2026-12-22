// How built-up the ground round a tile is, out of the zoom-14 vector tile that is already here for its roads and
// buildings (OpenStreetMap, ODbL, by OpenFreeMap). One zoom-16 tile alone cannot say: the park side of a downtown holds
// as few buildings as a hamlet (19 on Chicago's 16817,24357), and the game read it as open country.
//
// Counted over the tile and its neighbours inside the same zoom-14 tile (up to 3 x 3), per km2 of that ground:
//   buildings  outlines
//   built      share of the ground under them (0..1)
//   paths      km of mapped foot and cycle ways, sidewalks among them
//   streets    km of public streets (no service roads, no motorways)
// What counts as a town is the game's to say (OsdsTileData::IsUrban).
const STREETS=new Set(['trunk','primary','secondary','tertiary','minor']);
const EARTH_M=40075016.686;
export function around(layers,X,Y){
 const x=X%4,y=Y%4,x0=Math.max(0,x-1),x1=Math.min(4,x+2),y0=Math.max(0,y-1),y1=Math.min(4,y+2);
 const lat=Math.atan(Math.sinh(Math.PI*(1-2*(Y+.5)/65536))),side=Math.cos(lat)*EARTH_M/65536,km2=(x1-x0)*(y1-y0)*(side/1000)**2;
 const inside=(u,v)=>u>=x0&&u<x1&&v>=y0&&v<y1;
 let buildings=0,built=0,paths=0,streets=0;
 const houses=layers.building;
 for(let i=0;i<(houses?.length??0);i++){
  const f=houses.feature(i),k=4/f.extent;if(f.type!==3)continue;
  for(const ring of f.loadGeometry()){
   let twice=0,u=0,v=0;
   for(let j=0;j<ring.length;j++){const a=ring[j],b=ring[(j+1)%ring.length];twice+=a.x*b.y-b.x*a.y;u+=a.x;v+=a.y}
   if(!ring.length||!inside(u/ring.length*k,v/ring.length*k))continue;
   if(twice>0)buildings++; // an outer ring; a courtyard winds the other way and takes its ground off
   built+=twice/2*(k*side)**2/1e6;
  }
 }
 const ways=layers.transportation;
 for(let i=0;i<(ways?.length??0);i++){
  const f=ways.feature(i),k=4/f.extent,path=f.properties.class==='path';if(f.type!==2||!(path||STREETS.has(f.properties.class)))continue;
  for(const line of f.loadGeometry())for(let j=1;j<line.length;j++){
   const a=line[j-1],b=line[j];if(!inside((a.x+b.x)/2*k,(a.y+b.y)/2*k))continue;
   const km=Math.hypot(b.x-a.x,b.y-a.y)*k*side/1000;if(path)paths+=km;else streets+=km;
  }
 }
 const per=(v,digits)=>+(v/km2).toFixed(digits);
 return {buildings:per(buildings,0),built:per(Math.max(0,built),3),paths:per(paths,1),streets:per(streets,1)};
}

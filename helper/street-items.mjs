// Street furniture out of the vector tile's own `poi` layer (OpenStreetMap, ODbL, by OpenFreeMap): the tile is already
// here for its roads and buildings, so this asks no server for anything. Most of these points carry no name and the
// `pois` rows keep named places only, so every downtown came without its racks, bins, post boxes and shelters.
//
// Rows: [[x, y], kind], tile units 0..1. Kinds are the ones OsdsStreetFurniture knows, plus shelter and
// subway_entrance, which tell the small outlines beside a road what they are (OsdsTileDetail::BuildBuildings).
const KINDS=new Set(['bus_stop','bicycle_parking','waste_basket','post_box','bollard','shelter','subway_entrance']);
const MOST=400; // rows a tile; the busiest zoom-16 tile of the Chicago Loop holds 70 (2026-12-21)
export function streetItems(layer,X,Y){
 const rows=[];if(!layer)return rows;
 for(let i=0;i<layer.length&&rows.length<MOST;i++){
  const f=layer.feature(i),kind=String(f.properties.subclass||'');
  if(f.type!==1||!KINDS.has(kind))continue;
  const t=f.extent/4,p=f.loadGeometry()[0]?.[0];if(!p)continue;
  const at=[(p.x-(X%4)*t)/t,(p.y-(Y%4)*t)/t];
  if(at.every(v=>v>=0&&v<1))rows.push([at.map(v=>Math.round(v*1e5)/1e5),kind]);
 }
 return rows;
}

// Which roads the map puts over or under the others. The game's rule for two roads that cross
// (Source/OSDS/Public/World/OsdsCrossings.h) reads it from the tile's `road_levels`:
// [[road row, level, freeway 0 or 1], ...], only the rows with something to say.
//
// level: OpenStreetMap's layer; a bridge without one (or with a wrong one) is at least 1, any other
// road without one is on the ground, 0. freeway: a motorway's main lanes. Ramps have the same class in
// OpenMapTiles (`ramp` 1) and do meet streets at grade, so they are not.
export function roadLevel(p){
 const layer=Math.round(Number(p.layer??0))||0,bridge=p.brunnel==='bridge';
 const level=Math.max(-5,Math.min(5,bridge?Math.max(1,layer):layer));
 const freeway=p.class==='motorway'&&Number(p.ramp??0)!==1?1:0;
 return level||freeway?[level,freeway]:null;
}

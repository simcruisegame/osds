// Offline test: two neighbouring tiles give the same road-bench ground on the edge they share
// (helper/road-grade.mjs, the 3 x 3 box filter of the bench). Synthetic road and slope, no network.
import assert from 'node:assert/strict';
import {streamedTerrain} from '../helper/road-grade.mjs';

// A steep hillside (about 35 degrees, rising east and a little south) as one Terrarium tile.
const SIZE=256,dem={width:SIZE,height:SIZE,channels:3,data:new Uint8Array(SIZE*SIZE*3)};
for(let y=0;y<SIZE;y++)for(let x=0;x<SIZE;x++){
 const v=32768+200+x*10+y*4,i=(y*SIZE+x)*3;
 dem.data[i]=Math.floor(v/256);dem.data[i+1]=Math.floor(v%256);dem.data[i+2]=0;
}
const road=(points,cls='secondary')=>({type:2,extent:4096,properties:{class:cls},loadGeometry:()=>[points.map(([x,y])=>({x,y}))]});
const roads=[road([[1100,1200],[2900,1700]]),road([[2060,1030],[2040,3060]],'minor'),road([[1200,2070],[2900,2030]],'minor')];
const tile={layers:{transportation:{length:roads.length,feature:i=>roads[i]}}};
const widths={secondary:11,minor:8};
// Tiles 1 and 2 of one zoom-14 parent on each axis, away from the elevation tile's own edges.
const X0=24001,Y0=24001;
assert.ok(X0%8===1&&Y0%8===1);
const build=async(dx,dy)=>streamedTerrain(X0+dx,Y0+dy,tile,dem,widths,()=>{throw Error('no other elevation tile')});
const [a,east,south]=[await build(0,0),await build(1,0),await build(0,1)];
const W=a.grid+1;
assert.ok(a.road_grade.conditioned>500,'the roads cut benches into the hill');
let worst=0;
for(let k=0;k<W;k++){
 worst=Math.max(worst,Math.abs(a.h[k*W+W-1]-east.h[k*W]),Math.abs(a.h[(W-1)*W+k]-south.h[k]));
}
assert.ok(worst<=0.011,`the shared edges agree (worst step ${worst.toFixed(2)} m)`);
console.log(`check-bench-seam: ok (worst step ${worst.toFixed(3)} m)`);

// An unavailable base provider must only block tiles that need it.
const survey={source:'synthetic',versions:{},weight:()=>1,sample:()=>225};
let calls=0;
const paused=async()=>{calls++;throw Error('provider paused')};
const surveyed=await streamedTerrain(X0,Y0,tile,null,widths,paused,survey);
assert.deepEqual(surveyed,await streamedTerrain(X0,Y0,tile,dem,widths,paused,survey));
assert.equal(calls,0);
for(const partial of [{...survey,weight:()=>0.5},{...survey,sample:()=>null},null]){
 await assert.rejects(streamedTerrain(X0,Y0,tile,null,widths,paused,partial),/provider paused/);
}
assert.equal(calls,3);
console.log('PASS complete survey with no base requests, fallback on seams, holes and absent surveys');

import assert from 'node:assert/strict';
import {rampMouths} from '../helper/ramps.mjs';

const layerOf=list=>({length:list.length,feature:i=>list[i]});
const way=(props,...p)=>({type:2,extent:4096,properties:props,loadGeometry:()=>[p.map(([x,y])=>({x,y}))]});
const X=32769,Y=32768; // the second tile across of its zoom-14 cell: units 1024..2048
const layers={transportation:layerOf([
 way({class:'service'},[1300,100],[1300,300]),
 way({class:'service',brunnel:'tunnel'},[1301,300],[1301,500]),           // meets it, a rounding apart
 way({class:'service',brunnel:'tunnel'},[1301,500],[1301,700]),           // goes on underground: no mouth
 way({class:'service',brunnel:'tunnel'},[1600,300],[1600,500]),           // no open road at either end
 way({class:'minor'},[1700,0],[1700,300]),way({class:'minor',brunnel:'tunnel'},[1700,300],[1700,500]), // a street's underpass is no garage
 way({class:'service'},[2090,0],[2090,300]),way({class:'service',brunnel:'tunnel'},[2090,300],[2090,500]), // just over the seam
 way({class:'service'},[2500,0],[2500,300]),way({class:'service',brunnel:'tunnel'},[2500,300],[2500,500]), // far over it
])};
assert.deepEqual(rampMouths(layers,X,Y),[[+(277/1024).toFixed(5),+(300/1024).toFixed(5)],[+(1066/1024).toFixed(5),+(300/1024).toFixed(5)]]);
assert.deepEqual(rampMouths({},X,Y),[],'nothing mapped');
console.log('Ramp mouths: a service road into its tunnel, once, and just over a seam; no other tunnel.');

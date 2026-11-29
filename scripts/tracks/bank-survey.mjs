// Run from the repository root with Bun, passing daytona or talladega.
import fs from 'node:fs';
import { fromArrayBuffer } from 'geotiff';

const surveys = {
 daytona: {dataset:'FL_Peninsular_2018_D18', rasterId:118930, dir:'Saved/DaytonaSurvey', gridAngle:18},
 talladega: {dataset:'AL_17County_2020_B20', rasterId:43081, dir:'Saved/TalladegaSurvey'},
};
const trackId = process.argv[2] ?? 'daytona';
if (!Object.hasOwn(surveys, trackId)) throw new Error(`Unknown survey: ${trackId}`);
const {dataset, rasterId, dir, gridAngle} = surveys[trackId];
const track = JSON.parse(fs.readFileSync('data/tracks/tracks.json', 'utf8')).tracks.find(({id}) => id === trackId);
const earth = 6378137;
const rad = Math.PI / 180;
const groundScale = Math.cos(track.start[0] * rad);
const point = ([lat, lon]) => [earth * lon * rad, earth * Math.asinh(Math.tan(lat * rad))];
const ring = track.loop.map(point);
if (Math.hypot(ring[0][0] - ring.at(-1)[0], ring[0][1] - ring.at(-1)[1]) < 1) ring.pop();
const distances = [0];
let signedArea = 0;
for (let i = 0; i < ring.length; i++) {
 const a = ring[i], b = ring[(i + 1) % ring.length];
 distances.push(distances.at(-1) + Math.hypot(b[0] - a[0], b[1] - a[1]) * groundScale);
 signedArea += a[0] * b[1] - a[1] * b[0];
}
const [xs,ys] = [ring.map(([x]) => x),ring.map(([,y]) => y)];
const bbox = [Math.min(...xs)-35, Math.min(...ys)-35, Math.max(...xs)+35, Math.max(...ys)+35];
const [width, height] = [Math.ceil(bbox[2]-bbox[0]), Math.ceil(bbox[3]-bbox[1])];
const url = new URL('https://elevation.nationalmap.gov/arcgis/rest/services/3DEPElevation/ImageServer/exportImage');
url.search = new URLSearchParams({f:'image', bbox:bbox.join(','), bboxSR:'3857', imageSR:'3857',
 size:`${width},${height}`, adjustAspectRatio:'false', pixelType:'F32', format:'tiff', compression:'LZ77',
 interpolation:'RSP_BilinearInterpolation', renderingRule:JSON.stringify({rasterFunction:'None'}),
 mosaicRule:JSON.stringify({mosaicMethod:'esriMosaicLockRaster', lockRasterIds:[rasterId]})});
const rasterPath=`${dir}/usgs-3dep-${trackId}.tif`;
fs.mkdirSync(dir, {recursive:true});
let bytes;
if (fs.existsSync(rasterPath)) bytes = Uint8Array.from(fs.readFileSync(rasterPath)).buffer;
else {
 const response = await fetch(url, {signal:AbortSignal.timeout(45000)});
 if (!response.ok) throw new Error(`Elevation export returned ${response.status}`);
 bytes = await response.arrayBuffer();
}
const image = await (await fromArrayBuffer(bytes)).getImage();
if (!fs.existsSync(rasterPath)) fs.writeFileSync(rasterPath, new Uint8Array(bytes));
const [west,south,east,north] = image.getBoundingBox();
const w=image.getWidth(), h=image.getHeight();
const raster=await image.readRasters({samples:[0],interleave:true});
const noData=image.getGDALNoData();
function zAt(x,y) {
 const col=(x-west)*w/(east-west)-.5, row=(north-y)*h/(north-south)-.5;
 const i=Math.floor(col), j=Math.floor(row);
 const a=raster[j*w+i],b=raster[j*w+i+1],c=raster[(j+1)*w+i],d=raster[(j+1)*w+i+1];
 if (![a,b,c,d].every(z => Number.isFinite(z) && z !== noData && z > -30 && z < 400)) return NaN;
 const u=col-i,v=row-j;
 return (1-v)*(a+(b-a)*u)+v*(c+(d-c)*u);
}
const length=distances.at(-1);
function pointAt(s) {
 const wrapped=(s%length+length)%length;
 const next=distances.findIndex(v=>v>wrapped);
 const mix=(wrapped-distances[next-1])/(distances[next]-distances[next-1]);
 const a=ring[next-1],b=ring[next%ring.length];
 return [a[0]+(b[0]-a[0])*mix,a[1]+(b[1]-a[1])*mix];
}
function latLon(x,y) { return [Math.atan(Math.sinh(y/earth))/rad,x/earth/rad]; }
let startStation=0, startDistance=Infinity;
const start=point(track.start);
for(let s=0;s<length;s+=1) {
 const at=pointAt(s), d=Math.hypot(at[0]-start[0],at[1]-start[1]);
 if(d<startDistance) { startDistance=d;startStation=s; }
}
const rows=[];
for(let s=0;s<length;s+=10) {
 const t=startStation+s,p=pointAt(t), a=pointAt(t-18),b=pointAt(t+18);
 const tangentLength=Math.hypot(b[0]-a[0],b[1]-a[1]), side=Math.sign(signedArea);
 const out=[side*(b[1]-a[1])/tangentLength,-side*(b[0]-a[0])/tangentLength];
 const offsets=[-4,-3,-2,-1,0,1,2,3,4];
 const elevations=offsets.map(m=>zAt(p[0]+m*out[0]/groundScale,p[1]+m*out[1]/groundScale));
 if (!elevations.every(Number.isFinite)) continue;
 const center=elevations.reduce((sum,z)=>sum+z,0)/offsets.length;
 const slope=offsets.reduce((sum,m,i)=>sum+m*elevations[i],0)/60;
 const residual=Math.sqrt(offsets.reduce((sum,m,i)=>sum+(elevations[i]-center-slope*m)**2,0)/offsets.length);
 rows.push([s,...latLon(...p),center,Math.atan(slope)/rad,residual]);
}
fs.writeFileSync(`${dir}/cross-sections.csv`,'distance_from_grid_m,lat,lon,center_elevation_navd88_m,bank_deg,fit_rms_m\n'+rows.map(r=>r.join(',')).join('\n')+'\n');
const clean=rows.filter(r=>r[5]<=0.2);
console.log(JSON.stringify({dataset,length,grid:[w,h],rows:rows.length,
 clean:clean.length,firstSamples:rows.slice(0,8),representative:rows.filter(r=>r[0]%500===0)}));

const count = Math.ceil(length/20);
const degrees = Array.from({length:count}, (_, index) => {
 const station=index*length/count;
 const values=clean.filter(([s]) => {
  const distance=Math.abs(s-station);
  return Math.min(distance,length-distance)<=25;
 }).map(r=>r[4]).sort((a,b)=>a-b);
 let angle;
 if (values.length>=2) {
  const middle=Math.floor(values.length/2);
  angle=values.length%2 ? values[middle] : (values[middle-1]+values[middle])/2;
 } else {
  // A crossing or an off-pavement sample can leave a short gap in the fitted cross sections.
  const before=clean.findLast(([s])=>s<=station), after=clean.find(([s])=>s>=station);
  if (!before || !after || after[0]-before[0]>90) throw new Error(`Too large a survey gap near ${station.toFixed(1)} m`);
  angle=before===after ? before[4] : before[4]+(after[4]-before[4])*(station-before[0])/(after[0]-before[0]);
 }
 return Math.round(Math.max(0,Math.min(track.bank_turn_deg,angle))*100)/100;
});
// Daytona's operator specifies the banking at the start/finish line.
if (gridAngle !== undefined) degrees[0]=gridAngle;
const maxChange=Math.max(...degrees.map((value,index)=>Math.abs(degrees[(index+1)%count]-value)));
const profile={
 source:`USGS 3DEP 1 m bare-earth DEM, ${dataset}, raster ${rasterId}, NAVD 88`,
 url:'https://elevation.nationalmap.gov/arcgis/rest/services/3DEPElevation/ImageServer',
 spacing_m:Math.round(length/count*1000)/1000,
 degrees
};
fs.writeFileSync(`${dir}/bank-profile.json`, JSON.stringify(profile,null,1)+'\n');
console.log(JSON.stringify({profileSamples:count, peak:Math.max(...degrees), maxChangePerProfileSample:maxChange}));

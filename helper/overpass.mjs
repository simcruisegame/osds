// The Overpass server the operator runs or may use (OSDS_OVERPASS_URL), else null. There is no default: the main
// public server, overpass-api.de, is for the OpenStreetMap community only (https://wiki.openstreetmap.org/wiki/Overpass_API),
// so it is refused even when given.
export function overpassServer(given=process.env.OSDS_OVERPASS_URL){
 try{
  const url=new URL(given);
  return ['http:','https:'].includes(url.protocol)&&!/(^|\.)overpass-api\.de\.?$/.test(url.hostname)?url:null;
 }catch{return null}
}

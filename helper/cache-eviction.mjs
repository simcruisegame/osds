import fs from 'node:fs';
import path from 'node:path';

const managed = /^(?:manifest|[vh]-\d+-\d+|a-(?:hi-naip-|ak-usfs-)?\d+-\d+\.(?:jpg|png)(?:\.miss)?|a16-\d+-\d+\.jpg(?:\.miss)?|s-[0-9a-f]+|(?:usgs-dem|roof-wesm|roof-ept|roof-laz|roof-district-v[12]|road-crossfall-v1|lane-layout-v1|lane-widths-v1|lane-counts-v1|lane-roads|snow-terra|ridge-aerial|summit-snow|snow-stac|ridge-band|shrub|banks-v1|forest-v1|relief|naip-low|naip|naip1k|photo|hpms2024|ov|nsi-uses|vmap|scene-list|street-osm|panoramax|inventory|crown-poly|civic-pits|civic-pavement|metar|kv\d+|[cs]\d+)-[A-Za-z0-9._-]+)$/;
// 2 GB unless the player gives the saved places more (Settings, "Space for places": OSDS_MAP_CACHE_GB, 1 to 100).
export const mapCacheBytes = Math.min(100, Math.max(1, Number(process.env.OSDS_MAP_CACHE_GB) || 2)) * 1024 ** 3;
const drivingData = /^(?:manifest|[vh]-\d+-\d+)$/;
const handoffMs = 60_000;
// Per-tile retry records (usgs-ground.mjs elevationGate) only matter inside
// their 20-minute retry window; older ones are removed whatever the budget.
const staleState = /^elevation-retry-\d+-\d+\.json$/;
const staleStateMs = 86_400_000;

// Eviction is housekeeping: a file it cannot remove now never fails the request that ran it.
function removeQuietly(file) {
 try { fs.rmSync(file, {force:true}); return true; } catch { return false; }
}

function trimSourceState(absolute, time) {
 const state = path.join(absolute, '.source-state');
 let names = [];
 try { names = fs.readdirSync(state); } catch { return; }
 for (const name of names) {
  const file = path.join(state, name);
  // The "has it changed?" note of a file that is no longer here.
  if (name.endsWith('.tag')) {
   if (!fs.existsSync(path.join(absolute, name.slice(0, -4)))) removeQuietly(file);
   continue;
  }
  if (!staleState.test(name)) continue;
  const st = fs.lstatSync(file, {throwIfNoEntry:false});
  if (st?.isFile() && time - st.mtimeMs > staleStateMs) removeQuietly(file);
 }
}

// The helper gives Godot image filenames and exits before Godot opens them.
// Preserve access recency independently of the modification date used by HTTP TTLs.
export function trimSourceCache(directory, budget, result, time = Date.now()) {
 const absolute = path.resolve(directory);

 const protectedFiles = new Set();
 const files = [result?.aerial, result?.grid, result?.middle, result?.roadMask, result?.seaMask, result?.manifest, result?.png, result?.file, ...(Array.isArray(result?.images) ? result.images : []).map(image => image?.name), ...(Array.isArray(result?.photos) ? result.photos : []).map(p => p?.name), ...(result?.frames ?? []).map(f => f.imagePath)];
 for (const name of files) {
  if (typeof name !== 'string' || !name) continue;
  const file = path.resolve(absolute,name);
  if (path.dirname(file) !== absolute || !managed.test(path.basename(file))) continue;
  protectedFiles.add(file);
  const st = fs.lstatSync(file,{throwIfNoEntry:false});
  if (!st?.isFile() || time-st.atimeMs < 5000) continue;
  try { fs.utimesSync(file,time/1000,st.mtimeMs/1000); } catch (err) { if (err.code !== 'ENOENT') throw err; }
 }
 // Helpers run per tile. Touch handed-off files every time, but share a sweep
 // interval across processes so revisiting a large cache stays cheap.
 if (budget === mapCacheBytes) {
  const stamp=path.join(absolute,'.source-state','last-sweep');
  try {
   if(time-(fs.statSync(stamp,{throwIfNoEntry:false})?.mtimeMs??0)<30_000)return;
   fs.writeFileSync(stamp,'');
  }catch{} // A missing state directory simply disables throttling.
 }
 trimSourceState(absolute,time);
 const rows=[];
 let size=0;
 for (const name of fs.readdirSync(absolute)) {
  if (!managed.test(name) || name.endsWith('.tmp')) continue;
  const file=path.join(absolute,name);
  const st=fs.lstatSync(file,{throwIfNoEntry:false});
  if (!st?.isFile()) continue;
  size+=st.size;
  const lastUse=Math.max(st.atimeMs,st.mtimeMs);
  if (!protectedFiles.has(file) && time-lastUse>handoffMs)
   rows.push({file,size:st.size,lastUse,priority:Number(drivingData.test(name))});
 }
 if (size<=budget) return;
 rows.sort((a,b)=>a.priority-b.priority || a.lastUse-b.lastUse);
 for (const row of rows) {
  if (size<=budget) break;
  // Concurrent helpers may have just refreshed or handed off an old entry.
  const st=fs.lstatSync(row.file,{throwIfNoEntry:false});
  if (!st) {size-=row.size;continue;}
  if (!st.isFile() || Math.max(st.atimeMs,st.mtimeMs)!==row.lastUse) continue;
  if (fs.existsSync(path.join(absolute,'.source-state',path.basename(row.file)+'.lock'))) continue;
  // Another helper may hold the file open (Windows refuses with EBUSY, EPERM or EFAULT):
  // keep it for a later trim instead of failing this request.
  if (!removeQuietly(row.file)) continue;
  size-=row.size;
 }
}

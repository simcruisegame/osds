import {createHash} from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import {writeCacheFile} from './atlas-cache.mjs';

// Bump when static feature generation, including road widths, building rows
// or pedestrian surfaces, changes. The source hash handles vector updates.
const version = 1;
const maxBytes = 8 * 1024 * 1024;
const hash = bytes => createHash('sha256').update(bytes).digest('hex');

export function tileFeatures(cache, x, y, vector, generate) {
 const generated = features => ({features, stats:{hits:0, generated:1}});
 if (![x,y].every(n => Number.isInteger(n) && n >= 0 && n < 65536)) return generated(generate());
 const file = path.join(cache, `tile-features-v${version}-${x}-${y}.json`);
 const source = hash(vector);
 try {
  const stat = fs.lstatSync(file);
  if (stat.isFile() && stat.size <= maxBytes) {
   const {input, digest, payload} = JSON.parse(fs.readFileSync(file,'utf8'));
   if (input === source && typeof payload === 'string' && hash(payload) === digest) {
    const features = JSON.parse(payload);
    // Windows may leave atime unchanged on read. Keep eviction recency without
    // changing mtime or extending the source cache TTL.
    if (Date.now()-stat.atimeMs > 5000) {
     try {fs.utimesSync(file, new Date(), stat.mtime);} catch {/* Optional recency update. */}
    }
    return {features, stats:{hits:1, generated:0}};
   }
  }
 } catch {/* Missing, unreadable or damaged generated data is rebuilt. */}

 const features = generate();
 try {
  const payload = JSON.stringify(features);
  const record = JSON.stringify({input:source, digest:hash(payload), payload});
  if (Buffer.byteLength(record) <= maxBytes) writeCacheFile(file, record);
 } catch {/* A cache write failure leaves the generated tile usable. */}
 return generated(features);
}

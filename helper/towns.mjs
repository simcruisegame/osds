// Towns round a place, for a surprise road trip: the place names of the zoom-10 map tiles (OpenFreeMap).
import {gunzipSync} from 'node:zlib';
import {vectorTile} from './vector-tile.mjs';

const Z = 10, N = 2 ** Z;

/** Longitude, latitude to zoom-10 tile units (a whole number is a tile edge), and back. */
const toTile = (lon, lat) => [(lon + 180) / 360 * N, (1 - Math.asinh(Math.tan(lat * Math.PI / 180)) / Math.PI) / 2 * N];
const toLonLat = (x, y) => [x / N * 360 - 180, Math.atan(Math.sinh(Math.PI * (1 - 2 * y / N))) * 180 / Math.PI];
const round6 = n => Math.round(n * 1e6) / 1e6;

/** Cities, towns and villages of one decoded tile. */
export function townsOfTile(tile, tx, ty) {
 const layer = tile.layers.place, out = [];
 for (let i = 0; i < (layer?.length ?? 0); i++) {
  const f = layer.feature(i), p = f.properties, title = p['name:en'] || p.name;
  if (!title || !['city', 'town', 'village'].includes(p.class)) continue;
  const at = f.loadGeometry()[0]?.[0];
  // A name in the tile's margin belongs to the next tile.
  if (!at || at.x < 0 || at.y < 0 || at.x >= f.extent || at.y >= f.extent) continue;
  const [lon, lat] = toLonLat(tx + at.x / f.extent, ty + at.y / f.extent);
  out.push({title, lon: round6(lon), lat: round6(lat)});
 }
 return out;
}

/** The towns of the tile at a place and the eight round it: 25 km or more each way in the US south of Alaska. */
export async function towns(lon, lat, data) {
 if (!Number.isFinite(lon) || !Number.isFinite(lat) || Math.abs(lat) > 82) throw Error('Towns need a longitude and a latitude');
 const meta = JSON.parse((await data('manifest', 'https://tiles.openfreemap.org/planet', 86400000)).toString());
 const [cx, cy] = toTile(lon, lat).map(Math.floor), jobs = [];
 for (let dx = -1; dx <= 1; dx++) for (let dy = -1; dy <= 1; dy++) {
  const x = (cx + dx + N) % N, y = cy + dy;
  if (y < 0 || y >= N) continue;
  jobs.push((async () => {
   const raw = await data(`vmap-${Z}-${x}-${y}`, meta.tiles[0].replace('{z}', Z).replace('{x}', x).replace('{y}', y));
   return townsOfTile(vectorTile(raw[0] === 31 ? gunzipSync(raw) : raw), x, y);
  })());
 }
 // One tile that does not load leaves its towns out; none at all is a failure.
 const done = await Promise.allSettled(jobs), ok = done.filter(d => d.status === 'fulfilled');
 if (!ok.length) throw done[0].reason;
 return ok.flatMap(d => d.value);
}

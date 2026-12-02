// The text of a route number for the map: "I-95", "US 1", "SR 9". Plain text, no shield artwork.
// OpenMapTiles `transportation_name` carries `ref` (OpenStreetMap: "95", "I 95", "US 1;FL 5") and
// `network` ("us-interstate", "us-highway", "us-state"). Several refs: the first one.
const prefixes = {'us-interstate': 'I-', 'us-highway': 'US ', 'us-state': 'SR '};

export function routeLabel(properties) {
 const first = String(properties?.ref ?? '').split(';')[0].trim().replace(/\s+/g, ' ');
 if (!first) return '';
 // A bare number takes its network's prefix; "I 95" or "FL 826" is already a route name.
 if (/^\d+[A-Za-z]?$/.test(first)) return (prefixes[properties.network] ?? '') + first;
 const interstate = /^I[ -]?(\d+[A-Za-z]?)$/.exec(first);
 if (interstate) return 'I-' + interstate[1];
 return first.length <= 8 ? first : '';
}

# Privacy

**OSDS collects nothing about you.** No account, no ads, no analytics, no crash reports. Your settings, lap times and logbook stay on your PC.

Addresses you search are sent to Photon (komoot). The places you drive are sent to map, elevation, photo and weather services. Those services can see your IP address. OSDS collects no analytics.

The game asks public services for the place you drive in. Like every website you visit, each one sees your IP address and what was asked. The request also says "OSDS", the game's version and the address of this project, and nothing about you. What a service keeps is up to that service.

## Who gets what

| Service | What it gets | For |
|---|---|---|
| Photon, by komoot | The words you type in the search | Finding a place |
| OpenFreeMap | Map squares round you and along your route | Roads, buildings, water, names |
| Amazon Web Services and Google Cloud, where public data is stored | Map squares or files for the area | Hills, tree heights, more buildings, plants |
| USGS, USDA and MRLC | Areas round you | Ground height, photos from the air, land cover |
| The state, county or city whose ground photos are used there ([the list](https://github.com/simcruisegame/osds/blob/main/data/LICENSES.md#ground-photographs-of-states-counties-and-cities)) | Areas round you | Sharper ground |
| Esri (ArcGIS) | Areas round you | Building heights, road records |
| Overture Maps Foundation | The area | Building facts |
| US Army Corps of Engineers | Areas round you | How buildings are used |
| Open-Meteo | A position near your car | Weather, air, sea |
| NOAA | An area near your car; the nearest tide gauge | Airport weather, tides |
| US Census Bureau | A position near your car | Which state you are in |
| US Department of Transportation | The area round your car | Traffic counts and road wear |
| Wikimedia Commons | A position near your car | Photos of the place |
| NASA | The area, in the mountains | Snow |
| GitHub | That the game started, and nothing about the place | "A new version is out" |
| GitHub | That you download the new version, only after you choose **Update now** | The update |

Some more services are only used by options that are off in a normal drive, or by our own tools: Overpass servers (OpenStreetMap), Wikidata, Wikipedia, KartaView, Panoramax, Element 84, city tree lists, Iowa Environmental Mesonet, adsb.lol. The full list, with licences: [data sources](reference/data-sources.md).

## Ask for less

- **Settings, Check for updates, Off:** the game does not ask GitHub.
- **No internet:** Ocean Drive, Miami Beach is in the game and works offline.
- **Start the game with `-OsdsNoLive`:** no live weather, traffic counts or place photos.

Saved maps, and the finished streets made from them, are on your PC only. **Settings, Clear saved places** removes them, except the places you have driven since you started the game.

## This website

The street you type on our home page stays on the page. The site is on GitHub Pages: GitHub sees your visit.

Questions: [open an issue](https://github.com/simcruisegame/osds/issues), without private details in it.

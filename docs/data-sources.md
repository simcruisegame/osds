# Where the world comes from

OSDS builds real places from free public data. You need no account.

![Roads from OpenStreetMap, hills from the US Geological Survey, ground photos from USGS and USDA, tree heights from Meta and WRI, buildings from OpenStreetMap, Overture and the US Army engineers, road wear and traffic from US highway records, weather from Open-Meteo and NOAA, cars from Sketchfab artists and CARLA.](images/guide/data-sources.svg)

## How a road is made

![Four steps: the line on the map, the shape of the ground, the width and lanes, then the finished road with trees, houses and light.](images/guide/road-build.svg)

Not everything is mapped. The game guesses the rest, such as the look of a house.

## What you may reuse

| | Licence |
|---|---|
| Game code | MIT |
| OpenStreetMap and Overture data | ODbL: say "© OpenStreetMap contributors" |
| US government maps and photos | Free to use |
| Tree heights, weather, cars | CC BY 4.0: name the maker |

Every maker, with links: [CREDITS.md](../CREDITS.md). Licence texts: [`licenses/`](../licenses/).

## Files that are not MIT

`data/tiles/` and `data/observed/` (ODbL), `data/art/traffic/` (CC BY 4.0, each model has its own credit) and `data/art/ground/` (CC0). More is bundled: see the full list.

---

[All the details](reference/data-sources.md): every source, its licence, and when the game asks for it.

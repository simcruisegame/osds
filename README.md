<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/brand/png/osds-lockup-full-white.png">
    <img src="docs/brand/png/osds-lockup-full.png" alt="OSDS, Open Source Driving Simulator" width="460">
  </picture>
</p>

<p align="center">
  <b>Drive any real road in the US. Race at 36 real tracks.</b><br>
  Free and open source, for Windows. Made in Unreal Engine 5.
</p>

<p align="center">
  <a href="https://github.com/simcruisegame/osds/releases"><b>Download for Windows</b></a>
  · <a href="https://simcruisegame.github.io/osds/">Website</a>
  · <a href="docs/controls.md">Controls</a>
  · <a href="CHANGELOG.md">What's new</a>
  · <a href="docs/roadmap.md">Roadmap</a>
  · <a href="docs/technical-deep-dive.md">How it works</a>
</p>

<p align="center">
  <a href="https://github.com/simcruisegame/osds/releases"><img alt="Latest release" src="https://img.shields.io/github/v/release/simcruisegame/osds?include_prereleases&sort=semver"></a>
  <a href="https://github.com/simcruisegame/osds/releases"><img alt="Downloads" src="https://img.shields.io/github/downloads/simcruisegame/osds/total"></a>
  <a href="LICENSE"><img alt="License: MIT" src="https://img.shields.io/badge/code-MIT-blue"></a>
  <a href="https://www.unrealengine.com/"><img alt="Made with Unreal Engine 5.8" src="https://img.shields.io/badge/Unreal_Engine-5.8-0e1128?logo=unrealengine&logoColor=white"></a>
</p>

<p align="center">
  <img src="docs/images/release-4.0.0/01-hero.jpg" alt="OSDS 4.0: the 2001 Miata in the trees on US 129, Tail of the Dragon" width="900">
</p>

Type an address. OSDS builds the real place around you from public maps, elevation and aerial photos, and you drive it. No account, no keys, no ads, no tracking.

| | |
|---|---|
| ![Porsche 911 on Ocean Drive, Miami Beach, chase view](docs/images/release-4.0.0/02.jpg) | ![A stock car field on the pace lap at Daytona](docs/images/release-4.0.0/03.jpg) |
| ![From the Miata's seat on California 1 near Big Sur](docs/images/release-4.0.0/04.jpg) | ![Mini Cooper S by the river on US 201 in Maine](docs/images/release-4.0.0/05.jpg) |

## New in 4.1

- **Add your own car.** Make one in an AI 3D tool, or use any GLB model. Pick it in the menu and drive it. No code. [How](docs/cars.md#add-your-own-car)
- **Light that fits each surface.** Dull dirt, worn tyre tracks, wet ground in the rain.
- **Better trees and grass.** Full crowns with real branches, and thicker grass that matches the ground.
- **Smoother roads.** Roads join with far fewer bumps.
- **Better cockpits.** Barer, more real race cabins, and a cabin you can see at night.

From 4.0: **Road Memory** paints each road's real age, cracks and traffic wear from US government records. Aerial photos draw the ground at about 0.25 m a pixel.

Everything else: [what's new](CHANGELOG.md).

## Start in a minute

1. [Download the setup](https://github.com/simcruisegame/osds/releases) and install it.
2. Pick a place: press `/` and type any US address.
3. Drive. Press Tab (Menu on a controller) for roads, tracks, cars and settings.

You need 64-bit Windows 10 or 11, a DirectX 12 graphics card with 6 GB, 16 GB of memory, and internet for the maps. [More on PC needs](docs/install.md).

## Where to go

| Famous road | Length |
|---|---|
| Tail of the Dragon, NC/TN: 318 curves | 10.8 mi |
| Big Sur, CA: cliffs over the Pacific | 13.2 mi |
| Monument Valley, UT | 6.2 mi |
| Ocean Drive, Miami Beach (works offline) | 1.3 mi |

**36 race tracks:** 22 ovals and 14 road courses, with their real shape and published banking. Daytona, Talladega, Bristol, Laguna Seca, Road America, Watkins Glen and more ([all tracks](docs/tracks.md)). Drive a hot lap against your own ghost, or race up to 11 cars.

## What to drive

| Road cars | Race cars |
|---|---|
| 2001 Mazda Miata | Stock Car |
| MINI Cooper S | Open-Wheel Car |
| Porsche 911 Carrera S | Le Mans Prototype |
| | GT1 Race Car |
| | Formula Car |

The road cars are tuned to match published road tests ([how](docs/cars.md)). The race cars are generic, and some of their numbers are estimates.

Want something else? [Add your own car](docs/cars.md#add-your-own-car) from the menu.

## Controls

| Action | Keyboard | Xbox controller |
|---|---|---|
| Throttle / brake | W / S | Right / left trigger |
| Steer | A / D | Left stick |
| Shift up / down | E / Q | RB / LB |
| Automatic / manual | T | Right-stick click |
| Camera | C | Y |
| Back on the road (hold to restart) | R | View |
| Pause menu | Tab | Menu |

USB wheels work too. [All controls](docs/controls.md).

## Known issues

- Some shade, such as inside tree crowns, is still too dark.
- The first drive after installing can stall for a moment a few times. It clears up by itself.
- Sharp ground photos can take a minute or more to arrive on your first visit to a place.
- Small bumps remain where map tiles meet, on some roads and tracks.
- Very long bridges can throw the car at a tile border.
- About 14 tracks have no road into them. Start them from **Race tracks** in the pause menu.
- Races start from the back of the grid. There is no qualifying yet.
- Ultra needs a strong graphics card. On a laptop, use High or Medium.

[Full list for each release](CHANGELOG.md).

## Build from source

You need Unreal Engine 5.8, Visual Studio 2022 Build Tools (C++ game workload) and [Bun](https://bun.com/). In PowerShell, with the editor closed:

```powershell
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Build\BatchFiles\Build.bat' OSDSEditor Win64 Development -Project="$PWD\OSDS.uproject" -WaitMutex
& 'C:\Program Files\Epic Games\UE_5.8\Engine\Binaries\Win64\UnrealEditor.exe' "$PWD\OSDS.uproject" -game
```

Tests: `powershell -ExecutionPolicy Bypass -File scripts\check.ps1` (add `-Filter OSDS.Vehicle` for one part). Options, captures and packaging: [docs/unreal-building.md](docs/unreal-building.md).

| Folder | What |
|---|---|
| `Source/OSDS/` | The game (C++): car physics, world, menus, tests |
| `helper/` | Map helper (Bun): turns public data into tiles |
| `data/` | Car data, car models, the bundled offline tiles |
| `scripts/` | Build, test, package, release |
| `docs/` | How it works, building, cars, research |

## Docs

**Players:** [Install](docs/install.md) · [Controls](docs/controls.md) · [Cars](docs/cars.md) · [Tracks](docs/tracks.md) · [Roadmap](docs/roadmap.md)

**Developers:** [How it works](docs/technical-deep-dive.md) · [Code layout](docs/unreal-architecture.md) · [Building](docs/unreal-building.md) · [Data sources](docs/data-sources.md) · [Contributing](CONTRIBUTING.md) · [Security](SECURITY.md) · [Code of Conduct](CODE_OF_CONDUCT.md)

## Contributing and contact

OSDS is open source, and contributions are welcome. Read [CONTRIBUTING.md](CONTRIBUTING.md) before you open a pull request.

- **Bug:** [open an issue](https://github.com/simcruisegame/osds/issues/new?template=bug_report.yml). Tell us the car, the place, and what happened just before the fault.
- **Question or idea:** write to [hello@maeaisolutions.com](mailto:hello@maeaisolutions.com).

## License and credits

Code: [MIT](LICENSE). Data, imagery, models and fonts keep their own licences: [CREDITS.md](CREDITS.md), [docs/data-sources.md](docs/data-sources.md), [`licenses/`](licenses/), [Credits.txt](Credits.txt).

- Map data © [OpenStreetMap](https://www.openstreetmap.org/copyright) contributors (ODbL), via [OpenFreeMap](https://openfreemap.org/) / [OpenMapTiles](https://openmaptiles.org/); search by [Photon](https://photon.komoot.io/); buildings also from [Overture Maps](https://overturemaps.org/) and the USACE National Structure Inventory.
- Elevation, aerial photos and land cover: USGS (3DEP), USDA (NAIP), LANDFIRE, MRLC (NLCD), Mapzen, NASA, Copernicus Sentinel-2. Tree heights: [CHMv2](https://registry.opendata.aws/dataforgood-fb-forestsv2/) by Meta and WRI, 2026, imagery © 2016 Vantor ([CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)), changed. Climate: Köppen-Geiger 1991-2020, Beck et al. (2023), CC BY 4.0. Weather: [Open-Meteo.com](https://open-meteo.com/) (CC BY 4.0) and NOAA.
- AI models: Stable Diffusion XL (textures), Real-ESRGAN, SatlasPretrain, Detectron2, run with ONNX Runtime ([details](CREDITS.md)).
- Cars: Sketchfab models under CC BY 4.0, among them the Mazda MX-5 (NB) by [niev](https://sketchfab.com/niev), the 1965 Mustang by Kristian LaGrange, the Porsche 911 992 Carrera S by [Nieve5677](https://sketchfab.com/niev) and the 1985 Camaro IROC-Z by Tony; the Mini Cooper S is the [CARLA](https://carla.org/) Team's model. Signal poles, roadside plants and wall textures: CARLA simulator content (CC BY 4.0). Textures: Poly Haven, Innerscene, OpenGameArt (CC0). Font: Overpass (SIL OFL 1.1).
- Built with [Unreal Engine](https://www.unrealengine.com/) and [Bun](https://bun.com/).

Car names are trademarks of their owners. OSDS uses them only to name the real cars that the models show.

OSDS was called SimCruise until 2.0.3, and the code kept that name inside until 2.1.1; from 2.1.2 everything is OSDS, and the game moves old settings and the map cache from `%LOCALAPPDATA%\SimCruise` to `%LOCALAPPDATA%\OSDS` on its first start.

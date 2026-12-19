<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/brand/png/osds-lockup-full-white.png">
    <img src="docs/brand/png/osds-lockup-full.png" alt="OSDS, Open Source Driving Simulator" width="460">
  </picture>
</p>

<p align="center">
  <b>Drive your favorite US roads. Race at 36 tracks.</b><br>
  Free and open source, for Windows. Made in Unreal Engine 5.
</p>

<p align="center">
  <a href="https://github.com/simcruisegame/osds/releases"><b>Download for Windows</b></a>
  · <a href="https://simcruisegame.github.io/osds/">Website</a>
  · <a href="docs/controls.md">Controls</a>
  · <a href="CHANGELOG.md">What's new</a>
  · <a href="docs/release/notes/4.1.0.md#how-osds-started">How OSDS started</a>
  · <a href="#support-osds">Support OSDS</a>
  · <a href="https://simcruisegame.github.io/osds/physics.html">Explore car physics</a>
</p>

<p align="center">
  <a href="https://github.com/simcruisegame/osds/releases"><img alt="Latest release" src="https://img.shields.io/github/v/release/simcruisegame/osds?include_prereleases&sort=semver"></a>
  <a href="https://github.com/simcruisegame/osds/releases"><img alt="Downloads" src="https://img.shields.io/github/downloads/simcruisegame/osds/total"></a>
  <a href="LICENSE"><img alt="License: MIT" src="https://img.shields.io/badge/code-MIT-blue"></a>
  <a href="https://www.unrealengine.com/"><img alt="Made with Unreal Engine 5.8" src="https://img.shields.io/badge/Unreal_Engine-5.8-0e1128?logo=unrealengine&logoColor=white"></a>
</p>

<p align="center">
  <img src="docs/images/release-4.1.0/01-hero.jpg" alt="The 2001 Miata on US 129, Tail of the Dragon" width="900">
</p>

## Start driving

![Three steps: download the file that ends in -setup.exe, run it, then drive. Ocean Drive works offline, other places need internet.](docs/images/guide/install-steps.svg)

**[Download for Windows](https://github.com/simcruisegame/osds/releases/latest)** · [Help with installing, and what your PC needs](docs/install.md)

![Xbox controller: right trigger go, left trigger brake, left stick steer, B handbrake, Y camera, Menu opens the menu.](docs/images/guide/controller.svg)

On a keyboard: **W** go, **S** brake, **A** and **D** steer, **C** camera, **/** find a place. [All controls](docs/controls.md)

## Go anywhere in the US

| Ocean Drive, Florida | US 201, Maine |
|---|---|
| ![Miata in Miami Beach](docs/images/release-4.1.0/miami-chase.jpg) | ![MINI Cooper S beside the river in Maine](docs/images/release-4.1.0/03.jpg) |
| **Tail of the Dragon, Tennessee** | **Big Sur, California** |
| ![Porsche 911 on a forest road](docs/images/release-4.1.0/05.jpg) | ![Porsche 911 above the Pacific](docs/images/release-4.1.0/06.jpg) |

## Race at 36 real tracks

![Outlines of the 22 ovals at the same scale, with length and banking.](docs/images/guide/track-ovals.svg)

Plus [14 road courses](docs/tracks.md). Race up to 11 other cars, or chase your best lap.

## Pick from nine cars

![Bar chart of 0-60 mph, stopping from 70 mph and cornering grip for all nine cars. The MINI and the Porsche use real road tests; all other numbers are estimates.](docs/images/guide/cars-compare.svg)

[More about the cars](docs/cars.md) · [Add your own car](docs/cars.md#add-your-own-car)

## New in 4.2

- **Traffic** is on: Off, Reduced or Full.
- **Drafting:** get a tow behind another car.
- **Stock Car 2026**, a ninth car.
- **Gas stations** with canopies and name signs.
- **Lit rooms** behind windows.
- **Your head moves** a little in the driver's seat.

![Drafting: on a straight you catch the car ahead. Close behind in a fast corner you have less front grip.](docs/images/guide/race-draft.svg)

## How it works

![Four steps: the line on the map, the shape of the ground, the width and lanes, then the finished road.](docs/images/guide/road-build.svg)

[How OSDS works](docs/technical-overview.md) · [Where the world comes from](docs/data-sources.md) · [Play with the car physics](https://simcruisegame.github.io/osds/physics.html)

**Known problems:** the first drive can stutter, a new place can take a minute to get sharp, you may feel bumps on long bridges, and some roads in Chicago have gaps beside them. If a map service is down, a road may not load: try Miami Beach. The turbo Miata can slide on a tight launch.

## Help out

[Report a bug](https://github.com/simcruisegame/osds/issues/new?template=bug_report.yml) · [Contribute](CONTRIBUTING.md) · [Build it yourself](docs/building.md) · [Roadmap](docs/roadmap.md) · [Security](SECURITY.md) · [Code of Conduct](CODE_OF_CONDUCT.md)

### Support OSDS

Want to donate? Email [hello@maeaisolutions.com](mailto:hello@maeaisolutions.com?subject=OSDS%20donation).

## Licence and credits

The code is free to use ([MIT](LICENSE)). Map data © [OpenStreetMap](https://www.openstreetmap.org/copyright) contributors. Everyone we thank: [CREDITS.md](CREDITS.md).

<details>
<summary>Full credits</summary>

Code: [MIT](LICENSE). Data, imagery, models and fonts keep their own licences: [CREDITS.md](CREDITS.md), [docs/data-sources.md](docs/data-sources.md), [`licenses/`](licenses/), [Credits.txt](Credits.txt).

- Map data © [OpenStreetMap](https://www.openstreetmap.org/copyright) contributors (ODbL), via [OpenFreeMap](https://openfreemap.org/) / [OpenMapTiles](https://openmaptiles.org/); search by [Photon](https://photon.komoot.io/); buildings also from [Overture Maps](https://overturemaps.org/) and the USACE National Structure Inventory.
- Elevation, aerial photos and land cover: USGS (3DEP), USDA (NAIP), LANDFIRE, MRLC (NLCD), Mapzen, NASA, Copernicus Sentinel-2. Tree heights: [CHMv2](https://registry.opendata.aws/dataforgood-fb-forestsv2/) by Meta and WRI, 2026, imagery © 2016 Vantor ([CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)), changed. Climate: Köppen-Geiger 1991-2020, Beck et al. (2023), CC BY 4.0. Weather: [Open-Meteo.com](https://open-meteo.com/) (CC BY 4.0) and NOAA.
- AI models: Stable Diffusion XL (textures), Real-ESRGAN, SatlasPretrain, Detectron2, run with ONNX Runtime ([details](CREDITS.md)).
- Cars: Sketchfab models under CC BY 4.0, among them the Mazda MX-5 (NB) by [niev](https://sketchfab.com/niev), the 1965 Mustang by Kristian LaGrange, the Porsche 911 992 Carrera S by [Nieve5677](https://sketchfab.com/niev) and the 1985 Camaro IROC-Z by Tony; the Mini Cooper S is the [CARLA](https://carla.org/) Team's model. Signal poles, roadside plants and wall textures: CARLA simulator content (CC BY 4.0). Textures: Poly Haven, Innerscene, OpenGameArt (CC0). Font: Overpass (SIL OFL 1.1).
- Built with [Unreal Engine](https://www.unrealengine.com/) and [Bun](https://bun.com/).

Car names are trademarks of their owners. OSDS uses them only to name the real cars that the models show.

OSDS was called SimCruise until 2.0.3, and the code kept that name inside until 2.1.1; from 2.1.2 everything is OSDS, and the game moves old settings and the map cache from `%LOCALAPPDATA%\SimCruise` to `%LOCALAPPDATA%\OSDS` on its first start.

</details>

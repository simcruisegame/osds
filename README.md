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
  <img src="docs/images/release-4.1.0/01-hero.jpg" alt="OSDS 4.1: the 2001 Miata in the trees on US 129, Tail of the Dragon" width="900">
</p>

OSDS started with a conversation about driving our favorite roads in a game. [Read the story](docs/release/notes/4.1.0.md#how-osds-started) or try a road you know.

**[Download 4.1 for Windows](https://github.com/simcruisegame/osds/releases/tag/v4.1.0)** · [Previous version](https://github.com/simcruisegame/osds/releases/tag/v4.0.0)

The turbo Miata can slide on a tight launch. See the [test results](docs/release/v4.1.0-report.md) before choosing a build.

## Your first drive

1. [Download the Windows installer](https://github.com/simcruisegame/osds/releases) ending in **-setup.exe**. For a portable copy, extract the Windows ZIP and run **OSDS.exe**.
2. Start on **Ocean Drive** in Miami Beach, which works offline. Or press **/** and enter a US address.
3. Use **W** to accelerate, **A** and **D** to steer, and **S** to brake. Press **C** to change the view.

You'll need 64-bit Windows 10 or 11, 16 GB of RAM and a DirectX 12 graphics card with 6 GB of video memory. New places need internet access. [Installation help](docs/install.md)

| Action | Keyboard | Xbox controller |
|---|---|---|
| Accelerate / brake | W / S | RT / LT |
| Steer | A / D | Left stick |
| Handbrake | Hold H | Hold B |
| Automatic / manual | T | Right-stick click |
| Shift up / down in manual | E / Q | RB / LB |
| Change camera | C | Y |
| Return to road / restart | Tap / hold R | Tap / hold View |
| Pick a car, road or race | Tab | Menu |

[All controls and wheel setup](docs/controls.md) · [What's new in 4.1](docs/release/notes/4.1.0.md) · [Roadmap](docs/roadmap.md)

[Watch the 15-second gameplay intro](https://simcruisegame.github.io/osds/#film)

## Pick a drive

| Ocean Drive, Florida | US 201, Maine |
|---|---|
| ![Miata in Miami Beach](docs/images/release-4.1.0/miami-chase.jpg) | ![MINI Cooper S beside the river in Maine](docs/images/release-4.1.0/03.jpg) |

- **Cruise.** Try the 318 curves of the Tail of the Dragon or follow the Pacific coast at Big Sur. Find both under **Famous roads**.
- **Race.** Choose from [22 ovals and 14 road courses](docs/tracks.md). Chase your best-lap ghost or line up against up to 11 opponents. Use **Race tracks** to reach circuits disconnected from public roads.
- **Choose from nine cars.** Drive the turbo 2001 Miata, 2015 MINI Cooper S or Porsche 911 Carrera S. Racing options include two generations of Stock Car, Open-Wheel Car, Le Mans Prototype, GT1 and Formula Car. The race cars use estimated specifications. [See the car data](docs/cars.md)
- **Bring your own car.** In 4.1 you can [import a GLB model](docs/cars.md#add-your-own-car) and choose an existing car for its handling.

## Under the hood

[Explore the interactive car physics demo](https://simcruisegame.github.io/osds/physics.html) or [read how the simulator works](docs/technical-deep-dive.md).

![OSDS combines public map data, elevation and aerial photos to build roads and saves reusable data on your PC.](docs/images/road-data.svg)

OSDS keeps up to about 2 GiB of shared map data on your PC. Road shapes and elevation take priority over older imagery. A new place can take a minute to sharpen, and missing data can prevent a road from loading. Try Miami Beach when a map service is down.

**Known issues.** The first drive can stutter. Try Medium on a laptop. Watch for bumps at tile boundaries, especially on long bridges, and occasional gaps beside roads in Chicago. [Full release history](CHANGELOG.md)

## Support OSDS

- [Report a bug](https://github.com/simcruisegame/osds/issues/new?template=bug_report.yml). Include the car, location and what happened just before the problem.
- [Contribute](CONTRIBUTING.md) a fix, a better explanation or a public data source.
- **Want to donate?** Email [hello@maeaisolutions.com](mailto:hello@maeaisolutions.com?subject=OSDS%20donation) for donation details. Questions and ideas are welcome too.

## Build from source

Start with the [Unreal Engine 5.8 build guide](docs/unreal-building.md). It covers Visual Studio, [Bun](https://bun.com/) and the map helper.

[Code layout](docs/unreal-architecture.md) · [Security](SECURITY.md) · [Code of Conduct](CODE_OF_CONDUCT.md)

## License and credits

Code: [MIT](LICENSE). Data, imagery, models and fonts keep their own licences: [CREDITS.md](CREDITS.md), [docs/data-sources.md](docs/data-sources.md), [`licenses/`](licenses/), [Credits.txt](Credits.txt).

- Map data © [OpenStreetMap](https://www.openstreetmap.org/copyright) contributors (ODbL), via [OpenFreeMap](https://openfreemap.org/) / [OpenMapTiles](https://openmaptiles.org/); search by [Photon](https://photon.komoot.io/); buildings also from [Overture Maps](https://overturemaps.org/) and the USACE National Structure Inventory.
- Elevation, aerial photos and land cover: USGS (3DEP), USDA (NAIP), LANDFIRE, MRLC (NLCD), Mapzen, NASA, Copernicus Sentinel-2. Tree heights: [CHMv2](https://registry.opendata.aws/dataforgood-fb-forestsv2/) by Meta and WRI, 2026, imagery © 2016 Vantor ([CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)), changed. Climate: Köppen-Geiger 1991-2020, Beck et al. (2023), CC BY 4.0. Weather: [Open-Meteo.com](https://open-meteo.com/) (CC BY 4.0) and NOAA.
- AI models: Stable Diffusion XL (textures), Real-ESRGAN, SatlasPretrain, Detectron2, run with ONNX Runtime ([details](CREDITS.md)).
- Cars: Sketchfab models under CC BY 4.0, among them the Mazda MX-5 (NB) by [niev](https://sketchfab.com/niev), the 1965 Mustang by Kristian LaGrange, the Porsche 911 992 Carrera S by [Nieve5677](https://sketchfab.com/niev) and the 1985 Camaro IROC-Z by Tony; the Mini Cooper S is the [CARLA](https://carla.org/) Team's model. Signal poles, roadside plants and wall textures: CARLA simulator content (CC BY 4.0). Textures: Poly Haven, Innerscene, OpenGameArt (CC0). Font: Overpass (SIL OFL 1.1).
- Built with [Unreal Engine](https://www.unrealengine.com/) and [Bun](https://bun.com/).

Car names are trademarks of their owners. OSDS uses them only to name the real cars that the models show.

OSDS was called SimCruise until 2.0.3, and the code kept that name inside until 2.1.1; from 2.1.2 everything is OSDS, and the game moves old settings and the map cache from `%LOCALAPPDATA%\SimCruise` to `%LOCALAPPDATA%\OSDS` on its first start.

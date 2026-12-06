<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/brand/png/osds-lockup-full-white.png">
    <img src="docs/brand/png/osds-lockup-full.png" alt="OSDS, Open Source Driving Simulator" width="460">
  </picture>
</p>

<p align="center">
  <b>Drive any real road in the US, and 36 real race tracks.</b><br>
  A free, open-source driving simulator for Windows, made in Unreal Engine 5.<br>
  Roads, terrain, buildings and trees are built live from OpenStreetMap, USGS elevation and aerial photos.<br>
  Cars are calibrated against real road tests. Keyboard, Xbox controller or USB wheel.
</p>

> **Note from the developer:** (PLEASE STAR ON GITHUB <3) 4.1 is out, with races against other cars, a lap timer, tyre heat and new engine sound, and more is in the works ([see what is coming](#coming-next)). This is an open-source project started by a solo developer (and Claude, mostly). Everyone is encouraged to jump in, contribute, and send PRs to help build this together!
>
> Backstory: a couple of weeks ago this whole game was just a random idea. I started messaging Claude about modern game development, open-source architecture, and licensing for integrating other projects and data, and it started blowing my mind. This is a fun project, and I would love to see others contribute! I know it has a lot of bugs, but I don't want to throw a ton of money at this, so I have a $20 a month Claude sub developing as efficiently as possible.
>
> Thank you for being a part of my new hobby. Questions? Write to [hello@maeaisolutions.com](mailto:hello@maeaisolutions.com). More to come!

<p align="center">
  <a href="https://github.com/simcruisegame/osds/releases/latest"><b>Download for Windows</b></a>
  · <a href="https://simcruisegame.github.io/osds/">Website</a>
  · <a href="docs/controls.md">Controls</a>
  · <a href="CHANGELOG.md">What's new</a>
  · <a href="#coming-next">Coming next</a>
  · <a href="docs/technical-deep-dive.md">How it works</a>
</p>

<p align="center">
  <a href="https://github.com/simcruisegame/osds/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/simcruisegame/osds?include_prereleases&sort=semver"></a>
  <a href="https://github.com/simcruisegame/osds/releases"><img alt="Downloads" src="https://img.shields.io/github/downloads/simcruisegame/osds/total"></a>
  <a href="LICENSE"><img alt="License: MIT" src="https://img.shields.io/badge/code-MIT-blue"></a>
  <a href="https://www.unrealengine.com/"><img alt="Made with Unreal Engine 5.8" src="https://img.shields.io/badge/Unreal_Engine-5.8-0e1128?logo=unrealengine&logoColor=white"></a>
</p>

<p align="center">
  <img src="docs/images/release-3.0.0/01-porsche-ocean-drive-chase.jpg" alt="The Porsche 911 Carrera S on Ocean Drive, Miami Beach, past the Art Deco hotels, built from real map data" width="900">
</p>

## TL;DR

- **Download** the setup from [Releases](https://github.com/simcruisegame/osds/releases/latest), install, play. Windows 10/11, DirectX 12 GPU with 6 GB, 16 GB RAM, internet ([details](docs/install.md)).
- **Drive anywhere:** press `/` and type a US place. Tab (Menu on the pad) opens the pause menu: GPS route, famous roads, car, view, settings.
- **No account, no keys, no telemetry.** Only free public data, cached on your disk.
- **36 real race tracks:** Daytona, Talladega, Watkins Glen, Road America, Laguna Seca and more, with the real banking ([the tracks](docs/tracks.md)).
- **Four cars:** Mazda Miata (2001), Corvette C8, MINI Cooper S and Porsche 911 Carrera S, each tuned to real road tests ([the cars](docs/cars.md)).
- **Early days.** It is a driving simulator first. See [known issues](#known-issues).

## Famous roads

Pause menu > **Famous roads**, and the GPS takes you along:

| Road | Length |
|---|---|
| Tail of the Dragon, US 129 (NC/TN): 318 curves | 10.8 mi |
| Big Sur, CA 1: Bixby Creek Bridge to Big Sur | 13.2 mi |
| Monument Valley, US 163 (UT) | 6.2 mi |
| Ocean Drive, Miami Beach (works offline) | 1.3 mi |

## Race tracks

Pause menu > **Race tracks**: 22 ovals (every oval on the top US stock-car schedule, plus Chicagoland, Gateway and more) and 14 road courses (Watkins Glen, Road America, Laguna Seca, Sebring, Road Atlanta, VIR, COTA, Mid-Ohio, Barber, Lime Rock, Sonoma, the Charlotte Roval, the Indianapolis road course, the Long Beach streets). You start on the start/finish straight, facing the way the races run, on the track as OpenStreetMap maps it, banked as published (Daytona 31°, Talladega 33°, Bristol 26°), with walls and catch fences on the ovals and kerbs on the road courses. The list, figures and sources are in [docs/tracks.md](docs/tracks.md). OSDS is not affiliated with or endorsed by any track or racing series.

## Controls

| Action | Keyboard | Xbox controller |
|---|---|---|
| Throttle / brake | W / S | Right / left trigger |
| Steer | A / D | Left stick |
| Shift up / down (manual; automatic clutch by default) | E / Q | RB / LB |
| Automatic / manual | T | Right-stick click |
| Camera | C | Y |
| Back on the road | R | View |
| Pause menu | Tab | Menu |

Everything else, including stability control (ESC): [docs/controls.md](docs/controls.md).

## Screenshots

| | |
|---|---|
| ![The Corvette C8 on the banking at Daytona International Speedway, below the catch fence](docs/images/release-3.0.0/02-c8-daytona-chase.jpg) | ![From the Corvette C8's seat at Daytona](docs/images/release-3.0.0/03-c8-daytona-cockpit.jpg) |
| *Corvette C8, Daytona (new in 3.0)* | *Corvette cockpit, Daytona* |
| ![From the 2001 Miata's seat on the front straight at Road America](docs/images/release-3.0.0/04-miata-road-america-cockpit.jpg) | ![The Mini Cooper S at a junction in a small Maine town, with traffic](docs/images/release-3.0.0/05-mini-maine-traffic-chase.jpg) |
| *Miata cockpit, Road America (new in 3.0)* | *Mini Cooper S, Maine* |
| ![The Corvette C8 on US 129, the Tail of the Dragon](docs/images/release-3.0.0/06-c8-tail-of-the-dragon-chase.jpg) | ![The Porsche 911 Carrera S on Ocean Drive, Miami Beach](docs/images/release-3.0.0/01-porsche-ocean-drive-chase.jpg) |
| *Corvette C8, Tail of the Dragon* | *Porsche 911, Ocean Drive (new in 3.0)* |

More in [docs/images/](docs/images/).

## Coming next

There is no date yet. This is the plan, and plans can change.

**New in 4.1:** races against 1 to 11 cars at the race tracks, a lap timer with sectors and a ghost of your best lap, tyre and brake heat, a new engine sound, your own cars from a folder, and a message in the menu when a newer version is out. [Full notes](docs/release/notes/4.1.0.md)

**In work now:**

- **Race setup.** Practice, qualifying and time trial sessions, a grid from qualifying, and a results screen.
- **Carstellation, the car builder.** It makes a car for the game from photos and documents of the real car. An engineer check makes sure that the numbers agree with the real car.
- **Real cockpits.** The inside of each car will look like the inside of the real car.
- **A more real world.** Ground cover, plants, worn surfaces and building depth near the car.

**Planned:**

- A garage where you change the rims, the tyres and the colour.
- Updates from inside the game.
- The map is saved while you play, so a place loads faster the next time.

Do you want to help? Read [CONTRIBUTING.md](CONTRIBUTING.md) and open a pull request.

## Known issues

- Some shade (the inside of tree crowns, a car's cabin in some light) is still too dark.
- About 14 of the 36 race tracks have no road into them; start them from **Race tracks** in the pause menu.
- Phoenix and Dover have one small bump each where two map tiles meet.
- Very long bridges (the 8 km Mackinac Bridge) can still throw the car at a map-tile border.
- The Ultra preset needs a strong graphics card; on a laptop, use High or Medium.
- The dashboard is too pale in some light (the low sun from the side).
- The sport jet's wingtip trails are faint.
- There is no practice or qualifying session yet; the garage (rims, tyres, colour) is planned. See [Coming next](#coming-next).
- Full list per release: [CHANGELOG.md](CHANGELOG.md).

## Build from source

Needs Unreal Engine 5.8, Visual Studio 2022 Build Tools (C++ game workload) and [Bun](https://bun.com/). In PowerShell, editor closed:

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

For players: [Installing and PC needs](docs/install.md) · [Controls and menus](docs/controls.md) · [The cars](docs/cars.md) · [What's next (roadmap)](docs/roadmap.md)

For developers: [How the game works](docs/technical-deep-dive.md) · [How the code is organised](docs/unreal-architecture.md) · [Building from source](docs/unreal-building.md) · [Where the data comes from](docs/data-sources.md) · [Contributing](CONTRIBUTING.md) · [Security](SECURITY.md) · [Code of Conduct](CODE_OF_CONDUCT.md)

## Questions, and thank you

Do you have a question or an idea? Write to [hello@maeaisolutions.com](mailto:hello@maeaisolutions.com). For a bug, please [open an issue](https://github.com/simcruisegame/osds/issues/new?template=bug_report.yml).

Thank you for being part of my new hobby. Each download, star, bug report and pull request helps. If you like OSDS, please star the repo and show it to a friend who likes cars.

## License and credits

Code: [MIT](LICENSE). Data, imagery, models and fonts keep their own licences: [CREDITS.md](CREDITS.md), [docs/data-sources.md](docs/data-sources.md), [`licenses/`](licenses/), [Credits.txt](Credits.txt).

- Map data © [OpenStreetMap](https://www.openstreetmap.org/copyright) contributors (ODbL), via [OpenFreeMap](https://openfreemap.org/) / [OpenMapTiles](https://openmaptiles.org/); search by [Photon](https://photon.komoot.io/); buildings also from [Overture Maps](https://overturemaps.org/) and the USACE National Structure Inventory.
- Elevation, aerial photos and land cover: USGS (3DEP), USDA (NAIP), LANDFIRE, MRLC (NLCD), Mapzen, NASA, Copernicus Sentinel-2. Tree heights: [CHMv2](https://registry.opendata.aws/dataforgood-fb-forestsv2/) by Meta and WRI, 2026, imagery © 2016 Vantor ([CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)), changed. Climate: Köppen-Geiger 1991-2020, Beck et al. (2023), CC BY 4.0. Weather: [Open-Meteo.com](https://open-meteo.com/) (CC BY 4.0) and NOAA.
- AI models: Stable Diffusion XL (textures), Real-ESRGAN, SatlasPretrain, Detectron2, run with ONNX Runtime ([details](CREDITS.md)).
- Cars: Sketchfab models under CC BY 4.0, among them the Mazda MX-5 (NB) by [niev](https://sketchfab.com/niev), the 1965 Mustang by Kristian LaGrange, the Corvette C8 by Hari Prasath R, the Porsche 911 992 Carrera S by [Nieve5677](https://sketchfab.com/niev) and the 1985 Camaro IROC-Z by Tony; the Mini Cooper S is the [CARLA](https://carla.org/) Team's model. Signal poles, roadside plants and wall textures: CARLA simulator content (CC BY 4.0). Textures: Poly Haven, Innerscene, OpenGameArt (CC0). Font: Overpass (SIL OFL 1.1).
- Built with [Unreal Engine](https://www.unrealengine.com/) and [Bun](https://bun.com/).

OSDS was called SimCruise until 2.0.3, and the code kept that name inside until 2.1.1; from 2.1.2 everything is OSDS, and the game moves old settings and the map cache from `%LOCALAPPDATA%\SimCruise` to `%LOCALAPPDATA%\OSDS` on its first start.

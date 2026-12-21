# Contributing to OSDS

You can help without writing code. Pick one thing you noticed on a drive.

| I want to… | Start here |
|---|---|
| Report a driving problem | [File a bug](https://github.com/simcruisegame/osds/issues/new?template=bug_report.yml) with the car, road and steps to reproduce it. |
| Suggest a feature | Check the [roadmap](docs/roadmap.md), then [share your idea](https://github.com/simcruisegame/osds/issues/new?template=feature_request.yml). |
| Share a public data source | [Send the source URL and licence](https://github.com/simcruisegame/osds/issues/new?template=data_source.yml). |
| Fix the docs | Edit the relevant page in [docs](docs/) and check its links. |
| Change the game | Follow the [build guide](docs/unreal-building.md) and use the checks below. |

[Back to the game](README.md) · [Code of Conduct](CODE_OF_CONDUCT.md) · [Report a security issue privately](SECURITY.md)

## Running the tests

From PowerShell in the project folder, run a quick check while you work and the full suite before merging.

```powershell
# Quick check
powershell -ExecutionPolicy Bypass -File scripts\check.ps1 -Tier fast

# Full suite
powershell -ExecutionPolicy Bypass -File scripts\check.ps1
```

Use `-Filter OSDS.Vehicle` to focus on car physics. Find results in `Saved/Logs`. For map helper changes, run `sh scripts/check-helper.sh`. [Test guide](docs/unreal-building.md#automation-tests) · [Code layout](docs/unreal-architecture.md)

For visual changes, compare captures from the same place and time against licensed photographs and include the GPU and graphics preset.

## Pull requests and issues

Keep a pull request to one stream of work and say in its description what you changed, which check measures it, the numbers before and after, and what is still unverified. For data or asset changes, include the licence entry. For rendering changes, a pair of screenshots from the same place and time helps; say what you tested on (GPU and graphics preset).

For a bug, include your OS, GPU and Unreal Engine version, the F3 readout, the place you were driving (search text or coordinates), whether Weather, Imagery or Street photos were on, and the tail of the newest log in `Saved/Logs`. Bumps, launches and rollovers are especially useful with a location, since the ground there can be reproduced.

## Ground rules

- **No keys, no accounts, no paid services.** Every data source the game talks to must be free to use without registration. If a source needs a token, it does not go in.
- **Licences are part of the change.** New assets must be CC0 or public domain unless they are fetched at runtime under their own terms; record the source URL and licence in `licenses/` (and in `Credits.txt` when it is a bundled asset) in the same commit. Data fetched while driving is cached on the player's machine. ODbL data goes into the repository only for bundled places, tracks and test fixtures, in a folder that [data/LICENSES.md](data/LICENSES.md) lists with its licence and credit; add a new folder there in the same commit. ShareAlike photographs stay out of the game's data.
- **Every change is measurable.** Add or extend an automation test under `Source/OSDS` (`OSDS.*`) for what you change, and put the before and after numbers in the pull request. Screenshots are welcome; numbers are required.
- **Calibration must not regress.** `OSDS.Vehicle.CarTrack.<car>` at the shipping 360 Hz keeps every car inside its bands (0-60 mph ± 0.15 s, 70-0 mph ± 5 ft, skidpad ± 0.02 g of its published figures, see docs/cars.md), whatever else moves.
- **Keep what works.** Tile streaming, the bounded cache, the atlas map, the manual gearbox and Xbox controller support are features, not side effects.
- **Trust the Unreal Engine 5.8 documentation and source.** When a change depends on engine behaviour (renderer features, Chaos, light functions), cite the documentation or the engine source file in the commit or comment.

## Code style

- C++ follows Unreal's conventions (UObject reflection, `F`/`U`/`A` prefixes, tabs) and the existing files' habit of explaining the real-world reason for a number in a comment next to it.
- The helper is plain modern JavaScript (`.mjs`), one space of indentation, no build step beyond Bun's compiler. Dependencies are pinned in `bun.lock`; adding one needs its licence text in `licenses/`.
- Python under `lab/` and `authoring/` is tooling, standard library first. The game must build and run without any of it; `scripts/check.ps1` needs Python 3 for its Material knowledge check.
- Prefer measured values with their source over tuned constants. When a constant is an estimate, say so in a comment, as the car files' `sources` do.

## Where things are

| Path | What it is |
|---|---|
| `Source/OSDS/` | The Unreal client: `Vehicle/` (car physics on a Chaos rigid body), `World/` (tile streaming, roads, buildings, palms, street lights), `Presentation/` (car models), `Environment/` (sun, sky, exposure), `Gameplay/` (input, cameras, HUD, rumble), tests beside each. |
| `Config/`, `Content/` | Unreal project settings; car presentation profiles (`Content/Vehicles/CarPresentation.json`) and calibration overlays. |
| `data/` | Engine-neutral data the client reads: car files, glTF car models, detail photographs, the bundled offline tiles, helper fixtures. |
| `helper/` | The atlas helper: `atlas.mjs` dispatches jobs; each module owns one data source or layer; its JSON datasets and the vendored HDF5 reader (`helper/vendor/`) sit beside them. `scripts\package.ps1` compiles it to `tools\atlas.exe` with Bun. |
| `authoring/` | Model tools: the Sketchfab intake helper (`cars/sketchfab.mjs`) and the Blender car pipeline (`cars/build_car.py`). |
| `lab/` | Measurement studies behind individual features, with their own READMEs, data and reproduction scripts. Older ones say "Sunday Driver". |
| `licenses/`, `Credits.txt` | Per-source terms and attribution; `licenses/` ships with the game. |
| `scripts/` | `check-helper.sh` (map helper tests). |
| `.github/` | Issue and pull-request templates. |
| `docs/` | Player and developer documentation (install, controls, technical overview, data sources, building), the roadmap, history and architecture notes; `docs/images/` holds README images. |

## Versions and releases

**From 4.3 on, OSDS releases once a quarter.** Pull requests do not wait for a release: we review every one, and we merge each one that makes the game better for everyone, as long as it passes the checks above and its data and art have open licences. Merged work goes out in the next quarterly release.

OSDS uses [Semantic Versioning](https://semver.org/): `MAJOR.MINOR.PATCH`. A patch release fixes bugs; a minor release adds features, cars, places or data layers; a major release breaks saved preferences, the cache format or the helper's command line. The version lives in one place, `ProjectVersion` in `Config/DefaultGame.ini`, and the package, zip and installer names read it from there.

`CHANGELOG.md` follows [Keep a Changelog](https://keepachangelog.com/): every change a player would notice gets a line in the top, unreleased section in the same pull request.

Every release must ship a complete package that people can play: the Windows installer and zip with checksums, an updated README with current in-game screenshots, and an installer that was installed, played and uninstalled on a clean user account. Follow [docs/release/RELEASE-CHECKLIST.md](docs/release/RELEASE-CHECKLIST.md); `scripts\release.ps1` builds the Shipping package, the map helper, the installer and the checksums and smoke-tests the game in one step. The Godot 1.x release scripts are at the git tag `godot-final`.

## Security

Never commit keys, tokens, passwords, personal paths or personal information; the game needs none of them. GitHub secret scanning blocks known token formats on push. Report vulnerabilities privately as described in [SECURITY.md](SECURITY.md).

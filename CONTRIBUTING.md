# Contributing to OSDS

Thanks for looking. Everyone taking part follows the [Code of Conduct](CODE_OF_CONDUCT.md).

## In short

- This page is for anyone who wants to change OSDS: code, car data, map data or docs.
- OSDS is a small project with a large ambition. It stays honest by measuring.
- No keys, accounts or paid services. Every data source must be free without sign-up.
- Every change comes with a test and before/after numbers. Screenshots are welcome; numbers are required.
- The cars must stay inside their real-world test results (0-60 mph, 70-0 mph, skidpad).
- New assets must be CC0 or public domain, with the licence recorded in the same commit.
- Run all tests with `powershell -ExecutionPolicy Bypass -File scripts\check.ps1` before a merge.
- What the game is: [README](README.md). What is wanted next: [roadmap](docs/roadmap.md).

**On this page:** [Ground rules](#ground-rules) · [Code style](#code-style) · [Running the tests](#running-the-tests) · [Where things are](#where-things-are) · [Versions and releases](#versions-and-releases) · [Security](#security) · [Pull requests and issues](#pull-requests-and-issues)

## Ground rules

- **No keys, no accounts, no paid services.** Every data source the game talks to must be free to use without registration. If a source needs a token, it does not go in.
- **Licences are part of the change.** New assets must be CC0 or public domain unless they are fetched at runtime under their own terms; record the source URL and licence in `licenses/` (and in `Credits.txt` when it is a bundled asset) in the same commit. ODbL and ShareAlike data is cached on the player's machine, never committed to the repository.
- **Every change is measurable.** Add or extend an automation test under `Source/OSDS` (`OSDS.*`) for what you change, and put the before and after numbers in the pull request. Screenshots are welcome; numbers are required.
- **Calibration must not regress.** `OSDS.Vehicle.CarTrack.<car>` at the shipping 360 Hz keeps every car inside its bands (0-60 mph ± 0.15 s, 70-0 mph ± 5 ft, skidpad ± 0.02 g of its published figures, see docs/cars.md), whatever else moves.
- **Keep what works.** Tile streaming, the bounded cache, the atlas map, the manual gearbox and Xbox controller support are features, not side effects.
- **Trust the Unreal Engine 5.8 documentation and source.** When a change depends on engine behaviour (renderer features, Chaos, light functions), cite the documentation or the engine source file in the commit or comment.

## Code style

- C++ follows Unreal's conventions (UObject reflection, `F`/`U`/`A` prefixes, tabs) and the existing files' habit of explaining the real-world reason for a number in a comment next to it.
- The helper is plain modern JavaScript (`.mjs`), one space of indentation, no build step beyond Bun's compiler. Dependencies are pinned in `bun.lock`; adding one needs its licence text in `licenses/`.
- Python under `lab/` and `authoring/` is tooling, standard library first. The game must build and run without any of it; `scripts/check.ps1` needs Python 3 for its Material knowledge check.
- Prefer measured values with their source over tuned constants. When a constant is an estimate, say so in a comment, as the car files' `sources` do.

## Running the tests

Build the editor target and run every OSDS test headless (about 8 minutes on the reference laptop). It can run while the editor is open: the test editor uses neither the GPU nor MCP port 8000.

```powershell
powershell -ExecutionPolicy Bypass -File scripts\check.ps1
```

While you work, `-Tier fast` skips the slow tests listed in `Config\Tests\Tags.ini` (under 2 minutes). Run the full tier before a merge.

It fails (exit 1) on any failed test, on a filter no test matched, and on an error the game logged outside a test's expectations (an ensure, a fatal error, or an `Error` line from a `LogOSDS*` category), and prints `N passed, N failed, N logged errors`. `-Filter OSDS.Vehicle` (or any prefix) runs a part; `-NoBuild` skips the build; `-EngineDir` (or `UE_ROOT`) points at another engine install. The same run by hand is `UnrealEditor-Cmd.exe OSDS.uproject -ExecCmds="Automation RunTests OSDS;Quit" -unattended -nopause -nullrhi -nosplash -testexit="Automation Test Queue Empty"`. Results are in `Saved/Logs`; the benches log one `CARTRACK`, `LIFTOFF`, `STATICLOAD` or `CONVERGENCE` line per car. The map helper's tests run with `sh scripts/check-helper.sh`. What each test checks is listed in [docs/unreal-building.md](docs/unreal-building.md#automation-tests) and [docs/unreal-architecture.md](docs/unreal-architecture.md).

Visual changes come with captures (`-OsdsDriveCapture`, docs/unreal-building.md) compared against licensed photographs of the place or car.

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

OSDS uses [Semantic Versioning](https://semver.org/): `MAJOR.MINOR.PATCH`. A patch release fixes bugs; a minor release adds features, cars, places or data layers; a major release breaks saved preferences, the cache format or the helper's command line. The version lives in one place, `ProjectVersion` in `Config/DefaultGame.ini`, and the package, zip and installer names read it from there.

`CHANGELOG.md` follows [Keep a Changelog](https://keepachangelog.com/): every change a player would notice gets a line in the top, unreleased section in the same pull request.

Every release must ship a complete package that people can play: the Windows installer and zip with checksums, an updated README with current in-game screenshots, and an installer that was installed, played and uninstalled on a clean user account. Follow [docs/release/RELEASE-CHECKLIST.md](docs/release/RELEASE-CHECKLIST.md); `scripts\release.ps1` builds the Shipping package, the map helper, the installer and the checksums and smoke-tests the game in one step. The Godot 1.x release scripts are at the git tag `godot-final`.

## Security

Never commit keys, tokens, passwords, personal paths or personal information; the game needs none of them. GitHub secret scanning blocks known token formats on push. Report vulnerabilities privately as described in [SECURITY.md](SECURITY.md).

## Pull requests and issues

Keep a pull request to one stream of work and say in its description what you changed, which check measures it, the numbers before and after, and what is still unverified. For data or asset changes, include the licence entry. For rendering changes, a pair of screenshots from the same place and time helps; say what you tested on (GPU and graphics preset).

For a bug, include your OS, GPU and Unreal Engine version, the F3 readout, the place you were driving (search text or coordinates), whether Weather, Imagery or Street photos were on, and the tail of the newest log in `Saved/Logs`. Bumps, launches and rollovers are especially useful with a location, since the ground there can be reproduced.

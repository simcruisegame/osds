# README images

| File | Shot |
|---|---|
| `social-preview.png` | The GitHub and website preview (1280 x 640), made from `authoring/brand/social-preview.html`. The OSDS logo files are in [`docs/brand/`](../brand/README.md). The old OSDS logo is in git history (`authoring/logo/make_logo.py` still draws it). |
| `deep-dive/` | The ten hand-written SVG figures of [the deep dive in pictures](../tech-deep-dive.md), December 2026. Each one names its sources in its description. |
| `guide/` | The pictures of the short docs pages, drawn by the scripts in `scripts/docs/`. |
| `release-4.2.0/` | Pictures from the 4.2.0 game, December 2026. The README, the website and the docs show them. |
| `release-4.1.0/03.jpg` | The MINI on the [cars page](../cars.md). |
| `release-3.0.0/01-porsche-ocean-drive-chase.jpg` | The photo inside the social preview. |

The pictures of older releases and of the first Unreal builds are [at the tag v4.3.0](https://github.com/simcruisegame/osds/tree/v4.3.0/docs/images).

## Regenerating the screenshots

The in-game screenshots come from the Unreal client: `-OsdsDriveCapture` and `-OsdsUiShots`, at the highest settings (see [Drive captures](../unreal-building.md#drive-captures)). The car shots come from the turntable (`OsdsTurntableGameMode`). The Godot 1.x screenshots and their capture script are kept at the git tag `godot-final`.

Captures are MIT like the rest of the repository; the scenery carries the data licences listed in `licenses/`, and the map is © OpenStreetMap contributors (ODbL), so keep that credit if you reuse a screenshot elsewhere.

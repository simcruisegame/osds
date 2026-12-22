# README images

| File | Shot |
|---|---|
| `social-preview.png` | The GitHub and website preview (1280 x 640), made from `authoring/brand/social-preview.html`. The OSDS logo files are in [`docs/brand/`](../brand/README.md). The old OSDS logo is in git history (`authoring/logo/make_logo.py` still draws it). |
| `deep-dive/` | The ten hand-written SVG figures of [the deep dive in pictures](../tech-deep-dive.md), December 2026. Each one names its sources in its description. |
| `release-4.0.0/` | The 4.0.0 pictures, from the packaged game at Ultra, December 2026. The README and the website show them. |
| `unreal-nb1999-front-34-left.jpg`, `unreal-mustang65-front-34-left.jpg`, `unreal-meridian-z-rear-34-left.jpg`, `unreal-nb1999-wheel.jpg`, `unreal-mustang65-steer-driver.jpg` | The Unreal client's car turntable (`OsdsTurntableGameMode`, scalability 4, Lumen), 11 November 2026, scaled to 1200 px; see [unreal-building.md](../unreal-building.md). Car models CC BY 4.0 by their Sketchfab authors (`Credits.txt`). |

## Regenerating the screenshots

The in-game screenshots come from the Unreal client: `-OsdsDriveCapture` and `-OsdsUiShots`, at the highest settings (see [Drive captures](../unreal-building.md#drive-captures)). The car shots come from the turntable (`OsdsTurntableGameMode`). The Godot 1.x screenshots and their capture script are kept at the git tag `godot-final`.

Captures are MIT like the rest of the repository; the scenery carries the data licences listed in `licenses/`, and the map is © OpenStreetMap contributors (ODbL), so keep that credit if you reuse a screenshot elsewhere.

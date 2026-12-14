# Roof form from the aerial photo

Studies for the aerial detection layer (roof shape, ridge, colour per building).

## Sun-split test (hypothesis H2): does not pass

`sun_split.py` fits each mapped outline's roof pixels with four piecewise-constant models (one tone,
two tones split along or across the outline's box, four tones by nearest box side) and picks flat,
gable or hip. No network. Truth: OpenStreetMap `roof:shape` tags, used to score only.

| Photo source | Fit on | Tested on | Roofs | Balanced accuracy | Chance |
|---|---|---|---|---|---|
| USGSImageryOnly basemap, about 0.4 m a pixel requested | Seattle | Portland | 139 | 0.50 | 0.33 |
| USGSImageryOnly basemap | Seattle | Seattle (fit set) | 355 | 0.43 | 0.33 |
| NAIP image service, about 0.4 m a pixel requested | Seattle | Portland | 139 | 0.45 | 0.33 |
| NAIP image service | Seattle | Seattle (fit set) | 355 | 0.43 | 0.33 |

Measured 2026-12-14. The pass mark was 85 % (or within 10 points of a learned roof head).

What the crops show (look at them: the contact sheet is made by the snippet in the thread notes):

- The basemap photo is blurred to about 1.5 m in Seattle. A house roof is a smudge. The NAIP image
  service shows the same block sharply (ridges, cars, driveways) and has a near-infrared band.
- Mapped outlines sit 2 to 5 m off the roofs in the photo, and trees cover many house roofs. A
  model tied to the outline's box then splits the wrong pixels.
- A sharper photo alone did not help this test: the offset and the trees remain.

What follows:

- Roof form from the photo needs a learned reader that tolerates the offset (a roof head on the
  aerial eye, taught by lidar-fitted roofs), or lidar itself. This matches the published work.
- Before any reader, the outline must be registered to the photo (shift the outline to the best
  match of its edge with the photo's edges, a few metres at most).
- The near-infrared band is the cheap win: vegetation over a roof can be masked without a network.

## Reproduce

```sh
python -P lab/roofs/sun_split.py fetch --data <dir> --place seattle-wa
python -P lab/roofs/sun_split.py fetch --data <dir> --place portland-or
python -P lab/roofs/sun_split.py score --data <dir> --fit seattle-wa --test portland-or
```

Needs NumPy and Pillow. Downloads are cached in `<dir>` and are not part of the repository. Sources:
USDA NAIP through the USGS National Map image service (US public domain); OpenStreetMap (ODbL,
© OpenStreetMap contributors), used for scoring only.

# How the race tracks look: first research pass

Race gameplay team, 2026-12-13. Method: say what we want, find what others do, add what we know, form a hypothesis, test it. This page is the first three steps and the hypotheses; nothing here is built or tested yet.

## What we want

A track surface that reads as the real one from the driver's seat: the right asphalt and concrete patches, seams and sealer lines, the dark rubbered line, tyre marks at the braking points and exits, marbles off line, kerbs, run-off and painted lines where the real ones are. At all 36 tracks, and at any raceway on the map.

## What others do

- Commercial sims laser-scan the track from the ground (a point cloud of hundreds of millions of points) and artists build the surface by hand over it; the cloud is a guide, not the mesh, and the physics mesh is separate from the drawn one (iracing.com/track-technology; lfs.net forum post 1914958; Unity, "From LiDAR to lap times"). We cannot scan, and hand work does not reach every track.
- Drone photogrammetry is the cheaper route some studios use (carthrottle.com, "Here's How Game Developers Create Virtual Race Tracks").
- Airborne lidar intensity separates road surface types (open-graded, dense-graded and sealed asphalt, concrete) and finds painted markings, once the intensity is corrected for range and angle (ISPRS Archives XLIII-B3-2020-507; ISPRS Annals V-1-2020-207; Univ. of Waterloo, "Using mobile laser scanning data for automated extraction of road markings"). Concrete returns about 1.77 times the brightness of asphalt in one study (from the same search; the paper is to be read).

## What we have

- Public-domain aerial photos everywhere (NAIP, 30 to 60 cm) and, in some states, far finer ones: Indiana has statewide 6 inch (15 cm) and 3 inch (7.5 cm) photos for some counties, 2021-2024, listed as public domain (gis.iu.edu/s/isdp; the licence line is from a marketplace listing and must be confirmed on the state's page). Texas and New York have 6 inch to 1 foot regional sets (geographic.texas.gov/stratmap/orthoimagery; catalog.data.gov "Statewide Digital Orthoimagery").
- USGS 3DEP lidar with intensity for most of the US (public domain).
- Our own racing line and speed plan for every track (`FOsdsRacingLine`): where cars brake, turn and put power down.
- A lesson from the AI texture bake test: a generative repaint above strength 0.5 invents objects. So a generative model may add grain, never shapes.

## Hypotheses to test

1. **Lidar intensity is a shadow-free photo of the surface.** A 3DEP intensity raster (about 0.5 m at 8 points a square metre) shows asphalt against concrete, patches and paint with no sun shadows, no cars and no grandstand shade, which are the worst faults of an aerial photo used as a ground colour. Test: Indianapolis and Daytona, intensity beside the photo beside the game.
2. **The rubber can be computed, not painted.** Rubber goes down where tyres work hardest. From the racing line's speed plan, the rubber laid at each point is in proportion to the grip used there (braking and cornering g) and falls off across the track from the line; marbles collect just outside it at corner exit. This works at every track with no photo at all, and the photo checks it: the dark line in a 15 cm photo should lie on our line. Test: overlay the computed rubber on the Indiana 3 inch photo of Indianapolis.
3. **Tyre marks belong to the same field.** Black streaks at the end of braking zones and at exits are drawn where the plan asks for more grip than a tyre has in reserve (the same field as 2, thresholded and streaked along the direction of travel).
4. **The photo sets colour and patches at low frequency; a material adds the grain.** The photo (or intensity) gives the surface's tone to about 0.5 m; below that, the asphalt material's own detail takes over, so the 15 cm pixels never show as blur under the car. A generative model is used at most to sharpen within the photo's own shapes (low strength), never to invent.

## Photo sets per track (first pass, 2026-12-14)

Every track has NAIP (USDA, public domain, 60 cm in most states since 2018, 30 cm in some). Finer sets, by state, as far as checked:

| State | Tracks | Finer set | Pixel | Licence | Status |
|---|---|---|---|---|---|
| IN | indianapolis, indianapolisrc | Indiana statewide orthophotos (gis.iu.edu/s/isdp) | 15 cm, 7.5 cm some counties | listed as public domain | confirm on the state's own page |
| NC | charlotte, charlotteroval | NC Orthoimagery Program (NC OneMap), 4-year cycle | 15 cm | not stated in the service metadata | ask NC CGIA before use |
| TX | texas, cota | Texas Imagery Service | 15 cm | restricted licence (Texas public bodies only) | not usable; a public statewide 15 cm set is being bought by TxGIO (TWDB board paper, June 2026) |
| any | urban tracks | USGS High Resolution Orthoimagery (EarthExplorer) | 1 m or finer, 2000-2016 | public domain (USGS) | old; check per tile |
| VA, FL, AL, TN, SC, AZ, NV, KS, MI, PA, DE, GA, IL, IA, NH, NY, CA, WI, CT, OH | the rest | not checked yet | | | next pass |

Sources: usgs.gov EROS HRO page; it.nc.gov ortho program updates and services.nconemap.gov metadata; geographic.texas.gov Texas Imagery Service page and twdb.texas.gov board paper 2026-06. Each set still needs the licence auditor before any pixel goes into the game.

## Next

- A table of the best open photo set for each of the 36 tracks (state, year, pixel size, licence, link), with the licence auditor's check.
- Hypothesis 1 and 2 at Indianapolis, where the best open data is.
- Share the aerial-reading method with the house team, which reads the same photos.

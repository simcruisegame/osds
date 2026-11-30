# Overlapping track pieces at tile seams: findings and design (2026-11-30)

Status: research note. Code on branch `claude/project-thread-1kew4m` (PR 170) up to `c754bd1`.

## The problem

A race track is mapped as several OpenStreetMap ways that share one surface: the oval, a road
course that runs on the oval and parts from it, pit lanes, aprons, access roads. Each tile builds
its own ribbons from the ways clipped to the tile. Where two ribbons overlap, the join pass gives
the later one the earlier one's surface (it snaps or caps the five section columns). Steps and
waves come from three gaps in that:

1. **Order.** The later ribbon takes the earlier one's shape. At Kansas the road course was laid
   first and the oval's inner quarter was capped 1.7 m down to it (a trench beside the racing
   line, the crash in turn 1). Fixed in `059e222`: a racing surface is laid first, the one with the
   larger share of its stations on the oval's loop first.
2. **Seam overhang.** A ribbon's end section is square to the road, not to the tile edge. Where a
   road meets a seam at an angle, its section leans across the edge (4 m at the Kansas
   15504_25019/25020 seam), so part of the tile's surface lies inside the next tile, over whatever
   that tile built. Walls: fixed in `04684b5` (walls are cut at the tile edge). Surfaces: the join
   pass now sees a race track's end on the edge carried on 8 m (`72c4e75`), and a racing seam end
   that lies on another racing surface crossing the same seam takes that surface.
3. **Corners.** At a four-tile corner a ribbon of one tile can lean into a tile that has none of
   the other ribbons (Kansas 15504/15505 x 25019/25020, 39.11293, -94.82842). The two tiles
   cannot agree from their own data. Still open: 0.3-0.6 m steps, 5-8 g jolts at 60 mph.

## Tried and not kept

- **Road ends slid onto the edge line** (`167ae07`, reverted in `c754bd1`). Each column at an end on
  the tile's edge slid along the road onto the edge line. The probe looked better, but the visible
  drive was worse at the corner (51 cm steps, a 22 g jolt). Near a corner a column slid onto one
  edge line can land outside the other edge, and the corner is left to neither tile.
- **Neighbour-aware joins** (`neighbour-track-ribbons.patch` in this folder). The tile built
  later gets its built neighbours' track ribbons near the edges as foreign ribbons, laid first in
  the join pass and removed after it. Its own ribbons meet them, and optionally no triangle of its
  overhang is drawn over a neighbour's carriageway. Result at the Kansas corner: the corner itself
  became smooth, but a 0.3 m hump appeared 5 m away, and the step moved inside the next tile,
  between its own road course and oval. Removing overhang triangles left a 1 m hole where the
  neighbour's ribbon had no surface after all. Not kept.

## What the evidence says

The steps that remain are not mainly about seams. They are two racing surfaces in one tile that
overlap at different heights: a road course is a ribbon with its own section (its own bank and
crown about its own centreline), turned against the oval by up to 30 degrees. Two tilted planes
that cross make a ridge, whatever the join order. The wave metric shows the same thing
(Kansas road course 0.76 m, Texas 0.92 m, Michigan 0.67 m, Road Atlanta 0.61 m).

## Recommended design: one surface per track

Treat a track's racing surface as one height field, not as ribbons that each carry a section.

1. **The track surface function.** For a curated track (`data/tracks`), define the height of the
   racing surface at any point near the loop from data every tile has the same way: the loop
   (OsdsTracks frame), the bank at that point along the loop (published bank, BankAt), and the
   centreline height along the loop from the shared ground model, smoothed along the loop
   with a fixed kernel in loop distance, not in tile metres. Every tile gets the same height at
   the same point, so seams and corners agree by construction.
2. **Ribbons sample it.** A racing ribbon (oval, road course, apron, pit lane where it lies on
   the oval's carriageway) takes each of its five columns from that function wherever the column
   lies on the loop's carriageway, and eases to its own profile over TrackJoinFadeM where it
   leaves. Two ribbons on the oval are then the same plane, with no ridge.
3. **Away from the loop** (a road course's infield section), ribbons keep the present rules; the
   seam pins already agree for one ribbon across a seam.
4. **Tests.** SmoothFromStart already walks the line. Add a check that two tracks' carriageways
   overlapping in any tile (or across tiles, with every tile's mesh) differ by less than 2 cm at
   every shared point ("TRACK ONE SURFACE"), and keep TRACK CLEAR and TRACK WAVE.

Cost: a day of work in OsdsTracks and OsdsRoadNetwork (estimate). It removes the need for the seam
ownership rules above for track surfaces, and it fixes the waves the same way.

## Tools

- `OSDS_SURFACE_AT=lat,lon,radius` (SmoothFromStart): the top of every colliding layer of every
  tile on a 1 m grid, the ribbon stations with all five section columns, and every carriageway
  under the middle column. Labels: tile X mod 10, tile Y mod 10, layer (0 terrain, 1 asphalt,
  2 concrete).
- `OSDS_ALL_TRACKS=1` or `=id,id`; `OSDS_NO_CONTRACTS=1` (tiles built as the game builds them at once).

# The Seam Web

The Seam Web is one pass over a Tile after every builder has made it (OsdsTileBuilder, the detail
builders, the track detail, the street furniture). It makes the layers of the world meet as they do
on a real road: one paved surface under each wheel, no slabs or steps where two pieces join, no
markings where they do not belong, and ground that runs up to the pavement's edge.

Code: `Source/OSDS/Private/World/OsdsSeamWeb.h/.cpp`, the region mesher `OsdsPaveRegion.h/.cpp`.
Data: `data/knowledge/seam-web.json`. Tests: `OSDS.World.SeamWeb.*` (`Tests/OsdsSeamWebTests.cpp`,
whole Tiles in `Tests/OsdsSeamWebJoinTests.cpp`).

## One mesh where carriageways meet

Wherever two carriageways come within 1 m of each other on one level (a crossing, a T, a merge or a
ramp's gore, two ways joined at a bend, a short stub, a turnaround pad on its street), the pieces are
replaced by one resolved paved mesh (`osds.World.SeamWeb.Mesh`):

1. The region is every ribbon cell within 1 m (estimate) of another piece, 3 to 30 m more of each approach
   (estimate; more where the pieces differ more in height), and every junction fill (corner fill, turnaround pad) they touch. Race tracks and
   bridge decks are left out.
2. The footprints are united (Clipper2 through the GeometryProcessing plugin) and gaps narrower than
   1 m are closed (offset out 50 cm and back), so a ribbon that stops short of a junction, a wedge
   at a bend or a slit between two pieces becomes pavement and no ground shows through.
3. The outline is snapped back onto the original vertices and every original vertex on it is kept,
   so each approach's row meets the plain strip vertex for vertex and the curbs stay on their line.
4. Constrained Delaunay triangulation with the holes, with the original vertices inside (crown
   lines) and a 1 m lattice where there are none.
5. One owner at every point: the pieces are ranked by class, then a road before a junction fill, then the
   larger piece. The first keeps its own surface exactly, so the main road's crown and grade do not change.
   Each yielding piece keeps its own shape and takes one smooth correction that meets its owner's edge
   and eases out at about 4 % (at least over 2 m), solved piece by piece with over-relaxed Gauss-Seidel.
   Shared rows and the Tile's edge are fixed.
   A region fails if the join changes a yielding piece's grade by more than 30 % (estimate; it was 12 %), if a fixed row
   stands over 50 cm off the main road (estimate; it was 2 cm: under that the main road's surface stays; the next Tile's end of that row is not moved), or after `osds.World.SeamWeb.LimitWork`. It then keeps its old pieces
   and is logged. The limit counts work, not time, so every PC makes the same ground (a clock of 300 ms, up to 4.4, did not).
6. The faces go into the road layer (so the collision is this mesh), each face owned by the road
   under its centre: that road's markings survive on it, others are cut. Curbs, walks and
   shoulders on the region's edge follow its new heights; a ribbon end's skirt inside it goes.

Driveways, parking lots and plazas are not part of a region: driveways are their own (concrete) mesh,
clipped by ownership; lots and plazas are the ground's paving channel.

## Roads that cross: over, under or join

Bridge decks are left out of the regions, so what goes over what is settled before the web runs, in the road network
(`osds.World.Crossings`, `Source/OSDS/Public/World/OsdsCrossings.h`). At every place where two centre lines cross:

1. **The map's level decides** (OpenStreetMap `layer`; a bridge without one is 1, the ground 0). If the plain road below
   measures 4.5 m or more above the bridge (estimate), the tag is taken as wrong and the heights decide.
2. **On one level, the heights decide:** 3 m apart for plain roads, 1.5 m for two bridges (estimate).
3. **No tag and no height:** a motorway's main lanes are never crossed at grade. The other road goes over (estimate)
   and gets a deck, unless the motorway is higher. This needs the helper's `road_levels`.
4. **Everything else joins**, and so does a road that ends at the crossing.

The upper road is raised to 5.5 m from surface to surface: 14 ft of headroom (AASHTO Green Book, local roads) and a 1.2 m
deck. The rise eases in along the road, adding 8 % of grade at most (estimate); where one road has several crossings the
highest climb counts at each place, not their sum. It never moves the road below, a junction or the Tile's edge. Where that leaves less than 3.2 m (estimate) the two join on one level, never half and half, and the
log counts it. What stays over and under with less than 13 ft 6 in (4.11 m, the lowest truck height limit of the states,
FHWA) of air below the deck is counted in the same line as "too low for a truck". Not handled: a road that crosses over itself, and a climb
that would have to go on into the next Tile.
Tests: `OSDS.World.Crossings.*`, `lab/check-crossings.mjs`.

## Who owns the ground, and what may stand on it

`OsdsTileDetail::FGroundPlan` is the one place that answers "who owns this point?" (`At`: owner and height, in the order
of `seam-web.json`) and "may something stand here?" (`WhyNot`, `MayStand`). It holds no map of its own: it asks the road
network, the road faces as drawn, the homes' driveways, the mapped car parks, the walls (`FStandingWalls`) and the water.
It works with the web off. It is made once a Tile, after the buildings, and the driveways are laid out before it, so no
lamp or hydrant is put in a drive's mouth. Rules put nothing on paving. What the map puts on a home's drive (a guess of
ours) or in a car park stays there. Each Tile logs one `ground plan:` line: the time taken, what was refused and why, and how many things
stand on paving. Test: `OSDS.World.GroundPlan`. Not moved to it yet: café tables, pumps and condensers (built with the
buildings, before the plan), trees and the street dressing.

## The three rules

1. **One owner per piece of ground.** Where two paved surfaces overlap on one level, the higher
   priority keeps its full footprint and the lower one is clipped back to its edge (never laid on
   top). Priority, highest first: race track, pit lane and apron, roads by class (motorway highest),
   junction fills, walks and shoulders, driveways, parking and plazas, paths. The numbers are in
   `seam-web.json`; road and junction scores add the road network's class rank (1 to 7).
   Surfaces 1.5 m or more apart in height where they meet are two levels (estimate) and are not clipped,
   stitched or meshed together. One rule for every paved pair, whether or not the map tags a bridge. The
   terrain alone still goes by the bridge tag.
2. **Shared edges are stitched.** A clipped piece takes the owner's height along the cut, and eases
   back to its own profile over 2 m (at most an 8 % approach, estimate). Where one surface's vertex
   lies on another's edge (a T-junction), the edge is split there, so no crack opens. The target is
   no step over 2 cm (Codex joins analysis, `paved_joins` in `data/knowledge/transitions.json`).
3. **Ground meets the edge.** The terrain is cut out under every upward-facing paved face and its
   cut edge takes the pavement's edge height exactly; the terrain around eases back to the
   conditioned DEM within two grid cells, with at most a 1:4 fill (estimate). The vertical skirts
   that used to hide the gap are dropped, except at a bridge, at a road's genuinely open end and at a walk's back over
   another road's flush edge or verge. With `EdgeBlend` every edge up to three times as far as the nearest has a say in
   the height, and nothing climbs a curb's end, which has its own upright face. Ground is lifted as a narrow strip only
   with paving across from its nearest edge; a road alone keeps its ditch.
   `FOsdsTileBuild::TerrainHeightAt` reads the cut and graded triangles (`WebGround`), so what
   stands on the ground stands on what is drawn, and the collision is the drawn mesh.

Markings: a road's paint survives only on that road's own surviving faces, at its own lift (0.6 cm,
the start line 0.8 cm). No street marking survives inside a race venue (the track ribbons plus the
track's run-off, and the inside of a closed course). Track paint is kept.

Jagged edges: a carriageway column that zig-zags (alternating turns, a sawtooth) is pulled half way
to the line through its neighbours, at most 25 cm (estimate). The move is keyed by the vertex's
position, so the curb, shoulder and corner fill that share that edge move with it. The ground's paving
channel (parking lots, plazas, paths) is smoothed along its edges, not across them.

## Race tracks on a banked oval

With `Tracks`, `Pave` and `Ground` on, a banked oval is one ground (`FOsdsRoadNetwork::bOneGround`):

- Pit roads, links, aprons, road courses and streets take the oval's own height (`OsdsTracks::SurfaceAt`,
  `ApronAt`) where they lie on its ground, again after the road network's joins. Their shoulders, the graded
  verge past them and the ground between them take it too.
- They are laid at the lap's height, not `yield_under_m` under it, and the web cuts them at the lap's edge. A street
  runs on until both its edges are 1.2 m (estimate) under that edge, so one that comes in at an angle leaves no
  wedge of raw ground either. (Cut by its centre line, a 7 m street 30 degrees off square left 1.3 m.) It ends
  there: the extra half width a ribbon gets at a street corner is not added. `SeamWeb.StreetCut` checks both legs.
- The tracks go into the grid before the streets' regions are made, so a street's mesh is cut at the lap's edge.
- **Past the lap's end.** A lap's ribbon ends square to its line where that line crosses the Tile's edge, so at a slant a
  long wedge of this Tile is the next Tile's lap (about 50 m on Kansas's front stretch). The lap goes on there, and
  beside a Tile that only its edge enters, as faces that cut and are never drawn (`FSpan::bBeyond`): the ground,
  shoulders, links and a road course's lines end at its edge there too. The next Tile's lap follows the map's line,
  which leaves the one this Tile goes on by up to 1.14 m within a wedge (0.15 m on average over the 22 ovals). So the
  ground there is a floor (`FSpan::bFloor`) that reaches 1.5 m past both edges before it rises to the ground beside it:
  8 cm under the oval's surface at the bottom edge, 25 cm at the top, 30 cm in the middle (estimates). Other paving can
  still reach inside the next Tile's lap by that same drift. `SeamWeb.OvalSeam` checks every bundled oval, with a lap on
  its line, one that wanders 1 m off it, and the paved apron on.
- **Paved apron** (`osds.World.OvalApron`, 0 in 4.3: not yet seen in game): 6 m (estimate; no track's own width is in the
  data) inside the lap's bottom edge, in the lap's surface kind and at `ApronAt`'s height. It yields to pit roads and
  streets and wins over shoulders and ground. `SeamWeb.OvalApron` checks it.
- This turns on the venue and yield rules of `osds.World.OvalRules` for the Tile, whatever that switch says.

A flat track and a road course have no bundled surface; they are only clipped, stitched and ranked as above.

## Merges

With the web on, a ribbon's column that comes within its own fade of a road (15 m) eases from its neighbours'
shift into its own. It used to change over in one 0.5 m station: 2.3 cm in 10 cm on a ramp's outer wheel line.

## Narrow medians

Ground between two paved edges runs from edge to edge, at most 5 % (estimate) lower between them. The builder's
caps, which hold the ground under a road, had left low vertices there. They may be what showed as dark dashes in
Chicago's median; that is not proven.

## Switches

| Console variable | Default | What 0 does |
|---|---|---|
| `osds.World.SeamWeb` | 1 | The Tile skips the whole pass, including span collection. |
| `osds.World.SeamWeb.Mesh` | 1 | Carriageways that meet keep their own meshes (then only clipped). |
| `osds.World.SeamWeb.LimitWork` | 150 (million steps; Miami's largest region takes 66, 1 to 5 s of background work on a busy PC) | A region may take as long as it needs. |
| `osds.World.SeamWeb.Audit` | 0 | The counters below are not made. |
| `osds.World.SeamWeb.Pave` | 1 | Paved surfaces are not clipped against each other. |
| `osds.World.SeamWeb.Ground` | 1 | The terrain is not cut or joined; the skirts stay. |
| `osds.World.SeamWeb.GroundNear` | 1 | Some points on the very border of a cut ground cell get the height from before the cut. |
| `osds.World.SeamWeb.VergeJoin` | 1 | The outer edge of a road's verge keeps the height of the ground from before the cut, also right beside a sidewalk or another road's edge: a wall of up to about 25 cm (45 cm at worst) between them, as in 4.3. |
| `osds.World.SeamWeb.EdgeBlend` | 1 | Ground and verges follow the nearest paved edge alone, with a step where the nearest one changes, and an alley's edge climbs to a sidewalk that ends beside it. |
| `osds.World.SeamWeb.Tracks` | 1 (acts with `SeamWeb`, `Pave` and `Ground` on) | Banked ovals are built as without the web, then clipped. |
| `osds.World.OvalApron` | 0 (4.3: not yet seen in game) | Ground starts at an oval's bottom line. |
| `osds.World.SeamWeb.Paint` | 1 | Markings are not clipped. |
| `osds.World.SeamWeb.Fair` | 0 (4.3: not yet seen in game) | Sawtooth edges are not smoothed. |
| `osds.World.SeamWeb.Mask` | 0 (4.3: not yet seen in game) | Parking and plaza areas stay out of the ground's paving channel. |

The pass and its ground part are on by default from 4.3; `Fair` (smoothed road edges) and `Mask` (parking areas) are still off. `OSDS.World.SeamWeb.*` exercises the individual parts.
Tiles read the switches when they are built. Start the game with
`-DPCVars=osds.World.SeamWeb=0` to turn the whole pass off.

An early try with `Ground`, `Fair` and `Mask` all on showed dark ragged gaps in Chicago's median. `Fair` and
`Mask` stay off until they are seen in the game.

## Counters

`osds.World.SeamWeb.Audit 1` logs one line for each Tile built, with the pass on or off
(`SeamWeb audit Tile x_y (web 0): ...`). It is slow; use it to compare, not to play. In code:
`OsdsSeamWeb::Audit(Build)`. Two surfaces less than 1.5 m apart count as one level.

| Counter | What it counts |
|---|---|
| overlap | Area of road faces over each other on one level (m2). |
| holes | Points on a carriageway (every 1 m, five across) with no road face. |
| steps | Jolts over 2 cm on a wheel line (`OsdsRoadCheck::FindSteps`). |
| stray paint | Markings with no pavement within 10 cm of them (m2). |
| regions, failed | Paved regions made into one mesh, and those that could not be. |

The worst place of each is given as latitude, longitude and road names. A region that fails keeps its old
pieces; it is a warning in the log and a line in `FOsdsTileBuild::SeamWebFailures`, with the same place.

## Cost

The pass runs on the tile-build worker, inside `OsdsTileBuilder::Build`, before the render data is
made; the game thread only uploads the result. `FOsdsTileBuild::SeamWebMs` holds its time and the
first 40 Tiles log `SeamWeb Tile x_y: ms (regions, ground, stitch), cuts, faces`. The limit is 10 % of a Tile's
build, never over 15 %. `SeamWebMs` is not the whole cost: the track rules also work in the road network and the
shoulders. With `OSDS_SEAM_WEB=1`, `OSDS.Network.Tracks.AcrossSteps` builds each Tile with the web and without it, compares
the whole build times, and fails when a track's Tiles take over 10 % more or one Tile over 15 % more ("seam web cost";
`OSDS_ALL_TRACKS=1` takes every track). Without `OSDS_SEAM_WEB` it only prints the pass's own share. The limit has not
been measured on real Tiles yet; the web must not ship on by default before it has.

## How it works

1. Builders record what they emit as spans: a half-open index range in one layer with a kind
   (ribbon, junction, side, grade, driveway, paint, skirt), the ribbon and rank, and for strips
   the vertex layout (columns, rows) and which rows are bridge decks.
2. Apply sorts the spans by priority (stable, so equal scores keep builder order) and rebuilds each
   layer's index list. Each upward face of a span is clipped against the faces already accepted
   (a 4 m bin grid, separating-axis overlap test, convex half-plane cuts), new vertices interpolate
   every vertex channel of their own original face, and the result is added to the grid.
   Faces that do not look up (curb faces, fascias, deck undersides) are kept as built.
3. The terrain goes last of the surfaces and is cut against everything; cells farther than two
   cells from any pavement are copied unchanged.
4. Paint is cut to its own ribbon's surviving faces.
5. Every cut, meshed or stitched face keeps the tyre surface type of the face it came from
   (`FOsdsTileBuild::AsphaltSurface`, `ConcreteSurface`).
6. T-junctions are split, the cut terrain is indexed for `TerrainHeightAt`, and unused vertices are
   dropped from each layer.

## Limits

- Parking lots and plazas are drawn by the ground's paving channel, not as meshes, so they own no
  geometry; a road over a lot needs no clip.
- Outside the regions the clip works on the triangles the builders made.
- Tile seams keep the old seam contract: vertices on a Tile edge are not moved.
- The Tile built first gives a road's end on the edge and the later one copies it. Each Tile alone finds the same
  height and width there, from the ground along the edge and the road's own row, so the order does not change them
  (`OSDS.World.SeamOrder`; race tracks and bridges have their own rules). Not solved: the section's direction still comes from the first Tile, so at a bend on the edge the road's edges move a
  little with the order; and a Tile does not see the next one's roads, so a road along the edge or a junction on
  it can still differ. When a Tile is installed, its finished roads are held
  against each finished Tile beside it, whatever order they were built in (`OsdsTileBuilder::CheckBorder`): the ends
  that meet, the ends with no road across, the edges of roads along the border, and the ground of both on it. One `seams with` line a border, a
  warning over 2 cm.

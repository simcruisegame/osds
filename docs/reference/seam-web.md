# The Seam Web

The Seam Web is one pass over a Tile after every builder has made it (OsdsTileBuilder, the detail
builders, the track detail, the street furniture). It makes the layers of the world meet as they do
on a real road: one paved surface under each wheel, no slabs or steps where two pieces join, no
markings where they do not belong, and ground that runs up to the pavement's edge.

Code: `Source/OSDS/Private/World/OsdsSeamWeb.h/.cpp`. Data: `data/knowledge/seam-web.json`.
Tests: `OSDS.World.SeamWeb.*` (`Source/OSDS/Private/World/Tests/OsdsSeamWebTests.cpp`).

## The three rules

1. **One owner per piece of ground.** Where two paved surfaces overlap on one level, the higher
   priority keeps its full footprint and the lower one is clipped back to its edge (never laid on
   top). Priority, highest first: race track, pit lane and apron, roads by class (motorway highest),
   junction fills, walks and shoulders, driveways, parking and plazas, paths. The numbers are in
   `seam-web.json`; road and junction scores add the road network's class rank (1 to 7).
   A bridge deck and the road under it are two levels and are not clipped against each other
   (height apart more than 3 m, the road network's `JoinLevelM`).
2. **Shared edges are stitched.** A clipped piece takes the owner's height along the cut, and eases
   back to its own profile over 2 m (at most an 8 % approach, estimate). Where one surface's vertex
   lies on another's edge (a T-junction), the edge is split there, so no crack opens. The target is
   no step over 2 cm (Codex joins analysis, `paved_joins` in `data/knowledge/transitions.json`).
3. **Ground meets the edge.** The terrain is cut out under every upward-facing paved face and its
   cut edge takes the pavement's edge height exactly; the terrain around eases back to the
   conditioned DEM within two grid cells, with at most a 1:4 fill (estimate). The vertical skirts
   that used to hide the gap are dropped, except at a bridge and at a road's genuinely open end.
   `FOsdsTileBuild::TerrainHeightAt` reads the cut and graded triangles (`WebGround`), so what
   stands on the ground stands on what is drawn, and the collision is the drawn mesh.

Markings: a road's paint survives only on that road's own surviving faces, at its own lift (0.6 cm,
the start line 0.8 cm). No street marking survives inside a race venue (the track ribbons plus the
track's run-off, and the inside of a closed course). Track paint is kept.

Jagged edges: a carriageway column that zig-zags (alternating turns, a sawtooth) is pulled half way
to the line through its neighbours, at most 25 cm (estimate). The move is keyed by the vertex's
position, so the curb, shoulder and corner fill that share that edge move with it. The ground's paving
channel (parking lots, plazas, paths) is smoothed along its edges, not across them.

## Switches

| Console variable | Default | What 0 does |
|---|---|---|
| `osds.World.SeamWeb` | 0 | The Tile skips the whole pass, including span collection. |
| `osds.World.SeamWeb.Pave` | 1 | Paved surfaces are not clipped against each other. |
| `osds.World.SeamWeb.Ground` | 0 (4.3: not yet seen in game) | The terrain is not cut or joined; the skirts stay. |
| `osds.World.SeamWeb.Paint` | 1 | Markings are not clipped. |
| `osds.World.SeamWeb.Fair` | 0 (4.3: not yet seen in game) | Sawtooth edges are not smoothed. |
| `osds.World.SeamWeb.Mask` | 0 (4.3: not yet seen in game) | Parking and plaza areas stay out of the ground's paving channel. |

The full pass is off by default in 4.3. `OSDS.World.SeamWeb.*` exercises the individual parts.
Tiles read the switches when they are built. Use `-DPCVars=osds.World.SeamWeb=1` to try the pavement
and marking joins.

## Cost

The pass runs on the tile-build worker, inside `OsdsTileBuilder::Build`, before the render data is
made; the game thread only uploads the result. `FOsdsTileBuild::SeamWebMs` holds its time and the
first 40 Tiles log `SeamWeb Tile x_y: ms, cuts, faces`.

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
5. T-junctions are split, the cut terrain is indexed for `TerrainHeightAt`, and unused vertices are
   dropped from each layer.

## Limits

- Parking lots and plazas are drawn by the ground's paving channel, not as meshes, so they own no
  geometry; a road over a lot needs no clip.
- The clip works on the triangles the builders made; it does not re-mesh a junction as one patch
  (the joins analysis' later steps: a shared junction patch and a constrained height solve).
- Tile seams keep the old seam contract: vertices on a Tile edge are not moved.

# World Sense: one layer says what a thing is, what it belongs to and what may never be

Decision, 2026-12-22 (work for 4.4). The owner asked for a game that understands how things in the real world relate, so that it knows where to put them: a class for every object, a fence in a backyard, walls that suit the building and the region, small surprises, and a very small local decision model if it helps.

## What we decided

One layer, World Sense, answers these questions while a tile is built, on the worker thread. The order of truth never changes:

1. a mapped or measured fact;
2. a law (a hard no that no score can beat);
3. a share for this place, with a source or the word "estimate";
4. a tiny net, only where it beat today's rule on places it never saw;
5. a draw seeded by the place, so a place looks the same on every visit.

Rules, not a net, decide where things go. The saved map data has almost no labels for home fences, sheds or home wall material, and a missing tag is not a "no": a net trained on it would learn that US homes have no fences.

## Class tree

`data/knowledge/sense/classes.json`. One parent each; a child takes over what it does not state. Roots: ground, structure, surface, line (fence, wall, hedge, guard rail), plant, furniture, equipment, waste, vehicle, sign, natural, mark. A class says what it may stand on, which part of a lot it belongs in and its real size. Words of the map, the building inventory and the asset map (`kind`) point at a class, so the asset files do not change. A `kind` nobody has classed is a warning, and works as before.

What the tree does in 4.4: each thing and scene piece World Sense stands is looked up, and refused on ground or in a part of the lot its class does not allow (counted in the tile's log line); a fence's class says how it is built. The words for street objects, trees, signs and vehicles are data only for now: no code asks them before a lamp or a tree is stood.

## Laws

`laws.json` holds the numbers, C++ holds the tests: it stands on ground its class allows; it cuts into nothing; it stays off roads, drives, doors and water; it steps with a slope or is left out; its real size fits its class; a mapped thing is never moved or doubled by a guess; no lap siding on a tall building unless mapped. When a law refuses every spot, the thing is left out, never forced in. `FGroundPlan::MayStand` stays the judge of who owns the ground.

Laws that run in 4.4: ground and lot zone by class (yard things and scenes only); clear of buildings, roads, drives, doors, water, car parks and what stands; clear of every mapped fence, wall and hedge, and a lot ends at one that runs its way; a fence steps with a slope or stops; one guessed shed at most, none where a small building stands in the yard already, never two side by side; no fence down a gap too narrow to walk (a gate closes it); no guessed lap siding above 23 m. A mapped fence is drawn where the map has it, whatever World Sense stood near it.

## Relations

`relations.json`: thing, part of the lot, a relation word from a fixed list, the share that decides it, and what it needs. The maps hold no lot lines, so a lot is worked out: the front from the street, the sides half way to the neighbour, the back half way to the building behind or short of a road. **A lot is a guess.** It is never shown as a property line. If an edge runs off the tile, the home gets no fence. A line two homes share is drawn once. A small water outline in a yard is a pool: it raises the odds of a fence and does not end the lot. Small scenes (a cookout, a dog's corner) come from a lottery over 64 m squares, so they never bunch up.

Shares go by state (`OsdsWallMix::AreaAt`, a quarter-degree map; California in four parts, far west Texas by itself). One place fact answers each ask: the state, else the surest region. They are never multiplied. Every share about a yard is still an estimate.

In 4.4 this is a layer for home lots only. A gas station, a farm, a shop and a home more than 45 m from its street get nothing from it.

Walls keep their sourced tables (`OsdsWallMix`: EIA RECS 2020 for homes, CBECS 2018 for other buildings). We do not make a second table.

## The model

Two small nets of a few hundred numbers each, in plain C++ with no new library:

| Net | Asked only when | Must beat |
|---|---|---|
| use: home, outbuilding, other | no source gives a use, and it is not in town | today's house rule |
| roof: flat or pitched, on homes | no roof shape is mapped | today's fixed chance (0.85 unless the place graph says otherwise) |

A net ships only if it passes the gate in `lab/sense/README.md`, on whole metro areas and whole regions kept out of training. The gate was fixed before training. A net that fails is left out, and its score is still written down. First untuned scores looked good for both, but they were measured against "always the commonest", not against our own rules.

Not learned: wall material (no better than the commonest answer), fences, sheds and yard things (no labels). Storeys wait: the building inventory already gives most of them, and a wrong guess changes a known skyline. A language model is ruled out: too large and too slow for a tile, and hard to repeat exactly.

The weights learned from OpenStreetMap tags. Whether weights fall under the ODbL is not settled, so we list `data/knowledge/sense/net/` and the pack under the ODbL with credit. Training rows are not shipped.

## Seams

- `Knowledge/OsdsSenseCore.h`: standard C++ only. Lots, laws, shares, draws, nets. It compiles without Unreal, so it can be tested on thousands of lots in seconds.
- `Knowledge/OsdsSense`: loads the pack, turns tile data into core types.
- `World/OsdsLots`: draws the fences and stands the things.
- People edit the JSON. `lab/sense/pack.py` checks it and writes `sense.pack.txt`, the one file the game and the test program read.

## Switch

`osds.World.Sense`, a bit mask: 1 lots and fences, 2 back and side things, 4 the wall law, 8 the nets. 0 gives the old tile. It stays 0 in the code until (test drives turn it on with `-DPCVars=osds.World.Sense=7`) the join step has seen, in the running game: no law broken, 30 fps or more at 1080p, and pictures that look better than before. If not, the release ships with 0.

## Costs

No code of ours runs in the frame, but fences are not free there. They are drawn with the Props layer, copied when the tile installs, and cooked for collision. So a straight run is one piece up to 24 m long, not 2.4 m panels: a block wall is 6 triangles a piece, a board fence 6 and 2 a post, chain-link 10 and 4 a post, pickets most (4 each). The cap is 30,000 triangles a tile (`fence_tris_per_tile`); over it, whole blocks far from their streets lose their fences, never homes here and there. Counted without the game: 40 real tiles have 5,400 triangles each on average, 18,600 on the fullest; a tile of 480 small lots reaches the cap. The tile's log line prints pieces, panels, triangles and vertices. **Milliseconds are not measured yet**: "tile install: mesh section", "tile install: collision cook" and the frame time, on a suburb, with 0 and 7. Asking the ground plan is the slow part (about 0.05 to 0.08 ms a question in old logs), so cheap tests come first and questions have a cap. Limits are counts, never clock time, so a slow PC builds the same place.

## Later

One answer for climate and one for "downtown" in place of about ten and seven; the inventory's year, construction and mapped roof in the place graph; height settled before form; one house test in place of six; the roadside with `pairs`, after the asset work is merged; detached garages; hedges; a gas station, a farm and a shop as further kinds of lot; a yard round a home far from its street; the class of every object asked before it is stood; counts from photos in place of the estimates; lots across tile edges; storeys; reading fences and pools from the aerial photo.

This extends ADR 0009 and 0010 and replaces no decision.

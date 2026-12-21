# The Brush: a few marks, each at its cause, from one table

Decision, 2026-12-20 (4.3). Wear and weather that a surface's own shader cannot know (a pothole in a wheel path, leaves at a kerb, a streak under one sill, scree at the foot of a cliff) is painted by one engine, the Brush (`World/OsdsBrush`), from one table, `data/knowledge/brush.json`.

What this binds:

- **One table.** A mark exists only as a row: the surface it lies on, its density (per 1000 m2, per 100 m, or per end), size, strength, colour, the odds that raise or lower it (road age, cracks and traffic from Road Memory, climate, slope, a tree, a junction ahead) and where it may never be. Every number names its source or says "(estimate)". No words, signs or logos.
- **Sparse and the same every visit.** A tile throws one die per cell of a world-wide 128-per-tile lattice; a slow cluster field (0 over long stretches) multiplies every density, and each family has a cap per tile. The dice are a hash of the place, never of time. No mark crosses a Seam.
- **At its cause.** A mark is placed by its rule's `at` (wheel path, lane edge, kerb, sill end, window corner, wall foot, cliff face or foot), not at the die's point.
- **Drawn as a cut-out, not geometry (ADR 0006).** A mark is the surface's own triangles clipped to its box, lifted a few millimetres, drawn with a mesh decal material into the decal buffer: it takes the surface's light, cannot float or overhang, and a pixel without a mark costs nothing. Loose things (stones, outcrops, scraps, twigs) are instances of our own small meshes, with no collision, never on a carriageway.
- **The old layers step aside.** Where the Brush painted a tile, the asphalt shader's CARLA crack and seal stamps, its tar snakes and its public-road skid cells are off and the painted road wear is halved; the building shader's per-window sill streaks are off. With `osds.Brush 0` they come back (the stamps at about half their old size and strength).
- **Feel.** Potholes are the only marks the tyres feel: a smooth bowl no deeper than a tyre can sink into it and at most 38 mm (`osds.Brush.Bumps`), never on a race track. Nothing else changes the ground.

This extends ADR 0006 and ADR 0008; it replaces no decision.

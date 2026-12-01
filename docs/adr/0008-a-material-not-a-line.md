# Every surface is a material, never a line

Owner decision, 2026-11-30: "it's a material, not a line." Concrete, a building's side, a road, grass and soil are physical materials with thickness, worn and rounded edges, and a history (age, weather, use). OSDS never draws a surface as a flat colour with a perfect straight border or a square 90-degree edge.

What this binds:

- **Material knowledge.** Every visible surface resolves to an entry in one Material knowledge base: how light interacts with it (linear base colour, specular F0 or IOR, roughness, translucency, retroreflection where it applies), how it changes (wet, aged, dusty, seasonal), and where its patina goes (edges chip, crevices collect dirt, rain streaks under overhangs, sun fades exposed faces, traffic polishes wheel paths). Every number names its source or says "(estimate)" (research: `docs/research/materials/`).
- **Transitions, not seams.** Where two materials meet (road and ground, wall and ground, kerb and gutter, asphalt and gravel) there is a Transition with a width, a shape and spill (dirt, gravel, grass over the edge), chosen by setting: city kerb and gutter, suburban edge, rural shoulder and ditch, highway shoulder, gravel road, driveway. The ground's shape and the material blend come from the same rule so they always agree.
- **Edges.** Outlines the driver sees (building corners, roof lines, kerbs, road edges) get a small rounded or chipped profile and an irregular break; everything finer is shading (ADR 0006).
- **A check.** The realism lint fails a tile that has a zero-width transition, a perfectly straight unbroken material edge longer than a few metres, or a pristine material where the data does not say it is new.

This extends ADR 0006 (detail in shading); it does not replace it.

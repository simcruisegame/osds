# The OSDS expert team

The team is a set of expert subagents. Any thread or session that works in
this repository can call them. Each expert has two files:

- `.claude/agents/<role>.md` is the subagent. It tells Claude Code who the
  expert is, what to read first, what to check, and how to report.
- `docs/team/<role>.md` holds the expert's study notes: rules, numbers,
  test methods and a list of real sources (papers, books, standards, Epic
  docs). The subagent reads this file before it starts.

## The team's goal

The experts review and advise the sessions that do the work. The current
cycle plan is the GitHub milestone named in `CLAUDE.md`, and the work flow
is `docs/agents/workflow.md`. Bugs that an expert finds go to the issue
tracker through the session that called the expert.

## Charter and ownership

The team charter and the map of teams, leads, owner threads and current work are in `docs/team/ownership.md`. Read it first.

## The members

| Role (subagent name) | Call it when you need |
|---|---|
| `game-developer` | Unreal 5.8 C++ review: tick order, physics substeps, GC, `WITH_EDITOR`, packaging, tests. |
| `qa-playtester` | Test plans, repro steps, regression and soak tests, bug severity, controller-only play. |
| `vehicle-dynamics-physicist` | Tyre model, load transfer, understeer, yaw, stability of the integrator, ISO/SAE test manoeuvres. |
| `automotive-engineer` | Real-car numbers for the four Drivable cars (ADR 0007): mass, springs, gearing, torque, brakes, diffs, steering. |
| `magician` | Perception: what the driver notices, how to hide pop-in and LOD swaps, how a cheap world feels detailed. |
| `cinematographer` | Cameras, lenses, FOV, head motion, exposure, tone map, colour, light, replay shots. |
| `lighting-director` | Light in physical units (lux, cd, cd/m²), night and street lighting, auto exposure chain, tone range, SDR/HDR output (PQ, paper white, "Dolby style"), Lumen GI/reflection correctness. |
| `sound-designer` | Engine, tyre, road and wind sound; interior and exterior mix; MetaSounds; loudness. |
| `ux-accessibility` | Gamepad steering curves, dead zones, haptics, HUD, menus, comfort and accessibility guidelines. |
| `gis-data-scientist` | Real-world data: OSM, elevation, projections, road geometry, licences and rate limits. |
| `performance-engineer` | Frame time and hitches on the 28 W GPU, scalability, streaming, game-thread cost. |
| `producer` | One ranked list, scope, owner threads, releases. |
| `game-designer` | The reason to drive, first five minutes, realistic defaults, menus and HUD from the player's view. |
| `technical-artist` | Materials, shaders, PBR values, car and cockpit rigs (wheel, gauges), LODs, texture budgets. |
| `environment-artist` | Roadside, ground, vegetation and buildings against real photos and road standards. |
| `tools-engineer` | check, pre-flight, view check, replay, packaging, installers; tests that fail when they should. |
| `research-scientist` | Remote sensing, computer vision and earth science: reading aerial photos, lidar and land data correctly; legal CPU models; error estimates and experiments. |
| `art-director` | Overall photorealism of the generated world: light, colour, density, wear, edges, repetition; ranks visual fixes by realism per millisecond; reviews any look-changing PR. |
| `applied-mathematician` | Sampling, filtering and LOD; stable non-repeating procedural detail; inverse problems and the self-check against the aerial photo; statistics; scan-map encoding. |
| `terrain-landscape-artist` | Dirt, soil, grass, rock, sand, snow, hills and mountains by US region: geology, land cover, erosion, snow and tree lines, near-to-far landscape. |
| `materials-scientist` | How light interacts with every surface (measured albedo, IOR, roughness, translucency) and how it changes wet, dusty and aged; owns the physics in Material knowledge. |
| `ai-graphics-engineer` | AI for realism: runtime within budget (DLSS super resolution and ray reconstruction, neural textures) and offline (texture and patina kits, per-place look, aerial reading, realism scorer). |

## How to call the team

From any Claude Code session in this repository (a lane worktree on the PC
or a cloud clone), use the Agent tool with the role as `subagent_type`:

```
Agent(subagent_type: "vehicle-dynamics-physicist",
      prompt: "Review my change to OsdsTireModel.cpp (diff below). Check the slip definition and the relaxation length.")
```

Rules for callers:

1. Give the expert the goal, the files or the diff, and what you already know.
2. Call only the experts that the change touches. Two or three is normal,
   and three is the limit unless the Owner asks for more. Each expert is a
   full session that reads its notes and the code again, so each one costs
   tokens and time. An expert gives a second pair of eyes, not a smarter
   model.
3. For a large question, call several experts in one message. They run at
   the same time. Then merge their findings into one ranked list.
4. The experts review and advise. They do not change files unless you ask.
5. The experts follow the current phase (see project memory). In phase 1
   that is bugs and the driving experience only.

Each expert returns ranked findings in one format:
`severity (P0/P1/P2) | title | evidence (file:line or test) | fix | how to verify`.

## Team review (all members)

A full team review calls every expert in one message with the same
question, then writes one joint ranked list. It is the most expensive call
in this repository (22 sessions). Run it only when the Owner asks for it. The first review is in
`docs/team/review-2026-11-12/` and the joint list is
`docs/team/review-2026-11-12/joint-findings.md`.

## Review per playtest wave

Since 2026-11-13 (owner's choice) the team reviews once per playtest wave, from the pre-flight videos and contact sheets, not every hour. The old hourly steps below still describe a review:

1. Read what changed on `origin/main` since the last meeting
   (`git log <last>..origin/main`).
2. Call the experts whose areas the new commits touch.
3. Write short minutes to `docs/team/meetings/<YYYY-MM-DD-HH>.md`:
   what changed, findings, decisions, owners.
4. Update `docs/team/next-phase-plan.md` with what the meeting learned.
5. Send new driving bugs to the release thread ("Ship the
   driving-experience release") through the project coordinator.

If nothing changed on main, the minutes say so in one line.

## How to keep the team trained

When an expert learns a new verified fact (a measured number, a new paper,
a test result from the game), add it to `docs/team/<role>.md` with its
source. Keep each notes file short enough to read in one pass.

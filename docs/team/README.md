# The OSDS expert team

The team is a set of subagents: 29 expert reviewers and 8 builders (see
"Builders" below). Any thread or session that works in this repository can
call them. Each expert has two files:

- `.claude/agents/<role>.md` is the subagent. It tells Claude Code who the
  expert is, what to read first, what to check, and how to report.
- `docs/team/<role>.md` holds the expert's study notes: rules, numbers,
  test methods and a list of real sources (papers, books, standards, Epic
  docs). The subagent reads this file before it starts.

## The team's goal

The owner's goal changes by release phase. In the 4.0 cycle (set 2026-12-05) the goal is to build 4.0 in loops: research, team meeting, implement, test, play, think, repeat. Tracks come first (lap times, ghost, AI cars, turn helpers), then car state, world and graphics. The team feeds the next ranked items to the PC thread after each loop. The plan is in the 4.0 plan document (see project memory) and in `docs/team/cycles/`. Main changes only when the owner approves a hash.

Reviews of the current game are input to the plan. Current driving bugs that the team finds go to the release thread through the coordinator.

**Meeting rules (read first):** `docs/team/meeting-rules.md`. Every expert reads the code before it speaks and cites file and line. Licences must be free, open and commercial-use OK.

The experts review and advise the sessions that do the work. The work flow is `docs/agents/workflow.md`. Bugs that an expert finds go to the issue tracker through the session that called the expert.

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
| `pro-gamer` | Common-sense issues players hate (menus, restart, camera, loading); easiest Xbox pad scheme for driving and shifting. |
| `track-designer` | Track accuracy against the real circuit, track features, turn helpers (arrows, braking boards, racing line). |
| `racing-ai-engineer` | AI opponents, racing line, difficulty levels, the ghost car. |
| `race-engineer` | Tyre and brake temperature and pressure, wear, setup, telemetry, per-car mechanics. |
| `licence-auditor` | Licence check for every asset, model, data set and tool; CREDITS.md. |
| `sim-racer` | What league sim racers expect: force feedback, tyre model, telemetry, setups, wheel and pedal support, replays, leagues, fair AI, mods. |
| `drift-tuner` | What car enthusiasts expect: customisation, tuning screens, dyno, drift scoring, sound, photo mode, real cars. |

## Builders (added 2026-12-14 for 4.0)

The experts above review and advise. The builders below change code in the caller's ticket Worktree, under the rules in each file (done test first, checks in the background, never merge to main). They come from the gaps the 2026-12-14 team review found: nobody owned the merge queue and CI, the hitches, the road seams, the renderer, the aerial imagery, the game loop, clean car models or player-journey tests.

| Builder (subagent name) | Owns in 4.0 | Main reviewers |
|---|---|---|
| `integration-lead` | One merge queue, integration branches, the local merge gate on this PC (GitHub does merges only), full tier and Preflight before a merge, the merge note for the Owner's hash (W0, W7) | `tools-engineer`, `producer` |
| `systems-programmer` | Hitches: parked cars, trees, tile install budget, pools, GC, trace scopes, packaged Test builds (W1) | `game-developer`, `performance-engineer` |
| `world-engineer` | One road profile across tiles, diagonal seams, ground never over road, roadside rules (W2, W5) | `gis-data-scientist`, `environment-artist`, `magician` |
| `rendering-engineer` | Albedo, Lumen dark spots, materials from code vs saved, TSR/DLSS, RVT and MegaLights tests (W5) | `art-director`, `lighting-director`, `technical-artist` |
| `imagery-engineer` | Aerial photo sources (NAIP COG, state orthophotos, USGS fallback), colour match, sun-shadow removal (W5) | `research-scientist`, `gis-data-scientist`, `licence-auditor` |
| `gameplay-programmer` | Start screen, medals, road trips, logbook, drive file and ghost, race states (W3) | `game-designer`, `pro-gamer`, `racing-ai-engineer` |
| `vehicle-artist` | Clean car bodies with proof, no badges, cockpits, the CarAsset check (W0, W4) | `licence-auditor`, `automotive-engineer`, `technical-artist` |
| `test-automation-engineer` | Journey tests, Gauntlet, the new benches, flaky-test quarantine, checks that fail (W0 and every wave) | `qa-playtester`, `tools-engineer` |

**Two lanes.** The PC runs at most two work sessions. The engine and world lane runs W0, W1, W2 and W5. The game and cars lane runs W3, W4 and W6. Each lane has one wave open at a time. See `docs/team/cycles/v4.0-r2.md`.

**A builder does not grade its own work.** The reviewers in the right column judge the result: `/code-review` for code, and the `art-director` on fresh frames for the look.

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
5. The experts follow the current wave in `docs/team/cycles/v4.0-r2.md`.

Each expert returns ranked findings in one format:
`severity (P0/P1/P2) | title | evidence (file:line or test) | fix | how to verify`.

## Team review (all members)

A full team review calls every expert the question touches (up to all 29) in one message with the same
question, then writes one joint ranked list. It is the most expensive call
in this repository. Run it only when the Owner asks for it. The first review is in
`docs/team/review-2026-11-12/` and the joint list is
`docs/team/review-2026-11-12/joint-findings.md`.

## Meeting at the end of every loop

Since 2026-12-05 the team meets at the end of every build loop (not every hour, not every playtest wave):

1. Read what changed since the last meeting (`git log <last>..origin/main` and the open PR heads).
2. Call the experts whose areas the change touches. Each one follows `docs/team/meeting-rules.md`.
3. Add one game-design research item per loop (driving and track-day games, progression, feel, onboarding) from `game-designer` and `pro-gamer`.
4. Merge the findings into one ranked list with a done-when test for each item.
5. Write short minutes to `docs/team/meetings/<YYYY-MM-DD>-<topic>.md`.
6. Send the next 2-3 items to the PC thread through the project coordinator.

If nothing changed, the minutes say so in one line.

## How to keep the team trained

When an expert learns a new verified fact (a measured number, a new paper,
a test result from the game), add it to `docs/team/<role>.md` with its
source. Keep each notes file short enough to read in one pass.

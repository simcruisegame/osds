# The Hive: one shared knowledge layer

Every system (world builder, graphics and materials, car physics, sound, gameplay, QA) reads the same
knowledge and writes back what it measures. The Hive is not a new engine: it is the place graph hub
(`OsdsPlaceHub`), the tile scan file (`.scan`, docs/research/scan-engine.md) and the knowledge tables,
given one set of ids and opened to every system. Design page and ranked plan: hive mind design
(2026-12-12).

| Part | What it holds | Where |
|---|---|---|
| Vocabulary | one id per surface and how every table and enum names it | `data/knowledge/vocab.json` |
| Knowledge rules | what is true in general: light, grip, sound, patina, place rules, Transitions, cars | `data/knowledge/*.json`, `data/cars/` |
| Tile knowledge | what is true on one Tile: facts, the tile recipe, buildings, objects, road profile | `.scan` in the World cache (ADR 0005) |
| Live facts | what is true now: rain, night, wind, wetness | `OsdsPlaceHub::SetLive` |

## Rules

- **One id per surface.** The Material knowledge id (`surface:*`) is the id. The tyre kind
  (`EOsdsSurfaceKind`), the scan class (`OsdsScan::EClass`), the tile layer (`EOsdsTileLayer`), the
  building shader kind and the id-view name are views of it, listed per surface in `vocab.json`.
- **One writer per channel.** Every per-cell or per-vertex channel (vertex colours per layer, ground
  mask and ground recipe texels, scan chunks) is in `channels.json` with its writer, its readers and
  its owner area. Add a channel there before its code.
- **Gaps are written down.** A code value with no surface (a scan class with no material, a tyre kind
  nothing writes) is listed under `gaps` with the reason, so the list is also the to-do list.
- **Confidence ladder.** Facts carry a confidence: measured here 1.0, mapped attribute 0.9, neighbour
  spread 0.7, local eye 0.5-0.8, regional rule 0.4-0.6, AI imagination 0.3-0.5. AI fills gaps and
  never overrides data.
- **No public server at run time.** Knowledge comes from rule files, data packs, the World cache,
  local eyes and the player's own drives (local only; nothing leaves the PC).

## Check it

    python lab/surface-graph/check-vocab.py         # no network; scripts/check.ps1 runs it
    python lab/surface-graph/test_check_vocab.py    # the checker's own tests

It fails on a material the vocabulary does not have (or the other way round), a mapping to a value
the code does not have, a code list that no longer matches its C++ enum, an unexplained or stale gap,
a `surface:*` id in a rule file that is not a surface or a listed state word, and a channel that two
entries claim. It prints, without failing, where the tyre's grip today and Material knowledge's grip
disagree: Hive step 2 makes the tyre, road noise and rumble read Material knowledge by surface id.

## Add a surface or a channel

A new material: add it to `materials.json` and to `vocab.json` `surfaces` with its tyre kind, scan
classes, layer and id-view name (or a `note` for a gap). A new enum value in code: add it to the code
list in `vocab.json`, then map it or list it as a gap. A new channel: add an entry to `channels.json`
first; if another entry has its carrier, agree with that owner before you write code.

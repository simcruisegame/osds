# PR 217 vs main: frame time on Ocean Drive and the Tail of the Dragon (2026-12-06)

Question: does PR 217 (light, sky, grade, wild grass, baked-detail loader; head bdd4d495) make
the pre-flight frame time worse than main?

Answer: no difference that is bigger than the run-to-run spread. Both builds fail the 50 ms p95
limit on Ocean Drive in every run. The slow frames are a main issue, not a PR 217 issue.

## Set-up

- PR 217 head bdd4d495 (`C:\osds-wt\look-lane`) against its merge-base on main, bb4b9fa7
  (`C:\osds-wt\perf-main`, a separate worktree with its own build). Both built with
  `scripts\check.ps1 -Tier fast` (Development editor, the same engine).
- `scripts\preflight.ps1 -ShowWindow -Roads ... -Cars nb2001_lowered`: Ultra, 1920x1080, visible
  window, video with sound, fixed midday sun. PC on AC power. GPU: RTX 2070 Super Max-Q.
- Rounds alternate PR 217 and main, so drift (heat, background load) hits both.
- GPU power in each drive window was 82 to 88 W, SM clock 1486 to 1572 MHz, for both builds
  (nvidia-smi at 1 s). The GPU ran at full load in every drive.

## Numbers (frame p95 ms / hitches over 100 ms / tile pop-ins)

Set 1, traffic ON (the `-DPCVars=osds.Traffic.Cars=0` argument did not reach the game: PowerShell
split it at the dot when passed through `powershell -File`; both builds had the same traffic):

| Road | Build | Run 1 | Run 2 | Run 3 | Mean p95 | Range |
|---|---|---|---|---|---|---|
| Ocean Drive | PR 217 | 59.4 / 0 / 0 | 53.4 / 0 / 0 | 51.2 / 0 / 0 | 54.7 | 51.2 to 59.4 |
| Ocean Drive | main | 58.4 / 0 / 0 | 53.7 / 0 / 0 | 59.2 / 0 / 0 | 57.1 | 53.7 to 59.2 |
| Dragon | PR 217 | 58.6 / 1 / 0 | 88.0 / 5 / 0 | 48.1 / 1 / 0 | 64.9 | 48.1 to 88.0 |
| Dragon | main | 49.9 / 5 / 0 | 48.1 / 3 / 0 | 48.5 / 3 / 0 | 48.8 | 48.1 to 49.9 |

Set 2, Dragon only, traffic OFF (argument passed in-process with `-ExtraArgs`; the log shows
`osds.Traffic.Cars:0`):

| Road | Build | Run 1 | Run 2 | Run 3 | Mean p95 | Range |
|---|---|---|---|---|---|---|
| Dragon | PR 217 | 47.5 / 1 / 0 | 57.5 / 2 / 0 | 47.9 / 1 / 0 | 51.0 | 47.5 to 57.5 |
| Dragon | main | 60.1 / 2 / 0 | 48.4 / 1 / 0 | 48.6 / 1 / 0 | 52.4 | 48.4 to 60.1 |

Frames over 50 ms in the Dragon runs: PR 217 434, 359, 28 (set 1) and 18, 178, 28 (set 2);
main 79, 26, 45 (set 1) and 357, 37, 36 (set 2).

## Reading

- Ocean Drive: PR 217 is 2.4 ms faster on the mean, inside the spread. No difference.
- Dragon: the runs are bimodal on both builds: most runs sit at 47.5 to 50 ms, and some runs
  are slow (57 to 88 ms) for the whole drive. In set 2, each build had one slow run. Over all
  six Dragon runs PR 217 had 3 slow runs and main had 1. With n = 6 that does not show a PR
  cost, but it cannot rule out a small one. If a PR change is in it, the suspect is the wild
  grass by climate and season (`OsdsClimate`, `OsdsWorldResources`): it is the only PR change that
  is specific to a grassy, wooded road. The light and haze change applies on Ocean Drive too,
  where there is no difference.
- Tile pop-ins: 0 in all 18 drives. No car left the road.

## The failure on main (not profiled)

Ocean Drive fails the 50 ms p95 limit on main in all three runs (53.7 to 59.2 ms), with the GPU at
full load (about 86 W). I did not run stat gpu or Unreal Insights for this note: the plan was
changed to "measure and report only". Next step for whoever takes the frame-time work: one
Insights capture of Ocean Drive on main to find the top GPU pass. PR 216 (frame-time fix) may
already address it.

## Files

- Reports: `C:\osds-wt\look-lane\Saved\Review\20261206-07*-preflight` (PR 217) and
  `C:\osds-wt\perf-main\Saved\Review\20261206-07*-preflight` (main), all review.md files filled.
- Raw logs, nvidia-smi and frame montages: `C:\aiwork\look-lane\perf-ab\`.

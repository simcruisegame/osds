# The team loop (started 2026-12-15)

The Owner asked for a loop: research, play, meet, innovate, code, repeat. It runs on the local branch `night/4.0`. GitHub does merges only, so nothing is pushed and no PR is opened until the Owner has tested.

## One cycle

1. **Research.** Read the faults from the last drive, the plan (`cycles/v4.0-r2.md`) and the graphics plan (`graphics-plan-4.0.md`).
2. **Play.** The robot drives with the window shown: Hero roads and Random US places. Look at the frames. Write down faults with the frame, place and time.
3. **Meet.** Rank the faults and the plan items by what the player gains. Pick at most two tickets, one per lane.
4. **Innovate.** Each ticket may try one new idea. It needs a done-when test, and it is dropped if the test does not show a gain.
5. **Code.** One builder per ticket, in its own Worktree and branch, test first.
6. **Check.** A different reviewer reads the diff. The fast tier must pass before the merge into `night/4.0`, then the full tier and a drive on the merged branch.
7. **Repeat.** Update the board below.

## Rules

- At most two builders at once. One GPU job at a time.
- A change that fails its test twice is dropped and written down, not forced in.
- Unfinished work stays on its ticket branch. `night/4.0` must always build and pass.
- No deletions outside the branch. No push, no PR, no merge to main.

## Board

| # | Ticket | Lane | State |
|---|---|---|---|
| N0 | Merge the finished lanes into one base, build, full tests | integration | in progress |
| N1 | Remove the ripped car models (#211) from the branch | game and cars | coded, waiting for tests |
| N2 | Bring in the world-audit branch (houses, banks, street lights) | engine and world | merged on its branch, waiting for tests |
| N3 | Start screen, pad only | game and cars | queued |
| N4 | Medals and logbook | game and cars | queued |
| N5 | Road trip, A to B | game and cars | queued |
| N6 | No road steps at tile seams; ground never over the road | engine and world | queued |
| N7 | Exposure: judge on frames first. The windscreen meter mask and the lower band top are already in the base | engine and world | after the first drive |
| N8 | Parked cars cheap (hitches) | engine and world | queued |
| N9 | Paint and signs shine back at headlights | engine and world | queued |
| N10 | Photo-driven road wear map | engine and world | queued |

## Log

- **2026-12-15, cycle 1.** Merged seven lanes. The first build failed: the grass lane's last commit had emptied `OsdsGrassField.h`, and the merged road shader passed the compiler's string limit. Both fixed. Spec for N3 to N5 written: [specs/n3-reason-to-drive.md](specs/n3-reason-to-drive.md).
- **Lesson.** A full build takes about 20 minutes and only one runs at a time. So reuse a ticket's built Worktree for the next ticket in the same lane.

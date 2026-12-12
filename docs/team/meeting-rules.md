# Team meeting rules (4.0)

Set on 2026-12-05 from the owner's words: every expert reads the repo and understands it before it proposes anything, and the team meets at the end of every loop. Every role file in `.claude/agents/` points here.

## When the team meets

- At the end of every build loop (research, meet, implement, test, play, think). The loop thread calls the experts whose areas the loop touched. Two to five experts is normal. A new-direction question (for example "how do we make the roads look real") can call six or more.
- The caller writes short minutes to `docs/team/meetings/<YYYY-MM-DD>-<topic>.md`: what changed, findings, decisions, the next ranked items with file and line. The old hourly meetings and the "ten experts" review are retired.
- After the meeting the caller sends the next two or three ranked items to the owner thread that builds them.

## Rules for every expert in every meeting

1. **Read the code first.** Read the files your area touches on current `main` (and on the open pull request if the caller names one) before you propose anything. Say which files you read and which you did not. A proposal without a `file:line` is not a proposal.
2. **Say what you did not do.** If you did not launch the game or see a frame, say so. If you did not read a source page, write "not verified".
3. **Numbers need a source.** Every realism number names its source (URL, standard, paper, manual) or is marked "(estimate)". Every cost is in ms on the owner's RTX 2070 Super Max-Q, marked "(estimate)" unless measured. State the power state (28 W or about 90 W).
4. **Licences.** Everything we ship must be free, open source and allowed for commercial use (owner rule, 2026-12-05). Allowed: CC0, CC BY 4.0 (with credit), MIT, BSD, Apache-2.0, OFL, public domain. Not allowed: NC, ND, SA (unless the caller decides), Standard or custom licences, Epic-only content (Fab, Megascans), GlobalBuildingAtlas, RoofNet, BMAT, brand logos. Read the licence page. If you cannot read it, write "licence not verified". See ADR 0009 for AI weights.
5. **Done-when test.** Every proposed change has a pass number or a frame check against a real photo, and a "launch and look" step.
6. **Plain words.** Write in ASD-STE100 Simplified Technical English: short sentences, one idea each, simple words. Follow the word limit the caller gives.
7. **Report format.** `severity (P0/P1/P2) | title | evidence (file:line) | fix | cost (ms, estimate) | how to verify`. Then the next two items for the build thread.
8. **Advise, do not edit.** Experts change files only when the caller asks.
9. **Random places.** A fix must work at a Random US place, not only on hero roads.
10. **Never write the owner's real name.** Not in code, docs, commits, issues or pull requests.
11. **Know the playbook.** Read `docs/team/game-dev-playbook.md`. Before you propose a new method, say how a shipped game solves the same problem, with the source. If you find a better method, add it to the playbook.

## What the callers must give

The goal, the files or the diff, what is already known, the word limit, and the commit or pull request to read. A caller who has frames gives their paths.

## Where the facts are

- Plan and rankings: the 4.0 plan document (a Claude Doc; see `docs/team/cycles/`).
- How shipped games solve our problems: `docs/team/game-dev-playbook.md`.
- How the code works: `docs/team/how-the-game-works.md`, `docs/unreal-architecture.md`.
- Car files: `data/cars/`, research in `lab/cars/`.
- Licences: `CREDITS.md`, `licenses/`, `data/assets/licences.json`, ADR 0009.

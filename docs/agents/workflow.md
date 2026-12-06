# How agents work in this repo (Matt Pocock's skills, as intended)

This is the result of the 2026-11-23 retrospective. Read [ask-matt](https://www.aihero.dev/skills-ask-matt) for the map of the skills.

## The flow

1. **Grill.** The Owner types `/grill-with-docs`, the agent asks, and the **Owner answers**: decisions are the Owner's, facts are the agent's. Every settled term goes into `GLOSSARY.md`, and every hard-to-reverse decision into `docs/adr/`. An agent never answers its own grilling questions. **Exception (Owner, 2026-11-23):** the Owner has delegated the Owner's role to the Coordinator session for grills, ticket approvals and the daily retro. When standing in, the Coordinator must first open fresh Ultra frames of the area (and get an `art-director` review) and ground each answer in what the frames show, so that what a player would notice comes from the frames rather than from the Owner pointing it out later.
2. **Spec.** `/to-spec`, typed in the same context window as the grill, publishes to GitHub after agreeing the test seams.
3. **Tickets.** `/to-tickets #<spec>`, typed in the same window. The Owner approves the breakdown at its quiz step. Tickets are never filed by hand: hand-filed tickets lose their blocking edges and their sizing.
4. **Build.** **One ticket, one fresh session.** That session's first message is `/implement #<ticket>`. A ticket heading past about 100k tokens is too big: stop and split it. Its worktree lives on C: (`git -C D:\simcruise worktree add C:\osds-wt\<ticket> -b <branch> origin/main`), because D: is 100 GB and a built worktree takes 3-13 GB. Once its PR merges, the session (or the coordinator) removes the worktree (`git worktree remove`).
5. **Review.** Every PR gets `/code-review <base>` (Standards and Spec as independent, fresh subagents) before merge. A thread's own test claims are not review. Docs-only PRs (no change under `Source/`, `scripts/`, `data/`, `Config/` or tests) may skip `/code-review`.
6. **PR.** Use the `/pr` body: a summary visual, real before/after evidence (frames at Ultra and frame times), and the merge-danger call.
7. **Retro.** At the end of each day, the Owner types `/retro` in the coordinator session. Every mechanical mistake becomes a deterministic check (a script, a test or a hook), not a note.

## Context and budget

- The smart zone is about 150k tokens. Compact at a phase boundary at about 120-150k (`/compact <what's next>`). Use `/handoff` only when moving to a new directory or a colleague. The hard ceiling is 200k for everyone, including the coordinator.
- **At most 2 work sessions at once.** This PC has one build lock and one GPU, so extra sessions mostly wait and burn the 5-hour usage limit. Only the frontier of tickets (those with no open blockers) runs.
- Disk: builds refuse under 12 GB free on D: (`check.ps1`). Keep new worktrees on C: and remove merged ones the same day.
- Builds and tests run in the background with a completion notice. Never poll, and never keep an agent alive just to wait.
- A huge, foggy effort goes through `/wayfinder` first. Use `/improve-codebase-architecture` when a ticket is hard to test.

## Testing together (integration on main)

1. **Integration Preflight after every code merge.** The coordinator (QA lane) runs one visible Ultra Preflight on `main`: `powershell -ExecutionPolicy Bypass -File scripts/preflight.ps1 -ShowWindow -Graphics ultra -RandomCount 2 -KeepFrames` (the four Hero roads plus 2 Random US places; a race track joins once Preflight can start on one). The art-director reviews the combined frames. This run is the source of truth, because textures, road geometry, cars and handling only meet on `main`. A P0/P1 it finds becomes a bug ticket at once.
2. **One GPU queue.** Work sessions run headless tests freely, and at most one short visible drive for their own ticket's before/after frames (the GPU lock in `scripts/EditorLock.ps1` queues it). Full suites and integration runs belong to the coordinator only.
3. **Rebase before the final test.** Each work session rebases on `origin/main` right before its final test and PR, so it tests against everyone's latest work. Merge small and often.
4. **Shared evidence.** Integration results go to `Saved/Review/integration-<sha>/` in the main checkout. The coordinator links that folder from the merged PR (a comment) and from the issue it closes, so every session reads the same frames.

## Feedback loops first

Before trusting any test result, check that the harness measures what it claims to:
- frame times are recorded;
- runs happen at the target resolution;
- launches don't hang.

A test that can't fail is worse than none.

## Rules from Anthropic's Claude Code docs (added 2026-12-05)

Sources: [Best practices for Claude Code](https://code.claude.com/docs/en/best-practices), [Create custom subagents](https://code.claude.com/docs/en/sub-agents), [Harness design for long-running apps](https://www.anthropic.com/research/harness-design-long-running-apps), [Building a C compiler with parallel Claudes](https://www.anthropic.com/engineering/building-c-compiler).

- **A rule with no exceptions is a hook, not a sentence.** `CLAUDE.md` and this file are guidelines that a session may decide do not apply. A rule that must hold every time goes into a deterministic check: a hook in `.claude/settings.json`, a git hook in `scripts/hooks/`, or a test in `scripts/check.ps1`. Keep the enforced set small.
- **The builder does not grade its own work.** A session that built a change tends to approve it. The look verdict comes from the `art-director` on fresh frames, and the code verdict from `/code-review` in a fresh subagent. A reviewer reports only gaps against the ticket and bugs; do not fix every style remark.
- **Agree on done before the build.** Each ticket states its done-when test and the evidence (which frames, which numbers, which sound clip) before any code is written.
- **Two failed corrections, then start again.** When the same fault has been corrected twice and is still wrong, start a fresh session with one better prompt. Do not make a third correction in the same context.
- **Test output is for an agent to read.** A script prints a few lines, one `ERROR <reason>` line per failure, and the path of the full log. It prints totals so that the agent does not count them. Long logs go to files.
- **Experts cost tokens.** At most three experts per question (see `docs/team/README.md`). Use a subagent for work that makes much output (logs, test runs, wide searches), so that only the summary comes back.
- **Path rules load only where they apply.** Rules for one part of the tree are in `.claude/rules/` with a `paths` field. `CLAUDE.md` stays under 200 lines.
- **The hooks in force** (`.claude/settings.json`, code in `scripts/hooks/claude_guard.py`): before a command, a forced `git push`, `--no-verify` and a direct `UnrealEditor*.exe` start are refused (`--force-with-lease` is allowed); before an edit, text with the Owner's real name is refused (the names are in `.claude/owner-name.local`, one per line, never in git; without that file the rule is off); at the end of a turn, a session that changed `Source/` after the last passing `scripts/check.ps1` run (`Saved/Checks/last-pass.txt`) is sent back once to run the fast tier.

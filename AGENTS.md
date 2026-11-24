# OSDS

Read [CLAUDE.md](CLAUDE.md) for repository build and testing rules, [GLOSSARY.md](GLOSSARY.md) for project vocabulary, and [the 3.0 cycle](docs/team/cycles/v3.0.md) for scope. The coordinator runs the existing [development workflow](docs/agents/workflow.md) and [sprint queue](docs/team/cycles/v3.0-codex-sprint.md).

Use the PowerShell scripts in `scripts/` for builds and captures. Run visible game validation at Ultra and serialize GPU runs. Open the captured frames and record their build commit, preset, route, car, timings, and reproduction conditions. Include a random US location for world changes. Use an isolated worktree per implementation ticket and preserve existing dirty worktrees.

See [the team charter](docs/team/ownership.md) for discipline responsibilities. The coordinator owns priorities, cross-domain decisions and the build queue. The owner approves release. Upstream skills in `.agents/skills/` supplement the OSDS scripts, workflow and data rules. Check the [skill provenance](docs/team/third-party-codex-skills/README.md) before using upstream helpers.

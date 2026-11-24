# Third-party Codex skills for OSDS

These pinned skills are installed in `.agents/skills/` for Codex sessions opened in this checkout.

| Source | Pinned revision | Skills |
| --- | --- | --- |
| [UnrealEngine5-Skills](https://github.com/UnrealXu/UnrealEngine5-Skills) | `c21bb876a128a7c06e2782769bda524a3301aa99` | `ue5-cpp-gameplay`, `ue5-debug-validation`, `ue5-performance-packaging` |
| [unreal-engine-mcp-codex](https://github.com/WildCake/unreal-engine-mcp-codex) | `559ae98e8dd237badde57805c118315e6cbed97f` | `unreal-engine-mcp-codex` |
| [awesome-gamedev-agent-skills](https://github.com/gamedev-skills/awesome-gamedev-agent-skills) | `c6ca6c41c839b68319ffc08430b99ab768debc32` | `unreal-enhanced-input`, `audio-design` |
| [Codex-Game-Studios](https://github.com/ScrabyQ/Codex-Game-Studios) | `09bd819ecc5ac8f4dfa420558ede69dc8f85291b` | `estimate` |

Use the OSDS PowerShell entry points for builds, tests, capture and packaging. The upstream skill snippets describe Unreal APIs and patterns. OSDS uses its own C++ driving stack and release workflow, so generic Unreal editor and packaging commands in skill examples do not apply here.

- For `estimate`, use the OSDS issue, cycle file and `docs/agents/workflow.md` as inputs. Use the expense range and risk rubric. Skip the Codex Game Studios configuration, dispatcher, sprint directories and onward skill calls, which require its project template.
- Use the MCP skill for reference during editor work. Live connection setup runs separately from automated tests and uses the OSDS one-editor queue.

License copies are in this directory. Skill-specific notices stay with the corresponding skill.

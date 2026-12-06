---
paths:
  - "scripts/**"
---

# Scripts

- A script takes the locks in `scripts/EditorLock.ps1` before it starts an Unreal editor or a GPU job. Do not start the editor by a direct command.
- Output is for an agent to read: print a few lines, one `ERROR <reason>` line for each failure, the totals, and the path of the full log. Write long logs to a file.
- A test must be able to fail. When you add a check, show one run where it fails on a known fault.
- Headless tests use `-nullrhi`. A run of the game needs a picture: use `-RenderOffScreen` or a visible window, not `-nullrhi`.
- From bash, write script paths with forward slashes.
- `scripts/check.ps1` parses each PowerShell script. Run `-Tier fast` after each change to a script.

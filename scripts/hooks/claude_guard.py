#!/usr/bin/env python3
"""Claude Code hooks for OSDS (wired in .claude/settings.json).

Three rules that a line in CLAUDE.md cannot enforce (docs/agents/workflow.md,
"A rule with no exceptions is a hook"):

  bash   Before a Bash or PowerShell command: refuse a forced git push, refuse
         --no-verify, refuse a direct UnrealEditor*.exe command that does not
         run a script in scripts/ (the scripts take the locks in EditorLock.ps1).
  edit   Before an Edit, Write or NotebookEdit: refuse text that contains the
         Owner's real name. The names are read from .claude/owner-name.local
         (one per line, not in git). Without that file the rule does nothing.
  stop   At the end of a turn: if a file under Source/ changed after the last
         passing scripts/check.ps1 run (Saved/Checks/last-pass.txt), send the
         session back once to run the fast tier. The check does not run here,
         because it takes the build lock for minutes.

Exit 0 allows. Exit 2 blocks, and Claude Code shows stderr to the session.
"""

import json
import os
import re
import subprocess
import sys


def project_dir():
    return os.environ.get("CLAUDE_PROJECT_DIR") or os.getcwd()


def block(reason):
    sys.stderr.write("OSDS hook: " + reason + "\n")
    sys.exit(2)


# --- bash -------------------------------------------------------------------

FORCE_PUSH = re.compile(r"\bgit\b[^;&|\n]*\bpush\b[^;&|\n]*(\s--force(?!-with-lease)\b|\s-[a-zA-Z]*f[a-zA-Z]*\b|\s\+\S+:)")
LOOKS_ONLY = re.compile(r"\b(Get-Process|Stop-Process|tasklist|taskkill|Test-Path|Get-Item|Get-ChildItem|ls|dir|grep|rg|Select-String)\b",
                        re.IGNORECASE)
EDITOR_EXE = re.compile(r"UnrealEditor(-Cmd)?\.exe", re.IGNORECASE)
SCRIPT_RUN = re.compile(r"scripts[\\/][\w.-]+\.(ps1|sh|py)", re.IGNORECASE)


def check_bash(data):
    command = (data.get("tool_input") or {}).get("command") or ""
    if FORCE_PUSH.search(command):
        block("a forced git push is refused (use a new claude/<topic>-<time> branch; "
              "--force-with-lease is allowed after a merged PR).")
    # -n is --no-verify only for git commit; keep the check to commit and push.
    for match in re.finditer(r"\bgit\b[^;&|\n]*", command):
        part = match.group(0)
        if "--no-verify" in part or (re.search(r"\bcommit\b", part) and re.search(r"\s-[a-zA-Z]*n[a-zA-Z]*\b", part.split("commit", 1)[1])):
            block("--no-verify is refused: the git hooks are the project's checks. Only the Owner may skip them.")
    # Commands that only look at or stop the editor process are not a start.
    looks_only = LOOKS_ONLY.search(command)
    if EDITOR_EXE.search(command) and not SCRIPT_RUN.search(command) and not looks_only:
        block("start the Unreal editor through scripts/ (check.ps1, preflight.ps1 and the others take "
              "the locks in scripts/EditorLock.ps1); a direct UnrealEditor command is refused.")


# --- edit -------------------------------------------------------------------

def owner_names():
    path = os.path.join(project_dir(), ".claude", "owner-name.local")
    try:
        with open(path, encoding="utf-8") as f:
            return [line.strip() for line in f if line.strip() and not line.startswith("#")]
    except OSError:
        return []


def check_edit(data):
    names = owner_names()
    if not names:
        return
    tool_input = data.get("tool_input") or {}
    texts = [tool_input.get(k) or "" for k in ("file_path", "content", "new_string", "new_source")]
    for edit in tool_input.get("edits") or []:
        texts.append(edit.get("new_string") or "")
    text = "\n".join(texts)
    for name in names:
        if re.search(r"\b" + re.escape(name) + r"\b", text, re.IGNORECASE):
            block("the text contains the Owner's real name. Never write it in code, docs, "
                  "commits, issues or PRs (CLAUDE.md, Rules). Write 'the Owner' instead.")


# --- stop -------------------------------------------------------------------

def check_stop(data):
    if data.get("stop_hook_active"):
        return  # The session was already sent back once this turn.
    root = project_dir()
    try:
        out = subprocess.run(["git", "status", "--porcelain", "--untracked-files=all", "--", "Source"],
                             cwd=root, capture_output=True, text=True, timeout=20).stdout
    except (OSError, subprocess.SubprocessError):
        return
    changed = []
    for line in out.splitlines():
        path = line[3:].strip().strip('"')
        if " -> " in path:
            path = path.split(" -> ", 1)[1]
        full = os.path.join(root, path)
        if os.path.isfile(full):
            changed.append((os.path.getmtime(full), path))
    if not changed:
        return
    stamp = os.path.join(root, "Saved", "Checks", "last-pass.txt")
    stamp_time = os.path.getmtime(stamp) if os.path.isfile(stamp) else 0.0
    newer = sorted(p for t, p in changed if t > stamp_time)
    if newer:
        shown = ", ".join(newer[:3]) + (" and %d more" % (len(newer) - 3) if len(newer) > 3 else "")
        block("Source changed after the last passing check (%s). Run "
              "powershell -ExecutionPolicy Bypass -File scripts/check.ps1 -Tier fast "
              "(in the background), or say why it cannot run now." % shown)


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else ""
    try:
        data = json.load(sys.stdin)
    except ValueError:
        return 0  # Never block on a hook input we cannot read.
    {"bash": check_bash, "edit": check_edit, "stop": check_stop}.get(mode, lambda d: None)(data)
    return 0


if __name__ == "__main__":
    sys.exit(main())

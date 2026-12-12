#!/usr/bin/env python3
"""List every CARLA package a set of CARLA assets needs, by reading the /Game/Carla/... names in
each .uasset (a plain text scan of the package's name table) and following them.

Usage: python -I scripts/carla-deps.py --cache D:/sc/carla-content Static/Static/SM_Bench01 ...
(a /Game/Carla/ prefix is accepted too)
Prints one package path per line (relative to the content root, no extension), then the total size
on disk and the paths that are missing from the cache (not checked out, or LFS pointers).
"""
import argparse
import re
from pathlib import Path

NAME = re.compile(rb"/Game/Carla/[A-Za-z0-9_/.\-]+")


def rel(pkg: str) -> str:
    p = pkg.split(".", 1)[0].replace("\\", "/")
    i = p.find("Game/Carla/")
    return p[i + len("Game/Carla/"):] if i >= 0 else p.lstrip("/")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cache", required=True)
    ap.add_argument("assets", nargs="+")
    a = ap.parse_args()
    root = Path(a.cache)
    todo = [rel(x) for x in a.assets]
    seen, missing, size = set(), [], 0
    while todo:
        r = todo.pop()
        if r in seen:
            continue
        seen.add(r)
        f = root / (r + ".uasset")
        if not f.exists():
            f = root / (r + ".umap")
        if not f.exists():
            # A name like MI_TrashCan_3 is stored as MI_TrashCan with a number: take the numbered packages.
            d = (root / r).parent
            base = (root / r).name
            numbered = sorted(d.glob(base + "_*.uasset")) if d.is_dir() else []
            numbered = [g for g in numbered if re.fullmatch(re.escape(base) + r"_\d+", g.stem)]
            if numbered:
                for g in numbered:
                    n = g.relative_to(root).as_posix()[:-len(".uasset")]
                    if n not in seen:
                        todo.append(n)
                continue
        if not f.exists() or f.stat().st_size < 300 and f.read_bytes().startswith(b"version https://git-lfs"):
            missing.append(r)
            continue
        for ext in (".uasset", ".uexp", ".ubulk", ".umap"):
            g = root / (r + ext)
            if g.exists():
                size += g.stat().st_size
        for m in NAME.findall(f.read_bytes()):
            d = rel(m.decode("ascii", "ignore")).rstrip("/")
            if d and d not in seen:
                todo.append(d)
    for r in sorted(seen - set(missing)):
        if (root / (r + ".uasset")).exists() or (root / (r + ".umap")).exists():
            print(r)
    print("# total %.1f MB in %d packages" % (size / 1e6, len(seen) - len(missing)))
    for r in sorted(missing):
        print("# missing", r)


if __name__ == "__main__":
    main()

"""Side-by-side sheets from scripts/material-sheet.ps1 captures (issue #178).

    uv run --no-project --with pillow python scripts/material-sheet.py Saved/Material/before Saved/Material/after Saved/Material/sheet

Writes, for every pose and time of day found in both labels, <out>/<time>-<pose>.jpg (before on the
left, after on the right, labelled), and <out>/all-<time>.jpg (one row per pose). Stops with a message
when a label has no frames.
"""
import sys
from pathlib import Path

from PIL import Image, ImageDraw


def label(img: Image.Image, text: str) -> Image.Image:
    out = img.copy()
    draw = ImageDraw.Draw(out)
    draw.rectangle((0, 0, 10 + 8 * len(text), 22), fill=(0, 0, 0))
    draw.text((5, 5), text, fill=(255, 255, 255))
    return out


def main() -> int:
    if len(sys.argv) != 4:
        print(__doc__)
        return 2
    before, after, out = (Path(a) for a in sys.argv[1:])
    out.mkdir(parents=True, exist_ok=True)
    times = sorted(p.name for p in before.iterdir() if p.is_dir() and (after / p.name).is_dir())
    if not times:
        print(f"No common times under {before} and {after}.")
        return 1
    for t in times:
        rows = []
        for b in sorted((before / t).glob("*.png")):
            a = after / t / b.name
            if not a.exists():
                continue
            ib, ia = Image.open(b).convert("RGB"), Image.open(a).convert("RGB")
            pair = Image.new("RGB", (ib.width + ia.width + 6, ib.height), (255, 255, 255))
            pair.paste(label(ib, f"before  {b.stem}  {t} h"), (0, 0))
            pair.paste(label(ia, f"after  {b.stem}  {t} h"), (ib.width + 6, 0))
            pair.save(out / f"{t}-{b.stem}.jpg", quality=92)
            rows.append(pair.resize((pair.width // 2, pair.height // 2), Image.LANCZOS))
        if rows:
            sheet = Image.new("RGB", (rows[0].width, sum(r.height for r in rows) + 4 * len(rows)), (255, 255, 255))
            y = 0
            for r in rows:
                sheet.paste(r, (0, y))
                y += r.height + 4
            sheet.save(out / f"all-{t}.jpg", quality=90)
            print(f"{out / f'all-{t}.jpg'} ({len(rows)} poses)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

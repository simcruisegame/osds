"""How sticky are the trees? Follows the trees from frame to frame in a drive's video and counts sudden changes.

Usage: python scripts/tree-pops.py <run folder or video> [--from S] [--to S] [--sheet out.jpg] [--json out.json] [--max N]

Each frame is compared with the one about half a second later. The picture's own movement (dense optical flow, summed
over the frames between) says where every bit of a tree should be by then. A patch of trees counts as
  gone   where a whole tree stood there is sky now (it dissolved, or changed to a thinner shape),
  came   sky was seen where a whole tree stands now,
  tone   it stayed a tree, but got much lighter or darker than the trees round it.
Changes that touch in time and place are one event. Trees that leave the picture, a change of view and the things that
stand still on the screen (display, cockpit) do not count. The number that matters is events a minute; "worst" is the
largest patch, in thousandths of the picture.

--max N: exit code 1 when there are more than N gone and came events a minute.

It is an estimate, not proof: compare drives of the same road, view, weather and frame rate. It sees changes against the
sky best. A tree that changes in front of other trees only shows as tone, and sun and shade can look like that too.
Needs numpy and OpenCV (cv2). Two threads.
"""
import argparse
import json
import sys
from pathlib import Path

import cv2
import numpy as np

WIDTH = 640           # the frames are looked at this wide
APART_S = 0.5         # a change is measured over this long: the fades in the 2026-12-23 drives took 0.4 to 0.7 s
TOP = 0.62            # trees against the sky stand in this upper share of the picture
LEAST = 0.0018        # the smallest patch that counts, as a share of the picture (about 20 x 20 of 640 x 360)
SLIM = 26             # a patch narrower than this (of 640) is a pole or a trunk's edge going by, not a crown
LEAFY = 0.55          # the share of a patch that must be leaf-coloured: buildings and poles are not
TONE = 0.45           # change of the natural log of brightness against the other trees (about a half more, or a third less)
LINK_S = 0.4          # a patch this soon after another, in the same place, is the same event


def sky_share(bgr):
    """0 tree to 1 sky, by colour: sky is bright and grey or blue; leaves are darker than it, or green."""
    f = cv2.GaussianBlur(bgr, (3, 3), 0).astype(np.float32)
    b, g, r = f[..., 0], f[..., 1], f[..., 2]
    grey = np.clip((np.minimum(np.minimum(b, g), r) - 150) / 60, 0, 1)
    blue = np.clip((b - np.maximum(g, r) - 6) / 24, 0, 1) * np.clip((b - 85) / 45, 0, 1)
    return np.maximum(grey, blue)


def leafy(bgr):
    """1 where the colour can be a leaf's: green over red and, but for a little sky shining through, over blue."""
    f = cv2.GaussianBlur(bgr, (0, 0), 2).astype(np.float32)
    b, g, r = f[..., 0], f[..., 1], f[..., 2]
    return ((g > 1.02 * r) & (g > 0.8 * b)).astype(np.float32)


def small(frame):
    h, w = frame.shape[:2]
    return cv2.resize(frame, (WIDTH, round(h * WIDTH / w)), interpolation=cv2.INTER_AREA)


def standing_still(frames):
    """Where the picture hardly ever changes: the display and the cockpit."""
    some = np.stack([cv2.cvtColor(f, cv2.COLOR_BGR2GRAY) for f in frames[::max(1, len(frames) // 60)]]).astype(np.float32)
    if len(some) < 8:
        return np.zeros(some.shape[1:], bool)
    # Sky is still too, so only what stays both still and dark, or still and sharp-edged, is the car's or the display's.
    still = (np.percentile(some, 85, 0) - np.percentile(some, 15, 0)) < 9
    mean = np.median(some, 0)
    edges = cv2.dilate((np.abs(cv2.Laplacian(mean, cv2.CV_32F)) > 25).astype(np.uint8), np.ones((9, 9), np.uint8)) > 0
    still &= (mean < 60) | edges
    return cv2.dilate(still.astype(np.uint8), np.ones((9, 9), np.uint8)) > 0


class Flow:
    def __init__(self):
        self.dis = cv2.DISOpticalFlow_create(cv2.DISOPTICAL_FLOW_PRESET_MEDIUM)

    def __call__(self, a, b):
        """Where each pixel of b was in a (dx, dy)."""
        return self.dis.calc(b, a, None)


def sample(image, dx, dy):
    h, w = image.shape[:2]
    x, y = np.meshgrid(np.arange(w, dtype=np.float32), np.arange(h, dtype=np.float32))
    return cv2.remap(image, x + dx, y + dy, cv2.INTER_LINEAR, borderMode=cv2.BORDER_CONSTANT, borderValue=float('nan') if image.dtype == np.float32 else 0)


def chain(flows):
    """Steps back through frames, newest last, as one: where each pixel of the last frame was in the first."""
    total = flows[-1].copy()
    for f in reversed(flows[:-1]):
        at = np.dstack([sample(f[..., 0], total[..., 0], total[..., 1]), sample(f[..., 1], total[..., 0], total[..., 1])])
        total += at
    return total


def patches(mask, least, leaves):
    """(area, box, middle) of every patch big enough, wide enough and leafy enough to be part of a crown."""
    count, labels, stats, centres = cv2.connectedComponentsWithStats(mask.astype(np.uint8), connectivity=8)
    out = []
    for i in range(1, count):
        x, y, w, h, area = (int(v) for v in stats[i])
        if area >= least and min(w, h) >= SLIM and leaves[labels == i].mean() >= LEAFY:
            out.append((area, (x, y, w, h), tuple(float(v) for v in centres[i])))
    return out


def watch(frames, fps):
    """The events of a list of small BGR frames."""
    n = len(frames)
    step = max(1, round(APART_S * fps))
    h, w = frames[0].shape[:2]
    least = LEAST * h * w
    top = np.zeros((h, w), bool)
    top[:int(TOP * h)] = True
    margin = round(0.02 * w)
    inside = np.zeros((h, w), bool)
    inside[margin:h, margin:w - margin] = True
    look = top & ~standing_still(frames)
    greys = [cv2.cvtColor(f, cv2.COLOR_BGR2GRAY) for f in frames]
    skies = [sky_share(f) for f in frames]
    # Shares over a patch about 13 px wide: a gap between leaves is no gap in the tree.
    wide = [cv2.GaussianBlur(s, (0, 0), 4) for s in skies]
    leaves = [leafy(f) for f in frames]
    lumas = [cv2.GaussianBlur(g.astype(np.float32), (0, 0), 6) for g in greys]
    flow = Flow()
    back, fore, cut = [], [], []
    for i in range(1, n):
        cut.append(float(cv2.absdiff(cv2.blur(greys[i], (15, 15)), cv2.blur(greys[i - 1], (15, 15))).mean()) > 22)
        back.append(flow(greys[i - 1], greys[i]))
        fore.append(flow(greys[i], greys[i - 1]))
    core = np.ones((7, 7), np.uint8)
    found = []
    for i in range(n - step):
        j = i + step
        if any(cut[i:j]):
            continue
        to_old = chain(back[i:j])              # a pixel of j: where it was in i
        to_new = chain(fore[i:j][::-1])        # a pixel of i: where it is in j
        kinds = {}
        for kind, a, b, move in (('gone', i, j, to_new), ('came', j, i, to_old)):
            then = sample(wide[b], move[..., 0], move[..., 1])
            seen = sample(inside.astype(np.float32), move[..., 0], move[..., 1]) > 0.99
            # The least sky anywhere near the place it should be: a tree's edge that lands a few pixels off is no change.
            near = sample(cv2.erode(wide[b], core), move[..., 0], move[..., 1])
            changed = (wide[a] < 0.25) & (then > 0.55) & (near > 0.4) & seen & look & inside
            kinds[kind] = cv2.morphologyEx(changed.astype(np.uint8), cv2.MORPH_OPEN, np.ones((5, 5), np.uint8)) > 0
        tree = (wide[i] < 0.25) & look & inside
        then = sample(lumas[j], to_new[..., 0], to_new[..., 1])
        still = tree & (sample(wide[j], to_new[..., 0], to_new[..., 1]) < 0.25) & (sample(inside.astype(np.float32), to_new[..., 0], to_new[..., 1]) > 0.99)
        if still.sum() > 0.02 * h * w:
            change = np.log((then + 8) / (lumas[i] + 8))
            change -= np.median(change[still])
            kinds['tone'] = still & (np.abs(np.nan_to_num(change)) > TONE)
        for kind, mask in kinds.items():
            for area, box, centre in patches(mask, least if kind != 'tone' else 2 * least, leaves[j if kind == 'came' else i]):
                found.append({'kind': kind, 'frame': i, 'area': area / (h * w), 'box': box, 'at': centre})
    return join(found, fps, w), step


def join(found, fps, w):
    """Patches of one kind that follow each other in the same place: one event, with its largest patch."""
    events = []
    for f in found:
        for e in reversed(events):
            if e['kind'] != f['kind'] or f['frame'] - e['last'] > max(1, round(LINK_S * fps)):
                continue
            reach = 0.09 * w + 0.5 * max(f['box'][2], f['box'][3], e['box'][2], e['box'][3])
            if np.hypot(f['at'][0] - e['at'][0], f['at'][1] - e['at'][1]) <= reach:
                e['last'], e['at'] = f['frame'], f['at']
                if f['area'] > e['area']:
                    e.update(area=f['area'], frame=f['frame'], box=f['box'])
                break
        else:
            events.append(dict(f, last=f['frame'], first=f['frame']))
    return events


def read(path, start, end):
    video = cv2.VideoCapture(str(path))
    fps = video.get(cv2.CAP_PROP_FPS) or 8.0
    frames, i = [], 0
    while True:
        ok, frame = video.read()
        if not ok or (end is not None and i / fps > end):
            break
        if i / fps >= start:
            frames.append(small(frame))
        i += 1
    return frames, fps


def summary(events, seconds):
    minutes = max(seconds / 60.0, 1e-6)
    out = {'seconds': round(seconds, 1)}
    for kind in ('gone', 'came', 'tone'):
        mine = [e for e in events if e['kind'] == kind]
        out[kind] = len(mine)
        out[kind + '_worst'] = round(1000 * max((e['area'] for e in mine), default=0.0), 1)
    out['pops_per_min'] = round((out['gone'] + out['came']) / minutes, 1)
    out['tone_per_min'] = round(out['tone'] / minutes, 1)
    return out


def sheet(path, frames, events, step, fps, start):
    rows = []
    for e in sorted(events, key=lambda e: -e['area'])[:12]:
        row = []
        for k in (e['frame'], e['frame'] + step // 2, e['frame'] + step):
            f = frames[min(k, len(frames) - 1)].copy()
            x, y, bw, bh = e['box']
            cv2.rectangle(f, (x, y), (x + bw, y + bh), (0, 0, 255), 1)
            cv2.putText(f, f"{e['kind']} {start + k / fps:.2f} s", (6, f.shape[0] - 8), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 255), 1)
            row.append(f)
        rows.append(np.hstack(row))
    if rows:
        cv2.imwrite(str(path), np.vstack(rows))


def main():
    args = argparse.ArgumentParser(description='Counts trees that pop in a drive video.')
    args.add_argument('path', type=Path)
    args.add_argument('--from', dest='start', type=float, default=0.0)
    args.add_argument('--to', dest='end', type=float)
    args.add_argument('--sheet', type=Path)
    args.add_argument('--json', type=Path)
    args.add_argument('--max', type=float)
    opts = args.parse_args()
    cv2.setNumThreads(2)
    videos = [opts.path] if opts.path.is_file() else sorted(opts.path.rglob('video.mp4'))
    if not videos:
        print(f'TREES no video in {opts.path}')
        return 2
    bad = False
    results = []
    for video in videos:
        frames, fps = read(video, opts.start, opts.end)
        if len(frames) < 10:
            print(f'TREES {video}: too short')
            return 2
        events, step = watch(frames, fps)
        total = summary(events, len(frames) / fps)
        print(f"TREES {video.parent.name}: pops_per_min={total['pops_per_min']} (gone={total['gone']} came={total['came']}, worst "
              f"{max(total['gone_worst'], total['came_worst'])}) tone_per_min={total['tone_per_min']} seconds={total['seconds']} fps={fps:.2f}")
        for e in events:
            e['at_s'] = round(opts.start + e['frame'] / fps, 2)
            if e['kind'] != 'tone':
                print(f"  {e['kind']} at {e['at_s']:.2f} s, {1000 * e['area']:.1f} thousandths of the picture, box {e['box']} of {WIDTH} wide")
        results.append({'video': str(video), **total, 'events': [{k: e[k] for k in ('kind', 'at_s', 'area', 'box')} for e in events]})
        if opts.sheet:
            sheet(opts.sheet, frames, [e for e in events if e['kind'] != 'tone'] or events, step, fps, opts.start)
        bad |= opts.max is not None and total['pops_per_min'] > opts.max
    if opts.json:
        opts.json.write_text(json.dumps(results, indent=1), encoding='utf-8')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())

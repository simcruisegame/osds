"""The 13 numbers a net sees of a building: the shared contract, part 5. The C++ side computes the same ones."""
import math
import numpy as np
from tiles import area_centroid

I = (np.arange(32) + .5) / 16 - 1
DX, DY = [a.ravel() for a in np.meshgrid(I, I, indexing='ij')]
IN = DX * DX + DY * DY <= 1


def on_tile(c, r, side):
    x, y = c[0] + DX * r, c[1] + DY * r
    ok = (x >= 0) & (x <= side) & (y >= 0) & (y <= side)
    return float((ok & IN).sum() / IN.sum())


def shape(ring):
    """(area, centroid, long, short) of an open ring in metres, either winding."""
    a, c = area_centroid(ring)
    e = np.roll(ring, -1, 0) - ring
    l = np.hypot(e[:, 0], e[:, 1])
    k = int(l.argmax())  # the first one on a tie
    u = e[k] / l[k] if l[k] > 0 else np.array([1., 0.])
    s, t = ring @ u, ring @ np.array([-u[1], u[0]])
    ex, ey = np.ptp(s), np.ptp(t)
    return max(a, 1.0), c, max(ex, ey, .5), max(min(ex, ey), .5)


def of_tile(rings, minh, side, rows=None):
    """Features of the asked rows (all when None), n x 13."""
    S = [shape(r) for r in rings]
    area = np.array([s[0] for s in S])
    raw = np.array([area_centroid(r)[0] for r in rings])
    C = np.array([s[1] for s in S], float).reshape(-1, 2)
    good = (raw >= 8) & (np.asarray(minh) <= .5) & (C >= 0).all(1) & (C <= side).all(1)
    out = []
    for i in range(len(rings)) if rows is None else rows:
        a, c, lo, sh = S[i]
        ok = good.copy()
        ok[i] = False
        d, A = np.hypot(*(C[ok] - C[i]).T), area[ok]
        near = A[d <= 120]
        med = float(np.sort(near)[len(near) // 2]) if len(near) else a
        s50, s120 = on_tile(c, 50, side), on_tile(c, 120, side)
        big = d[A >= 1.5 * a]
        out.append([math.log(a), math.log(lo), math.log(sh), min(lo / sh, 10), a / (lo * sh),
                    (d <= 50).sum() / max(s50, 1e-6) / 10, len(near) / max(s120, 1e-6) / 30, math.log(med), math.log(a) - math.log(med),
                    math.log(near.max() / a) if len(near) else 0, min(d.min(), 120) / 30 if len(d) else 4, min(big.min(), 120) / 30 if len(big) else 4, s120])
    return np.array(out, float).reshape(-1, 13)


def forward(net, F):
    """Raw class odds, before the mix with the prior."""
    x = np.clip((F - net['mean']) / net['std'], -5, 5)
    h = np.maximum(0, x @ np.reshape(net['w1'], (-1, 13)).T + net['b1'])
    l = h @ np.reshape(net['w2'], (-1, h.shape[1])).T + net['b2']
    p = np.exp(l - l.max(1, keepdims=True))
    return p / p.sum(1, keepdims=True)


def mix(raw, prior, share, strength):
    s = np.log(np.maximum(prior, 1e-4)) + np.clip(strength * (np.log(np.maximum(raw, 1e-4)) - np.log(np.maximum(share, 1e-4))), -2.5, 2.5)
    q = np.exp(s - s.max(1, keepdims=True))
    return np.round(q / q.sum(1, keepdims=True) * 1024) / 1024

# Copyright OSDS contributors. All Rights Reserved.
# Synthesizes the 24-second soundtrack of the OSDS intro film (numpy only, no samples): python make_sound.py out.wav
"""140 bpm, 56 beats. Every sound is made here from sines, saws and seeded noise.

Beats 0-8 fire-up, 8-24 groove A, 24-44 groove B, 44-48 the lake, 48-56 title and idle.
"""
import sys
import wave

import numpy as np

SR = 48000
SPB = 60.0 / 140.0
N = 24 * SR
PAD = 1228800  # FFT length: the film plus 1.6 s, so filter tails do not wrap round
TARGET_LUFS = -14.0
PEAK_DB = -1.3  # limiter ceiling; leaves room for the -1 dBTP limit
PASS_BEATS = (28, 34, 40)
RNG = np.random.default_rng(140)
FREQ = np.fft.rfftfreq(PAD, 1 / SR)


def at(beat):
    """Sample number of a beat."""
    return int(round(beat * SPB * SR))


def secs(d):
    return np.arange(int(d * SR)) / SR


def noise(n):
    return RNG.standard_normal(n)


def db(x):
    return 10 ** (x / 20)


def hz(midi):
    return 440.0 * 2 ** ((midi - 69) / 12)


# ---------- filters (causal analogue responses, applied with the FFT) ----------

def grid(n):
    return FREQ if n == PAD else np.fft.rfftfreq(n, 1 / SR)


def fast_len(n):
    m = 1024
    while m < n:
        m *= 2
    return min(c for c in (m, m * 3 // 4, m * 5 // 8) if c >= n)


def apply(x, response):
    n = PAD if len(x) == N else fast_len(len(x) + SR // 4)
    return np.fft.irfft(np.fft.rfft(x, n) * response(grid(n)), n)[:len(x)]


def apply_stereo(x, response):
    return np.array([apply(c, response) for c in x])


def lp(fc, order=2):
    def r(f):
        s = 1j * f / fc
        h = 1 / (1 + 1.4142 * s + s * s)
        return h * h if order == 4 else h
    return r


def hp(fc, order=2):
    def r(f):
        s = 1j * f / fc
        h = s * s / (1 + 1.4142 * s + s * s)
        return h * h if order == 4 else h
    return r


def bp(fc, q):
    def r(f):
        s = 1j * f / fc
        return (s / q) / (1 + s / q + s * s)
    return r


def peak(fc, q, gain_db):
    a = db(gain_db)

    def r(f):
        s = 1j * f / fc
        return (1 + s * a / q + s * s) / (1 + s / q + s * s)
    return r


def chain(*rs):
    def r(f):
        h = 1.0
        for one in rs:
            h = h * one(f)
        return h
    return r


def sweep_filter(x, fc, kind, width=1.0):
    """Filter whose corner moves: fc is an array as long as x."""
    win, hop = 1024, 256
    w = np.sin(np.pi * (np.arange(win) + 0.5) / win) ** 2 * (2 * hop / win)
    y = np.concatenate([np.zeros(win), x, np.zeros(2 * win)])
    out = np.zeros(len(y))
    f = np.fft.rfftfreq(2 * win, 1 / SR)
    starts = np.arange(0, len(y) - 2 * win, hop)
    for block in np.array_split(starts, max(1, len(starts) // 256)):
        frames = np.stack([y[s:s + win] for s in block]) * w
        c = fc[np.clip(block - win // 2, 0, len(x) - 1)][:, None]
        if kind == "lp":
            h = 1 / np.sqrt(1 + (f / c) ** 6)
        else:
            h = np.exp(-0.5 * (np.log2(np.maximum(f, 1) / c) / width) ** 2)
        got = np.fft.irfft(np.fft.rfft(frames, 2 * win) * h, 2 * win)
        for s, g in zip(block, got):
            out[s:s + 2 * win] += g
    return out[win:win + len(x)]


def drive(x, amount, bias=0.0):
    """Soft clipping at four times the sample rate, so it does not alias."""
    n = PAD if len(x) == N else fast_len(len(x) + 4096)
    up = np.fft.irfft(np.fft.rfft(x, n), 4 * n) * 4
    up = np.tanh(amount * up + bias) - np.tanh(bias)
    return np.fft.irfft(np.fft.rfft(up)[:n // 2 + 1], n)[:len(x)] / 4


# ---------- placing and levels ----------

def bus():
    return np.zeros((2, N))


def put(b, x, start, gain=1.0, pan=0.0):
    """Add a mono or stereo sound to a bus. pan: -1 left, +1 right."""
    n = min(x.shape[-1], N - start)
    if n <= 0:
        return
    if x.ndim == 2:
        b[:, start:start + n] += gain * x[:, :n]
    else:
        a = (np.clip(pan, -1, 1) + 1) * np.pi / 4
        b[0, start:start + n] += gain * np.cos(a) * x[:n] * 1.4142
        b[1, start:start + n] += gain * np.sin(a) * x[:n] * 1.4142


def k_weight(f):
    z = np.exp(-2j * np.pi * f / SR)
    a = (1.53512485958697 - 2.69169618940638 * z + 1.19839281085285 * z * z) / \
        (1 - 1.69065929318241 * z + 0.73248077421585 * z * z)
    return a * (1 - 2 * z + z * z) / (1 - 1.99004745483398 * z + 0.99007225036621 * z * z)


def loudness(x):
    """Integrated loudness (ITU-R BS.1770) in LUFS."""
    p = sum(apply(c, k_weight) ** 2 for c in x)
    cs = np.concatenate([[0], np.cumsum(p)])
    w, h = int(0.4 * SR), int(0.1 * SR)
    i = np.arange(0, len(p) - w + 1, h)
    e = (cs[i + w] - cs[i]) / w
    e = e[e > 10 ** ((-70 + 0.691) / 10)]
    if not len(e):
        return -120.0
    e = e[e > e.mean() * 0.1]
    return -0.691 + 10 * np.log10(e.mean())


def level(b, lufs):
    """Set the loudness of a whole stem, so the balance is a list of numbers."""
    return b * db(lufs - loudness(b))


# ---------- drums ----------

def make_kick(big=False):
    t = secs(0.9 if big else 0.34)
    f = 46 + 190 * np.exp(-t / 0.018) + 55 * np.exp(-t / 0.07)
    body = np.sin(2 * np.pi * np.cumsum(f) / SR) * np.exp(-t / (0.28 if big else 0.13))
    click = apply(noise(len(t)), bp(3400, 0.8)) * np.exp(-t / 0.004)
    return drive(body * 1.2 + 0.8 * click, 2.2) * np.minimum(1, (t[-1] - t) / 0.03)


def make_snare():
    t = secs(0.32)
    body = np.sin(2 * np.pi * np.cumsum(185 + 120 * np.exp(-t / 0.012)) / SR) * np.exp(-t / 0.065)
    rattle = apply(noise(len(t)), chain(hp(900), lp(8500))) * (np.exp(-t / 0.012) + 0.55 * np.exp(-t / 0.085))
    clap = sum(np.where(t >= d, np.exp(-(t - d) / 0.02), 0) for d in (0.0, 0.009, 0.019))
    clap = apply(noise(len(t)), bp(1500, 1.1)) * clap
    return drive(body * 0.95 + rattle * 0.42 + clap * 0.5, 1.8) * np.minimum(1, (t[-1] - t) / 0.03)


def make_hat(length):
    t = secs(length * 6)
    metal = sum(np.sign(np.sin(2 * np.pi * f * t + i)) for i, f in enumerate((3170, 4230, 5410, 6270, 7390)))
    return apply(0.25 * metal + noise(len(t)), chain(hp(7000, 4), lp(14000))) * np.exp(-t / length)


def make_crash(length):
    t = secs(2.6)
    out = []
    for _ in range(2):
        metal = sum(np.sin(2 * np.pi * f * t + RNG.uniform(0, 6)) * np.exp(-t / RNG.uniform(0.2, 0.9))
                    for f in RNG.uniform(1800, 9500, 40)) / 6
        x = apply(noise(len(t)) + metal, chain(hp(2400), lp(11000)))
        out.append(x * (np.exp(-t / length) + 0.7 * np.exp(-t / 0.05)) * np.minimum(1, (t[-1] - t) / 0.3))
    return np.array(out)


def make_tom(midi):
    t = secs(0.4)
    f = hz(midi) * (1 + 0.9 * np.exp(-t / 0.03))
    x = np.sin(2 * np.pi * np.cumsum(f) / SR) * np.exp(-t / 0.13)
    return drive(x + 0.25 * apply(noise(len(t)), bp(1800, 0.7)) * np.exp(-t / 0.015), 2.0)


def make_impact(size):
    """Sub drop, slam and a wide burst of debris."""
    t = secs(2.4 * size)
    f = 43 + 85 * np.exp(-t / 0.14)
    sub = np.sin(2 * np.pi * np.cumsum(f) / SR) * np.exp(-t / (0.42 * size))
    slam = apply(noise(len(t)), lp(420)) * np.exp(-t / 0.10) * 5
    fade = np.minimum(1, (t[-1] - t) / 0.4)
    mid = apply(drive(sub * 1.1 + slam * 0.8, 3.5, 0.3), peak(220, 0.6, 7)) * 0.6
    side = [apply(noise(len(t)), chain(hp(250), lp(5200))) *
            (1.1 * np.exp(-t / 0.03) + 0.34 * np.exp(-t / (0.4 * size))) for _ in range(2)]
    return np.array([(mid + 0.8 * s) * fade for s in side])


# ---------- tonal instruments ----------

def saw(phase, step):
    """Band-limited saw (polyBLEP)."""
    p = phase % 1.0
    a, b = p / step, (p - 1) / step
    return 2 * p - 1 - np.where(p < step, 2 * a - a * a - 1, 0) - np.where(p > 1 - step, b * b + 2 * b + 1, 0)


_strings = {}


def string(midi, length, mute, take):
    """Plucked string: harmonics that die faster the higher they are."""
    key = (midi, round(length, 4), mute, take)
    if key not in _strings:
        r = np.random.default_rng(1000 * take + midi)
        t = secs(length)
        f0 = hz(midi + r.normal(0, 0.035))
        x = np.zeros(len(t))
        for k in range(1, 34):
            f = f0 * k * np.sqrt(1 + 0.00012 * k * k)
            if f > 7500:
                break
            tau = (0.10 if mute else 1.5) / (1 + (0.16 if mute else 0.07) * k)
            x += np.sin(np.pi * k * 0.13) / k ** 0.8 * np.sin(2 * np.pi * f * t + r.uniform(0, 6.28)) * np.exp(-t / tau)
        _strings[key] = x * np.minimum(1, t / 0.0015) * np.minimum(1, (t[-1] - t) / 0.012)
    return _strings[key]


def brass(midi, length, bright=1.0):
    """Section of six detuned players; the tone opens with the attack."""
    t = secs(length + 0.09)
    env = (1 - np.exp(-t / 0.012)) * (0.72 + 0.28 * np.exp(-t / 0.09)) * np.clip((t[-1] - t) / 0.09, 0, 1)
    cut = bright * (700 + 3300 * (1 - np.exp(-t / 0.022)) * np.exp(-t / 0.35))
    out = np.zeros((2, len(t)))
    for v in range(6):
        f = hz(midi + (v - 2.5) * 0.045) * (1 - 0.035 * np.exp(-t / 0.018))
        ph = 2 * np.pi * np.cumsum(f) / SR + RNG.uniform(0, 6.28)
        x = np.zeros(len(t))
        for k in range(1, 26):
            if hz(midi) * k > 9000:
                break
            x += np.sin(k * ph) / k ** 0.75 * np.exp(-hz(midi) * k / cut)
        a = (v + 0.5) / 6 * np.pi / 2
        out += np.outer((np.cos(a), np.sin(a)), x * env)
    return out


# ---------- engines ----------

V8 = dict(banks=(0, 1, 0, 0, 1, 0, 1, 1), width=0.030,
          body=((85, 2.5, 1.0), (170, 3, 1.0), (390, 3, 0.9), (820, 2.5, 0.6), (1700, 2, 0.34), (3100, 1.6, 0.16)))
FLAT6 = dict(banks=(0, 1, 0, 1, 0, 1), width=0.036,
             body=((150, 2.5, 0.6), (330, 3, 0.9), (720, 3.5, 1.0), (1350, 3, 0.8), (2500, 2, 0.42), (4300, 1.6, 0.18)))


def engine(rpm, load, kind):
    """One pressure pulse per firing, uneven from firing to firing, rung through two exhaust banks."""
    cyc = np.cumsum(rpm / 120.0) / SR
    count = len(kind["banks"])
    rough = 1 + 0.16 * RNG.standard_normal(4096)
    cyl = 1 + 0.10 * RNG.standard_normal(count)
    banks = np.zeros((2, len(rpm)))
    for k, b in enumerate(kind["banks"]):
        c = cyc - k / count + 1 + 0.004 * RNG.standard_normal()
        n = np.floor(c).astype(int)
        p = c - n
        pulse = (1 - np.exp(-p / 0.006)) * np.exp(-p / kind["width"])
        banks[b] += pulse * cyl[k] * rough[(n * count + k) % 4096]
    hiss = apply(noise(len(rpm)), chain(hp(700), lp(5000))) * (banks[0] + banks[1]) * 0.5
    out = np.zeros(len(rpm))
    for b, stretch in enumerate((1.0, 1.13)):  # the two pipes differ in length
        def pipes(f, s=stretch):
            h = 0.25 * hp(45)(f) * lp(2500)(f)
            for fc, q, g in kind["body"]:
                h = h + g * bp(fc * s, q)(f)
            return h
        out += apply(banks[b] + 0.35 * load * hiss, pipes)
    out /= np.sqrt(np.mean(out ** 2)) + 1e-9
    hard = drive(out * (0.45 + 0.75 * load), 1.7, 0.25)
    soft = apply(out, lp(650)) * 0.5
    return apply(hard * load + soft * (1 - load), hp(45))


def gears(n, lo, hi, shifts, first):
    """Rpm and load for a pull through the gears; shifts are times in seconds."""
    t = np.arange(n) / SR
    rpm, load = np.zeros(n), np.ones(n)
    edges = [0.0] + list(shifts) + [n / SR]
    for i, (a, b) in enumerate(zip(edges, edges[1:])):
        m = (t >= a) & (t < b)
        start = lo if i else first
        rpm[m] = start + (hi - start) * (1 - np.exp(-1.6 * (t[m] - a) / (b - a))) / (1 - np.exp(-1.6))
        if i:
            load[(t >= a - 0.045) & (t < a + 0.03)] = 0.15
    rpm[rpm == 0] = hi
    k = np.hanning(int(0.05 * SR) + 1)
    half = len(k) // 2
    return [np.convolve(np.pad(v, half, mode="edge"), k / k.sum(), "same")[half:half + n] for v in (rpm, load)]


def pass_by(sig, beat, speed, dist, way):
    """Drive a sound past the listener: delay (Doppler), distance and pan. The closest point is heard on the beat."""
    c = 343.0
    n = len(sig)
    centre = n // 2
    heard = (np.arange(n) - centre) / SR + dist / c  # seconds after the moment of closest approach
    k = c * c - speed * speed
    u = (c * c * heard - np.sqrt(np.maximum(c ** 4 * heard ** 2 - k * (c * c * heard ** 2 - dist * dist), 0))) / k
    x = np.interp(u * SR + centre, np.arange(n), sig, left=0, right=0)
    r = np.sqrt(dist ** 2 + (speed * u) ** 2)
    near = dist / r
    x = x * near ** 0.5 + apply(x, lp(1400)) * (1 - near ** 0.5)
    rush = sweep_filter(noise(n), 500 + 2600 * near, "bp", 0.9) * near ** 2.2 * 0.8
    edge = np.minimum(1, np.minimum(np.arange(n), np.arange(n)[::-1]) / 9600)
    x = (x * near ** 1.1 + rush) * edge
    a = (way * 0.85 * speed * u / r + 1) * np.pi / 4
    return np.array([x * np.cos(a), x * np.sin(a)]), at(beat) - centre


# ---------- score ----------

ROOTS = {8: 40, 12: 40, 16: 43, 20: 45, 24: 40, 28: 36, 32: 38, 36: 40, 40: 47}  # E E G A | E C D E B
HOOK = {  # (sixteenth, length, note)
    8: ((0, 3, 64), (3, 3, 67), (6, 2, 69), (8, 5, 71)),
    12: ((0, 3, 74), (3, 3, 71), (6, 2, 69), (8, 3, 67), (12, 3, 69)),
    16: ((0, 3, 67), (3, 3, 71), (6, 2, 74), (8, 5, 74)),
    20: ((0, 3, 76), (3, 3, 74), (6, 2, 71), (8, 6, 69)),
    24: ((0, 3, 76), (3, 3, 74), (6, 2, 71), (8, 3, 76), (11, 4, 79)),
    28: ((0, 3, 79), (3, 3, 76), (6, 2, 74), (8, 6, 72)),
    32: ((0, 3, 74), (3, 3, 76), (6, 2, 78), (8, 3, 74), (12, 3, 78)),
    36: ((0, 3, 76), (3, 3, 79), (6, 2, 81), (8, 7, 83)),
    40: ((0, 2, 83), (3, 2, 83), (6, 2, 83), (8, 2, 81), (10, 2, 78), (12, 3, 75))}


def drums():
    kick, snare, hats, crash = bus(), bus(), bus(), bus()
    k, s = make_kick(), make_snare()
    closed, opened = [make_hat(0.022) for _ in range(4)], make_hat(0.075)
    hits = []
    for bar in range(8, 44, 4):
        hard = bar >= 24
        steps = (0, 3, 4, 6, 8, 11, 12, 14) if hard else (0, 3, 8, 10) + ((14,) if bar % 8 else ())
        for q in steps:
            if bar == 40 and q >= 8 and q % 4:
                continue
            hits.append(bar + q / 4)
            put(kick, k, at(bar + q / 4), 1.0 if q % 4 == 0 else 0.8)
        for q in (4, 12):
            put(snare, s, at(bar + q / 4))
        for q in ((7, 15) if hard else (15,)):
            put(snare, s, at(bar + q / 4), 0.28, 0.15)
        for q in range(16):
            vol = (1.0, 0.45, 0.75, 0.5)[q % 4] * RNG.uniform(0.85, 1.1)
            put(hats, closed[q % 4], at(bar + q / 4), vol, 0.35 if q % 2 else -0.25)
            if q % 4 == 2:
                put(hats, opened, at(bar + q / 4), 0.8 if hard else 0.45, -0.1)
        if bar in (20, 40):  # fills into beat 24 and beat 44
            count = 16 if bar == 40 else 8
            for i in range(count):
                put(snare, s, at(bar + 2 + 2 * i / count), 0.3 + 0.6 * i / count, 0.3 * (-1) ** i)
            for i, m in enumerate((52, 52, 48, 48, 45, 45, 41, 41)):
                put(kick, make_tom(m), at(bar + 2 + i / 4), 0.55, -0.6 + 0.17 * i)
    for b in (8, 16, 24, 28, 32, 36, 40):
        put(crash, make_crash(0.55), at(b), 1.0 if b in (8, 24) else 0.65)
    put(crash, make_crash(1.1), at(48), 1.2)
    put(kick, make_kick(True), at(48), 1.1)
    duck = np.ones(N)  # everything tonal dips under each kick
    dip = 1 - 0.62 * np.exp(-(secs(0.3) / 0.085) ** 1.5)
    for b in hits + [48]:
        i = at(b)
        duck[i:i + len(dip)] = np.minimum(duck[i:i + len(dip)], dip)
    return kick, snare, hats, crash, duck


def bass():
    line, gate = np.full(N, hz(28)), np.zeros(N)
    t = np.arange(at(0.25) + 1) / SR
    shape = np.minimum(1, t / 0.002) * np.minimum(1, (t[-1] - t) / 0.008) * (0.65 + 0.35 * np.exp(-t / 0.05))
    for bar, root in ROOTS.items():
        low = root - 12 if root - 12 >= 28 else root
        for q in range(16):
            i = at(bar + q / 4)
            j = i + len(t)
            line[i:j] = hz(low + (12 if q in ((7, 15) if bar < 24 else (3, 7, 11, 14)) else 0))
            gate[i:j] = np.maximum(gate[i:j], shape * (1 if q % 4 == 0 else 0.82))
    i = at(48)
    t = np.arange(N - i) / SR
    line[i:] = hz(28)
    gate[i:] = np.minimum(1, t / 0.002) * np.exp(-t / 0.75)
    ph = np.cumsum(line) / SR
    x = sum(saw(ph * (1 + d), line / SR) for d in (-0.004, 0.0, 0.005)) / 3
    x = apply(x, lp(1800)) * gate
    dirt = apply(drive(x, 5.0, 0.2), chain(hp(85), lp(2600), peak(750, 1.0, 4)))
    return np.array([dirt * 0.55 + np.sin(2 * np.pi * ph) * gate * 0.6] * 2)


def guitars():
    """Two takes, left and right: muted sixteenths with open power chords on the accents."""
    out = bus()
    for side in range(2):
        x = np.zeros(N)
        for bar, root in ROOTS.items():
            accents = (0, 3, 6, 8, 11, 14) if bar >= 24 else (0, 6, 10)
            q = 0
            while q < 16:
                ring = q in accents
                steps = 2 if ring else 1
                for m in ((root, root + 7, root + 12) if ring else (root, root + 7)):
                    s = string(m, steps / 4 * SPB + 0.02, not ring, side + 1)
                    i = at(bar + q / 4)
                    x[i:i + len(s)] += s * (1.0 if ring else 0.8)
                q += steps
        for m in (40, 47, 52, 59):
            s = string(m, 2.9, False, side + 1) * np.exp(-secs(2.9) / 1.1)
            x[at(48):at(48) + len(s)] += s
        amp = drive(apply(x, chain(hp(130), peak(900, 0.8, 5))), 3.2, 0.1)
        out[side] = apply(amp, chain(hp(95), lp(4300, 4), peak(420, 1.0, -3), peak(2100, 1.2, 2)))
    out[:, at(48):] *= np.exp(-np.arange(N - at(48)) / SR / 1.2)
    return out


def brasses():
    out = bus()
    for bar, notes in HOOK.items():
        for q, n, m in notes:
            d = n / 4 * SPB - 0.05
            i = at(bar + q / 4)
            put(out, brass(m, d), i)
            put(out, brass(m - 12, d, 0.8), i, 0.8)
            if bar >= 24:
                put(out, brass(m - 5, d, 0.8), i, 0.5)
    for m, g in ((40, 1.0), (52, 1.0), (59, 0.8), (64, 0.9), (71, 0.6), (76, 0.5)):
        b = brass(m, 2.3, 1.2)
        put(out, b * np.exp(-np.arange(b.shape[1]) / SR / 0.8), at(48), g)
    return out


def riser(b0, b1):
    n = at(b1) - at(b0)
    u = np.arange(n) / n
    out = []
    for side in range(2):
        hiss = sweep_filter(noise(n), 300 * 22 ** u, "bp", 0.6) * 2
        tone = sum(saw(np.cumsum(f * 4 ** u) / SR, f * 4 ** u / SR) for f in (82.4, 83.3 + side, 123.6))
        flutter = 1 + 0.6 * np.sin(2 * np.pi * np.cumsum(4 + 14 * u) / SR)
        out.append((hiss + 0.22 * apply(tone, lp(2600)) * flutter) * u ** 2.2)
    return np.array(out)


def fire_up():
    """Drone, starter motor, first firing, two blips and a last pull up to beat 8."""
    drone, motor, eng = bus(), bus(), bus()
    n = at(8)
    t = np.arange(n) / SR
    for side in range(2):
        x = sum(np.sin(2 * np.pi * f * t + side) * g
                for f, g in ((41.2, 1), (41.7 + 0.2 * side, 0.9), (82.6, 0.45), (123.4, 0.16)))
        x += 0.5 * apply(noise(n), bp(160, 1.5))
        drone[side, :n] = x * np.minimum(1, t / 0.5) * (0.55 + 0.45 * t / t[-1])
    # starter: geared whine that sags on every compression stroke
    a = at(0.5)
    m = at(2.5) - a
    ts = np.arange(m) / SR
    sag = np.sin(2 * np.pi * np.cumsum(12.5 + 2.5 * ts / ts[-1]) / SR)
    pitch = np.maximum(560 * (1 - np.exp(-ts / 0.05)) * (1 + 0.09 * sag), 20)
    ph = np.cumsum(pitch) / SR
    whine = saw(ph, pitch / SR) + 0.5 * saw(ph * 2.51, pitch * 2.51 / SR)
    x = apply(whine, chain(hp(250), lp(2600))) * (0.75 + 0.25 * sag) + apply(noise(m), bp(240, 1)) * (1 + sag) * 1.3
    x *= np.minimum(1, ts / 0.004) * np.minimum(1, (ts[-1] - ts) / 0.05)
    clack = secs(0.08)
    x[:len(clack)] += 3 * apply(noise(len(clack)), bp(1300, 1.2)) * np.exp(-clack / 0.008)
    put(motor, x, a, 1.0, -0.1)
    # engine: (beat, rpm) and (beat, load)
    s = at(2.5)
    revs = [(2.5, 250), (2.72, 2100), (3.2, 1250), (3.95, 950), (4.0, 1000), (4.4, 4900), (4.6, 4300), (5.3, 1500),
            (5.48, 1350), (5.9, 5900), (6.1, 5200), (6.6, 2300), (6.75, 2300), (7.85, 6900), (8, 6900)]
    foot = [(2.5, 1), (2.72, 1), (2.85, 0.25), (3.95, 0.2), (4.0, 1), (4.4, 1), (4.48, 0.1), (5.45, 0.15), (5.5, 1),
            (5.9, 1), (5.98, 0.1), (6.6, 0.2), (6.7, 1), (8, 1)]
    beats = np.arange(s, n) / SR / SPB
    load = np.interp(beats, *zip(*foot))
    e = engine(np.interp(beats, *zip(*revs)), load, V8) * (0.35 + 0.65 * load)
    for start, count in ((4.55, 5), (6.05, 7)):  # crackle on the overrun
        for _ in range(count):
            i = at(start + RNG.uniform(0, 0.6)) - s
            p = secs(0.05)
            e[i:i + len(p)] += 0.9 * RNG.uniform(0.4, 1) * apply(noise(len(p)), bp(700, 0.8)) * np.exp(-p / 0.007)
    put(eng, e, s)
    return drone, motor, eng


def groove_engines():
    """Engines under the music, and the pass-bys of the pack."""
    under, passes = bus(), bus()
    rpm, load = gears(at(24) - at(8), 5600, 8300, [1.3, 2.9, 4.8], 4200)
    put(under, engine(rpm, load, FLAT6) * (0.5 + 0.5 * load), at(8), 0.8, 0.25)
    for det, pan in ((1.0, -0.7), (1.027, 0.7)):
        rpm, load = gears(at(44) - at(24), 6900 * det, 8400 * det, [2.4 * det, 5.2 * det], 6200)
        put(under, engine(rpm, load, V8), at(24), 0.6, pan)
    cars = ((0.0, 1.0, 5.0, 7900), (0.55, 0.5, 7.5, 8150), (0.95, 0.42, 9.0, 7700))  # beats late, gain, metres, rpm
    for j, b in enumerate(PASS_BEATS):
        for late, g, dist, revs in cars[:(2, 2, 3)[j]]:
            m = int(3.2 * SR)
            x = engine(np.full(m, float(revs)), np.ones(m), V8)
            y, i = pass_by(x, b + late, 72.0, dist, -1 if j % 2 else 1)
            put(passes, y, i, g)
    return under, passes


def lake(band):
    """Beat 44: wind and a free-revving engine. Beat 45: splash. Then under water, with bubbles."""
    out, bub = bus(), bus()
    a, hit, end = at(44), at(45), at(48)
    n = hit - a
    u = np.arange(n) / n
    edge = np.minimum(1, np.arange(n) / 2400) * np.minimum(1, np.arange(n)[::-1] / 480)
    put(out, sweep_filter(noise(n), 1400 - 800 * u, "bp", 0.5) * edge, a, 0.20, -0.3)
    put(out, engine(8200 - 1500 * u, np.full(n, 0.35), V8) * edge, a, 0.10, 0.1)
    m = end - hit
    t = np.arange(m) / SR
    slap = np.sin(2 * np.pi * np.cumsum(72 + 170 * np.exp(-t / 0.04)) / SR) * np.exp(-t / 0.11)
    for side in range(2):
        spray = noise(m) * (1.3 * np.exp(-t / 0.018) + 0.55 * np.exp(-t / 0.2) +
                            0.5 * np.exp(-0.5 * ((t - 0.26) / 0.1) ** 2))
        x = apply(spray, chain(hp(220), lp(5200))) * 0.9
        p = secs(0.02)
        for _ in range(150):  # drops falling back
            i = int(RNG.gamma(3.0, 0.13) * SR)
            if i + len(p) < m:
                ring = np.sin(2 * np.pi * RNG.uniform(900, 3800) * p * (1 + 8 * p)) * np.exp(-p / 0.004)
                x[i:i + len(p)] += ring * RNG.uniform(0.03, 0.22)
        x += 1.1 * slap + 1.6 * apply(noise(m), lp(500)) * np.exp(-t / 0.07)
        deep = apply(noise(m), lp(260)) * np.clip((t - 0.2) / 0.3, 0, 1) * (1 + 0.5 * np.sin(2 * np.pi * 1.7 * t + side))
        out[side, hit:end] += np.tanh(x) + 0.8 * deep
    # the engine coughs and dies; the band plays on above the surface
    cough = engine(np.linspace(2600, 500, m), np.ones(m), V8) * np.exp(-t / 0.45)
    put(out, apply(cough * (0.6 + 0.4 * np.sign(np.sin(2 * np.pi * 7 * t))), lp(400)), hit, 0.5)
    out[:, hit:end] += apply_stereo(band[:, :m], lp(420, 4)) * 0.9 * np.clip((t - 0.25) / 0.2, 0, 1)
    fc = np.interp(t / SPB, [0, 0.5, 1.0, 3.0], [16000, 12000, 520, 380])
    mix = np.clip((t - 0.08) / 0.05, 0, 1)  # the first instant stays dry, so the hit is sharp
    for side in range(2):
        dry = out[side, hit:end].copy()
        out[side, hit:end] = sweep_filter(dry, fc, "lp") * mix + dry * (1 - mix)
    # bubbles: small ringing cavities, pitch rising on the way up; the first is the car's own big gulp
    for i, w in enumerate([0.30] + sorted(RNG.uniform(0.42, 1.12, 34))):
        f = RNG.uniform(260, 1150) if i else 190
        tau = 12.0 / f + 0.012 if i else 0.10
        p = secs(tau * 5)
        x = np.sin(2 * np.pi * np.cumsum(f * (1 + (1.6 if i else 0.9) * p / (tau * 5))) / SR)
        x *= np.exp(-p / tau) * np.minimum(1, p / 0.003)
        put(bub, x, hit + int(w * SR), RNG.uniform(0.15, 0.6) if i else 1.0, RNG.uniform(-0.7, 0.7))
    for b in (out, bub):  # 40 ms of nothing before the title
        b[:, end - 4800:end] *= np.clip((np.arange(4800)[::-1] - 1920) / 2880, 0, 1)
        b[:, end:] = 0
    return out, bub


def idle():
    out = bus()
    s = at(49)
    t = np.arange(N - s) / SR
    x = engine(820 + 25 * np.sin(2 * np.pi * 0.9 * t), np.full(N - s, 0.3), V8)
    put(out, x * np.clip(t / 1.2, 0, 1) * np.clip((t[-1] - t) / 0.9, 0, 1), s)
    return out


def room(send, length=0.5):
    t = np.arange(int(1.55 * SR)) / SR
    out = []
    for c in send:
        ir = apply(noise(len(t)), chain(hp(220), lp(4800))) * np.exp(-t / (length / 2.2)) * (t > 0.011)
        ir /= np.sqrt(np.sum(ir ** 2))
        out.append(np.fft.irfft(np.fft.rfft(c, PAD) * np.fft.rfft(ir, PAD), PAD)[:N])
    return np.array(out)


# ---------- mix and master ----------

def gate_env(*parts):
    """1 inside the given beat ranges, 0 outside, with a 4 ms fade that ends on the closing beat."""
    g = np.zeros(N)
    for a, b in parts:
        i, j = at(a), at(b)
        g[i:j] = 1
        g[j - 192:j] = np.linspace(1, 0, 192)
    return g


def build():
    """All stems, levelled, as a dict of stereo arrays."""
    kick, snare, hats, crash, duck = drums()
    music, intro = gate_env((8, 44), (48, 56)), gate_env((0, 7.86))
    st = dict(kick=level(kick, -18.0), snare=level(snare, -19.5), hats=level(hats, -30.0), crash=level(crash, -29.0),
              bass=level(bass() * duck, -19.0), guitar=level(guitars() * (0.35 + 0.65 * duck), -20.5),
              brass=level(brasses() * (0.5 + 0.5 * duck), -20.0))
    hits = bus()
    for b, size, g in ((8, 1.15, 1.0), (16, 0.6, 0.4), (24, 0.9, 0.75), (32, 0.6, 0.4), (40, 0.6, 0.5), (48, 1.35, 1.25)):
        put(hits, make_impact(size), at(b), g)
    st["impact"] = level(apply_stereo(hits, peak(44, 0.6, -7)), -17.0)
    for k, g in (("brass", 1.7), ("guitar", 1.8), ("bass", 0.7)):  # the title chord must carry on small speakers
        st[k][:, at(48):] *= g
    under, passes = groove_engines()
    st["engines"] = level(under * (0.6 + 0.4 * duck), -27.0)
    st["pass_by"] = level(passes, -17.5)
    up = bus()
    for b0, b1, g in ((4, 8, 1.0), (22, 24, 0.7), (40, 44, 1.0)):
        put(up, riser(b0, b1), at(b0), g)
    st["riser"] = level(up, -24.0)
    for k in st:
        st[k] = st[k] * (music + intro if k == "riser" else music)
        if k != "impact":
            st[k][:, at(8) + SR // 4:at(24)] *= db(-1.8)  # leaves groove B somewhere to go
            st[k][:, at(8):at(8) + SR // 4] *= db(np.linspace(0, -1.8, SR // 4))
    # the pack pushes the band back as it goes by
    near = np.convolve(np.abs(st["pass_by"]).sum(0)[::48], np.hanning(120) / 60, "same")
    push = 1 - 0.38 * np.interp(np.arange(N) / 48, np.arange(len(near)), near / near.max())
    for k in ("guitar", "brass", "bass"):
        st[k] *= push
    send = 0.5 * st["snare"] + 0.55 * st["brass"] + 0.25 * st["guitar"] + 0.35 * st["impact"] + 0.2 * st["pass_by"]
    st["room"] = room(send) * 0.55 * music
    drone, motor, eng = fire_up()
    st["drone"] = level(drone, -38.0) * intro
    st["starter"] = level(motor, -28.0) * intro
    eng = level(eng, -23.5) * intro
    st["fire_up"] = eng + room(eng + st["starter"], 0.35) * 0.18 * intro
    band = sum(st[k] for k in ("kick", "snare", "bass", "guitar", "brass"))
    wet, bub = lake(band[:, at(24):at(28)])
    st["lake"], st["bubbles"] = level(wet, -16.5), level(bub, -23.0)
    st["idle"] = level(idle(), -30.0)
    return st


def true_peak(x):
    """Per-sample peak of both channels at four times the sample rate."""
    return np.max([np.abs(np.fft.irfft(np.fft.rfft(c, PAD), 4 * PAD) * 4).reshape(PAD, 4).max(1) for c in x], axis=0)[:N]


def limit(x, ceiling):
    """Look-ahead true-peak limiter, both channels together."""
    ahead, hold = 96, 1440
    need = np.concatenate([np.ones(hold), np.maximum(true_peak(x) / ceiling, 1.0), np.ones(ahead)])
    have = 1
    while have < ahead + hold:  # running maximum over [-hold, +ahead)
        s = min(have, ahead + hold - have)
        need[:-s] = np.maximum(need[:-s], need[s:])
        have += s
    inv = 1 / need[:N]
    k = np.hanning(ahead + 2)[1:-1]
    return x * np.convolve(np.concatenate([np.full(ahead - 1, inv[0]), inv]), k / k.sum(), "valid")


def master(st):
    x = apply_stereo(sum(st.values()), chain(hp(30), lp(17000)))
    mid, side = (x[0] + x[1]) / 2, apply((x[0] - x[1]) / 2, hp(130))  # keep the lows in the middle
    x = np.array([mid + side, mid - side])
    # bus compressor: 10 ms up, 150 ms down, 2:1 above the threshold
    env = np.sqrt(np.maximum(np.mean(x ** 2, 0).reshape(-1, 48).mean(1), 1e-12))
    thr, g, s = db(-15), np.ones(len(env)), 0.0
    for i, e in enumerate(env):
        want = max(0.0, 0.5 * np.log(e / thr))
        s += (want - s) * (0.1 if want > s else 0.0067)
        g[i] = np.exp(-s)
    x = x * np.interp(np.arange(N), np.arange(len(g)) * 48 + 24, g)
    fade = np.ones(N)
    fade[-int(0.3 * SR):] = np.cos(np.linspace(0, np.pi / 2, int(0.3 * SR))) ** 2
    x = x * fade
    gain = TARGET_LUFS - loudness(x)
    for _ in range(6):
        y = limit(np.array([drive(c * db(gain), 0.5) * 2 for c in x]), db(PEAK_DB))
        err = TARGET_LUFS - loudness(y)
        if abs(err) < 0.05:
            break
        gain += err
    return y * fade ** 0.5, fade


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: python make_sound.py out.wav")
    y, fade = master(build())
    # The lake (beats 44 to 48) is no longer in the film: the riser now lands on the title.
    keep = np.r_[0:at(44), at(48):N]
    y, fade = y[:, keep], fade[keep]
    dither = (RNG.random(y.shape) - RNG.random(y.shape)) * fade
    pcm = np.clip(np.round(y * 32767 + dither), -32767, 32767).astype("<i2")
    with wave.open(sys.argv[1], "wb") as f:
        f.setnchannels(2)
        f.setsampwidth(2)
        f.setframerate(SR)
        f.writeframes(pcm.T.tobytes())
    print(f"{sys.argv[1]}: {y.shape[1] / SR:.3f} s, {loudness(y):.1f} LUFS, peak {20 * np.log10(true_peak(y).max()):.2f} dBTP")


if __name__ == "__main__":
    main()

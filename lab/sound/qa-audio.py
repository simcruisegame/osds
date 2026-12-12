# Listening QA for a recorded drive (preflight -RecordAudio: drive-audio.wav): what a person would
# notice, as numbers, and a spectrogram to look at.
#   python lab/sound/qa-audio.py <drive-audio.wav> [out.png]
# Prints, for the whole drive and per 5 s: level (RMS dBFS), peak and clipped samples, crest factor,
# the share of the sound above 4 kHz (hiss, harsh wind) and 2-4 kHz (harshness), the L/R correlation,
# and how smoothly the engine's main line moves (steps: the pitch jumping between frames).
import sys, wave
import numpy as np

w = wave.open(sys.argv[1])
ch, rate, n = w.getnchannels(), w.getframerate(), w.getnframes()
raw = w.readframes(n)
x = (np.frombuffer(raw, np.int16).astype(float) / 32768.0) if w.getsampwidth() == 2 else (np.frombuffer(raw, np.int32).astype(float) / 2**31)
x = x.reshape(-1, ch)
mono = x.mean(axis=1)

def db(v): return 20 * np.log10(max(v, 1e-9))

def bands(seg):
    sp = np.abs(np.fft.rfft(seg * np.hanning(len(seg)))) ** 2
    fr = np.fft.rfftfreq(len(seg), 1 / rate)
    tot = sp[fr > 20].sum() + 1e-20
    return {k: 10 * np.log10(sp[(fr >= a) & (fr < b)].sum() / tot + 1e-12) for k, (a, b) in
            {'<200': (20, 200), '200-1k': (200, 1000), '1-2k': (1000, 2000), '2-4k': (2000, 4000), '>4k': (4000, rate / 2)}.items()}

def summary(seg, stereo):
    rms = np.sqrt(np.mean(seg ** 2))
    peak = np.abs(stereo).max()
    clip = int((np.abs(stereo) > 0.99).sum())
    corr = np.corrcoef(stereo[:, 0], stereo[:, 1])[0, 1] if ch == 2 and stereo[:, 0].std() > 0 else 1.0
    b = bands(seg)
    return f"rms {db(rms):6.1f} dBFS  peak {peak:.2f}  clipped {clip:5d}  crest {db(peak / max(rms, 1e-9)):5.1f} dB  " \
           f"<200 {b['<200']:5.1f} 200-1k {b['200-1k']:5.1f} 1-2k {b['1-2k']:5.1f} 2-4k {b['2-4k']:5.1f} >4k {b['>4k']:5.1f} dB  L/R {corr:.2f}"

print(f"{sys.argv[1]}: {n / rate:.1f} s, {ch} ch, {rate} Hz")
print('whole  ', summary(mono, x))
step = 5 * rate
for s in range(0, len(mono) - step // 2, step):
    print(f"{s / rate:5.0f} s", summary(mono[s:s + step], x[s:s + step]))

# The engine's strongest line below 400 Hz every 50 ms: how often it jumps more than 4 % at once.
# A rough screen only: the strongest peak hops between orders and road noise when the engine is quiet
# (coasting, braking, town) and gear changes count too. For the real smoothness, track the firing
# order within +-15 % of the telemetry rpm in a full-throttle pull and take its deviation from a
# 0.25 s moving average (about 10 cents RMS in December 2026, the 2.x voice 13-15).
hop = int(0.05 * rate); win = int(0.2 * rate)
f0 = []
for s in range(0, len(mono) - win, hop):
    seg = mono[s:s + win] * np.hanning(win)
    sp = np.abs(np.fft.rfft(seg, 8 * win)); fr = np.fft.rfftfreq(8 * win, 1 / rate)
    m = (fr > 30) & (fr < 400)
    f0.append(fr[m][np.argmax(sp[m])] if sp[m].max() > 1e-6 else 0)
f0 = np.array(f0)
ok = (f0[1:] > 0) & (f0[:-1] > 0)
rel = np.abs(np.diff(f0))[ok] / np.maximum(f0[:-1][ok], 1)
print(f"engine line: {len(f0)} steps of 50 ms, jumps over 4 %: {(rel > 0.04).sum()} ({100 * np.mean(rel > 0.04):.0f} %)")

if len(sys.argv) > 2:
    import subprocess
    subprocess.run(['ffmpeg', '-loglevel', 'error', '-y', '-i', sys.argv[1], '-lavfi',
                    'showspectrumpic=s=1400x600:scale=log:fscale=lin:legend=1:stop=10000', sys.argv[2]], check=False)

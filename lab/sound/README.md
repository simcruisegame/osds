# Engine sound lab

A quick loop for the pulse-model engine voice (`FOsdsPulseEngineSynth`) without the editor.

## Files

- `render-engine.cpp`: builds the voice's source file into a small program. It renders a sweep (idle, a pull from 1500 to 6000 rpm, a lift, a pull, the limiter) or 1 s steady holds, outside and in the cabin, to 44.1 kHz WAV files: the dry voice (`-outside.wav`, `-cabin.wav`) and the same through the car's acoustics in stereo, as the game plays it (`-outside-st.wav`, `-cabin-st.wav`).
- `voice2spec.py`: turns a car's voice file (`data/sound/voices/<car>.json`) and car file into the renderer's spec.

## Use

From an "x64 Native Tools" prompt (Visual Studio 2022 Build Tools):

```bat
cl /nologo /O2 /EHsc /std:c++17 /I Source\OSDS\Public lab\sound\render-engine.cpp /Fe:render-engine.exe
python lab\sound\voice2spec.py data\sound\voices\nb2001.json data\cars\nb2001.json > nb2001.txt
render-engine nb2001.txt nb2001
render-engine nb2001.txt nb2001-steady steady 1248
ffmpeg -i nb2001-outside.wav -lavfi showspectrumpic=s=1200x500:scale=log:stop=8000 nb2001-outside.png
```

`steady <idle rpm>` holds the idle at that engine speed for 1 s, so its order levels can be compared with a reference (`data/sound/reference/<car>.json`).

## What the 2.0 voice did wrong (29 November 2026)

A spectrogram of the 2.0 voice shows perfectly clean harmonic lines that fan out in proportion to rpm. A real engine shows:

1. Harmonics that sweep through fixed bands: the pipes and muffler resonate at their own frequencies, which do not move with rpm. The 2.0 voice moved its whole harmonic table with rpm, like a recording played faster.
2. Noise between the harmonics: the gas jet behind each exhaust pulse is turbulent.
3. No two engine cycles alike: combustion varies from cycle to cycle (a few per cent at load, more at idle).
4. Mechanical sound: injector ticks (direct injection), valves seating and combustion knock through the block.

The 911 had no voice at all and played the generic inline four.

## Results

Order levels at idle against the reference recordings (median error, lower is better; `OSDS.Audio.CarVoices`):

| Car | Reference | 2.0 voice | Pulse model |
| --- | --- | --- | --- |
| Miata (nb2001) | TurboTheSergal exterior idle, CC BY 4.0, 1248 rpm | 6.7 dB | 3.6 dB |
| C8 (meridian_z) | 2001 C5 LS1 exterior idle, CC0, 705 rpm (same engine family) | 8.3 dB | 5.4 dB |

The Miata's pipe lengths and muffler were fitted to its reference with a random search over nine values (`fit.py`, 200 trials; `orders.py` and `lev.py` print order levels and loudness). All values stay in a real NB's range (header 0.5 m, pipe 2.6 m, tail 0.36 m). The C8's are estimates from the car's layout; its reference is a different car of the same engine family.

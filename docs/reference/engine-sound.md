# Engine sound

All the details. The short page with pictures: [engine-sound.md](../engine-sound.md).

How OSDS makes each car's engine sound, where the numbers come from, and how it is tested. Added in 2.2 (team 5).

## In short

- **Recorded loops when a car has them.** A car with a recording plays loops recorded at steady engine speeds, on throttle and off, inside and outside, blended by engine speed and load. This is how racing games do it.
- **A synthesized voice for every other car.** It now has the right layout for each car: inline four, 60-degree V6 or cross-plane V8. Each car also has its own exhaust colour.
- **A turbo** (spool whine, intake whoosh, the sigh or hiss when you lift) for Biggie and the Compact SUV.
- **The Electric Sedan's motor:** its magnetic whine and gear mesh, rising with speed and torque.
- **Volume rows** in Settings: Master, Engine and World.

No car ships with recorded loops yet. No licensed recording held steady engine speeds for one of our exact cars; see [what we found](#recordings). The first bank should be the owner's own roadster, made with [Recording your car](recording-your-car.md).

## The pulse model (3.0)

`FOsdsPulseEngineSynth` (`Source/OSDS/Private/Audio/OsdsPulseEngineSynth.cpp`) is the voice of the roadster, the Mid-Engine V8, Biggie and Danke. Each car's values are in `data/sound/voices/<car>.json`, which wins over `CarPresentation.json`. It does not play a harmonic table. It builds the sound from the engine's events:

- **Exhaust pulses.** Each cylinder's exhaust valve opens about 130 crank degrees after it fires. The pulse rises in about 0.12 ms (choked flow) and decays over about 25 crank degrees (0.5 to 3.5 ms). Its height follows the cylinder's pressure: about a quarter without fuel, full at full load.
- **No two cycles alike.** Each pulse varies a few per cent (more at light load and idle, more again without fuel), with a small timing jitter. Each cylinder also differs a little for good. Both are what give a real engine its half orders and its "life".
- **Pipes at fixed frequencies.** The pulses go through the header, the pipe to the muffler and the tailpipe. Each is a tube resonator at its quarter-wave frequencies, at the gas's speed of sound (it rises with exhaust temperature, so with load). The firing orders sweep through these fixed resonances. The 2.0 voice moved its whole spectrum with rpm, which is why it sounded like a recording played faster.
- **Muffler.** A chamber low-pass, a straight-through share (sports mufflers pass more), the packing's high-frequency loss, the chamber's comb, the shell's body resonance and the pipe's rasp.
- **Gas jet noise.** The turbulent jet behind each pulse is noise shaped by the same pipes.
- **Turbo.** A turbine in the exhaust smooths the pulses (Biggie and Danke are more muted than an atmospheric engine). The turbo's whine, whoosh and blow-off play on top as before.
- **Banks.** A V8 or flat six with each bank to its own side of the exhaust hears the two banks through two pipes, the farther one quieter and a little later. The flat six (firing order 1-6-2-4-3-5) alternates banks, so it has the 1.5 order under its firing order.
- **Intake.** Each intake stroke pulls a suction pulse through the runner, the plenum's Helmholtz resonance and the airbox. A nearly closed throttle at speed whistles faintly.
- **Mechanical sound.** Combustion knock through the block (with load and with speed), direct-injection ticks (the Mid-Engine V8, Biggie and Danke; the roadster has port injection) and the valves seating.
- **Cabin.** The cabin hears the exhaust through the body (an 800 Hz low-pass), the structure-borne boom at the firing order, the intake through the firewall (a 700 Hz low-pass) by the engine's distance from the ear, and the block (louder for the mid-engine car and the rear-engined Danke; the overrun ticks follow load). A two-bank engine is heard `cabin_near_share` near bank, the rest far bank (default 0.7; the mid-engine car 0.55 and Danke 0.6, the driver sits about between the banks). Outside, the far tip is late by `far_delay_ms`: at 1.0 ms it put the far bank about 156 degrees off at 6500 rpm, so the Mid-Engine V8's firing order cancelled and its 1.5 and 2.5 orders stood 12 dB over it; now 0.15 ms (Mid-Engine V8) and 0.1 ms (Danke). The Mid-Engine V8's idle burble comes from the combustion instead (lope 0.12, cylinder spread 0.2, cycle variation 0.08). Flow noise where the gas leaves the tip (`tip_jet`, 500 Hz-4 kHz, after the muffler, rising with load and (rpm/6000)^1.5) gives the full-load top end its rush (a published engine sound study); default 0.5, the Mid-Engine V8 0.2 and Danke 0.3. The intake's turbulence is 18 % of the pulse (enough that no two cycles match); at 25 % it made a wall of noise from 500 Hz to 6 kHz over the engine's orders in the cabin (the sound designer's review, December 2026).

| Car | Layout | Exhaust (estimates unless named) |
| --- | --- | --- |
| Roadster (nb1999, nb2001, nb2001_lowered) | inline four, 1-3-4-2 | 4-2-1 header 0.5 m, pipe 2.6 m, tail 0.36 m, stock muffler; fitted to the TurboTheSergal exterior idle |
| Mid-Engine V8 | cross-plane V8, 1-8-7-2-6-5-4-3 | short manifolds 0.7 m, pipe 1.4 m (mid engine), each bank to its own side, sports muffler; DI |
| Biggie | inline four turbo, 1-3-4-2 | manifold in the head 0.3 m into the turbo, a long 2.9 m pipe to the rear; DI |
| Danke | flat six twin turbo, 1-6-2-4-3-5 | each bank through its own turbo to its own side, pipe 1.0 m (rear engine); DI |

### The car's space

The voice is one dry signal. A real car is heard in a place, so the player's car plays it through `FOsdsCarAcoustics` (`Source/OSDS/Private/Audio/OsdsCarAcoustics.cpp`), in stereo. Traffic cars stay mono and Unreal places them in the world.

- **Outside.** The chase camera is about 6 m behind and 1.8 m up; the tailpipes are about 0.3 m up. The road's reflection travels 0.17 m further (0.5 ms later). Asphalt reflects much of it (gain 0.6, estimate; 0.85 made deep fixed notches at 1, 3 and 5 kHz), so the direct sound and the reflection make a comb with its first dip near 1 kHz. The level below about 300 Hz does not change.
- **In the cabin.** The first reflections at the driver's ears (left-hand drive): the driver's side glass (0.25 m, 1.5 ms), the headliner (0.3 m, soft), the windscreen (0.75 m, 4.4 ms), the rear bulkhead (0.9 m) and the passenger's side glass (1.15 m, 6.7 ms). Each is louder at the ear on its side. Then a short diffuse tail (four delay lines, RT60 about 70 ms; a car cabin is a small, heavily damped room). All distances and gains are estimates for a small car. The two ears correlate at about 0.9, and the cabin's loudness stays within about 2 dB of the dry voice.
- `osds.Audio.EngineSpace 0` turns it off (read when the car spawns). Tests: `OSDS.Audio.Acoustics.Outside` and `.Cabin`.

**Louder with revs.** Each exhaust pulse carries about the same gas at any speed (the cylinder's charge), but it leaves in a shorter time at higher revs, so the pulse's flow grows with rpm. The pulse height now follows (rpm / 3000)^0.7 from 1500 rpm up (0.35 before, which left the Mid-Engine V8 and Danke only 2 to 3 dB louder at 6000 rpm than at 1500: flat, like a recording sped up). In the lab, from 1500 to 6000 rpm at full load: roadster +12 dB, Biggie +11 dB, Danke +7 dB, Mid-Engine V8 +6 dB (estimates of the right size; no full-load recording of these cars to compare). Below 1500 rpm the old slope keeps the idle where it was fitted. On a turbo engine, past full boost the wastegate opens and more gas goes round the turbine, so the pulses are less smoothed at high load and revs.

**Headroom.** The pulse voice renders 8 dB under its file's `gain`, and the mixer gives the 8 dB back (`FOsdsEngineVoice::LevelTrim`). At the old level the loudest pulses ran into the output's soft limit (up to 3 dB off the peaks at full load), which made the sound flatter and buzzier. `OSDS.Audio.CarVoices` checks that full load peaks stay below 0.65.
The limiter's fuel cuts vary from cut to cut (about 14 Hz, plus or minus 18 %, and how long each cut lasts), as an ECU's cut does when it follows the engine speed. A fixed 14 Hz square sounded like a buzzer.
The lab renderer (`lab/sound/`) renders the voice without the editor, for spectrograms and order levels. It does not apply the game's 2.4 kHz cabin low-pass, so its cabin files are brighter than the game.

**Listening to a drive.** `-OsdsOldEngineVoice` on the game's command line plays the 2.x voice (no stereo space) for an A/B drive (`scripts\preflight.ps1 ... -ExtraArgs "-OsdsOldEngineVoice"`). `python lab/sound/qa-audio.py <recording.wav> [spectrogram.png]` prints a recorded drive's level, peak, clipping, band shares (under 200 Hz to over 4 kHz), left/right correlation and how often the engine's main line jumps more than 4 % in 50 ms (rpm moving in steps with slow frames). In December 2026 a recorded drive found a buzz in the turbo cars (the turbo's buffer kept the last block); `OSDS.Audio.CarVoices` now checks that every voice has the same level in 512-sample blocks as in one block.

## How the recorded voice plays

`FOsdsLoopBankVoice` (`Source/OSDS/Private/Audio/OsdsEngineVoice.cpp`):

- A bank is a folder `data/sound/engines/<name>/` with `bank.json` and one mono WAV per loop: its engine speed, its load (`on` or `off`) and its microphone (`cabin` or `exterior`). `scripts/engine-sound/cut_loops.py` writes it.
- Each loop is a whole number of engine cycles (720 crank degrees), so it repeats without a seam.
- At any engine speed, the two loops recorded nearest to it play together. Each is pitched by *engine rpm ÷ its own rpm*, so no loop is shifted further than to its neighbour. They crossfade at equal power along the logarithm of rpm.
- Every loop keeps running, pitched to the engine, even when silent. A loop that fades in is already in step.
- On-throttle and off-throttle sets crossfade by the delivered torque. The cabin and exterior sets crossfade over 50 ms when the camera changes.
- A missing set borrows another. An off-throttle set borrowed from the on set plays quieter and darker. A missing cabin set uses the exterior one through the cabin's low-pass filter.
- Over the rev limiter the fuel cut stutters at 14 Hz, as with the synth. A stall fades to silence.
- The loops play at 44.1 kHz. A bank that fails to load is logged, and the car plays its synth.

## The synthesized voices

`FOsdsInlineFourSynth` is the 2.0 voice, ported from the Godot game. It is still the inline four. In 2.2:

- `ConfigureEvenFiring` gives any evenly firing layout: 6 events per engine cycle for a V6, 8 for a V8. Each event sounds through its bank's pipe. A 60-degree V6 alternates banks, so it has energy at engine order 1.5 (rpm ÷ 40 Hz) below its firing order (rpm ÷ 20 Hz). That is the V6 growl.
- `FTone` gives each car its own muffler body resonance, pipe rasp and level, cam lope at idle, and cabin and exterior brightness. Its cylinder spread makes each cylinder's pulse a little different. Real engines have this variation, and it puts energy at every half order at idle. The 2.0 V8 voice had none. It was measured against the reference recordings and moved the Eighties V8 Coupe from 14.4 to 11.7 dB median error, and the Mid-Engine V8 from 10.9 to 8.3 dB.

| Car | Layout | Firing order and banks | Tone (all estimates) |
| --- | --- | --- | --- |
| Roadster (three) | inline four | 1-3-4-2 | the 2.0 voice, matched to the TurboTheSergal recordings |
| Biggie | inline four, turbo | 1-3-4-2 | body 200 Hz, rasp 2.2 kHz; spool from 1300 rpm |
| Compact SUV | inline four, turbo | 1-3-4-2 | quiet (rasp 0.4), dark cabin; spool from 1700 rpm |
| Family Minivan | 60° V6 | 1-4-2-5-3-6, banks alternate | quiet (rasp 0.5) |
| Sixties Convertible | cross-plane V8 | 1-5-4-2-6-3-7-8 | deep body 140 Hz, soft rasp, a little lope |
| Mid-Engine V8 | cross-plane V8 | 1-8-7-2-6-5-4-3 | bright: body 210 Hz, rasp 2.4 kHz at 1.4 |
| Eighties V8 Coupe | cross-plane V8 | 1-8-4-3-6-5-7-2 | muted: body 160 Hz, rasp 0.6, darker |
| Electric Sedan | electric | 3 pole pairs, 54 slots | see below |

The V6 voice goes to the Family Minivan. (The large pickup and the large SUV left the game in December 2026.)

## Turbo

`FOsdsTurboSynth`:

- **Shaft speed** follows the boost that the pedal and engine speed ask for. There is none at idle; full boost comes from the car's `spool_rpm`. It rises over `lag_s` and falls more slowly.
- **Whine:** a tone at `whine_hz` × (0.2 + 0.8 × shaft speed), with a soft second harmonic. Its level rises with the square of shaft speed and with the pedal.
- **Whoosh:** band noise around 1.8 kHz with flow.
- **Lift-off:** closing the throttle on boost vents the charge. A stock recirculating valve gives a soft, dark sigh (900 Hz, 0.22 s). An atmospheric valve gives a bright hiss (2.6 kHz, 0.35 s). With no valve, the compressor surges in an 18 Hz flutter.
- It is quieter in the cabin (× 0.6). A twin turbo is about 2 dB louder.

## The Electric Sedan's motor

`FOsdsElectricMotorSynth` plays these orders of the motor shaft's rotation:

- the torque ripple at 6 × the electrical frequency (order 18 for 3 pole pairs), the classic motor whine,
- the electrical orders 6 and 36,
- the slot-pass order (54),
- the pinion's gear mesh (23 teeth, an estimate) and its second harmonic.

The gear mesh grows most with torque, in drive or in regeneration. Orders above 45 % of the sample rate are left out. The motor's speed comes from the wheels through the 9.04:1 reduction.

## Recordings

We searched Freesound for CC0 and CC BY recordings of each car (18 November 2026). We downloaded only the public preview files, which need no account. What exists:

- **Roadster:** idle only, inside and outside (TurboTheSergal, CC BY 4.0). The car's year and exhaust are unknown.
- **A small hatchback, 2019:** a 54-second contact-microphone drive (TheLittleCrow, CC0). It is clean, but it picks up the engine block, not the exhaust. Tracking its engine speed through gear changes jumped past the 6500 rpm redline, so loops cut from it would be wrong. We did not ship them.
- **2001 V8 sports car and a 1974 V8 coupe:** idle and blips from the same engine families as the Mid-Engine V8 and the Eighties V8 Coupe (CC0). These are useful as references, but not as loops.
- **Turbo blow-off:** a drive-by (CC0).
- **Nothing usable** for the Family Minivan, the Compact SUV or the Electric Sedan's motor.

Racing-game loops need steady engine speeds from idle to the redline. None of these recordings has them. So no car ships with loops yet. The recordings serve as references (order levels in `data/sound/reference/`) and for listening. The owner's own roadster recordings are the first real bank; see [Recording your car](recording-your-car.md).

## Birds, insects and leaves (4.3)

`FOsdsNatureSynth` (`Source/OSDS/Private/Audio/OsdsNatureSynth.cpp`) makes the countryside by code: up to 12 callers sit at points beside the road and the car drives past them.

- **Who calls.** Northern cardinal, American robin, red-winged blackbird and mourning dove by day; fall field cricket, snowy tree cricket and common true katydid on warm nights; spring peepers near fresh water in spring. A light wind in the leaves follows the weather's wind.
- **When.** Birds peak round sunrise, few call at midday, fewer in winter and rain, none at night. Crickets stop in the cold; the snowy tree cricket's chirps follow Dolbear's law.
- **Where.** The tile's buildings, climate, water and season decide: full in the country, a little softer in suburbs, faint in dense city blocks. With no tile or sky it is silent.
- **The car covers it.** 45 dB down at 100 km/h and more with engine speed (estimates); the cabin takes away treble and level: by the filter's numbers 9-11 dB from most callers, 14 from the katydid and 17 from the field cricket. They are best heard when stopped, from an outside view.
- Pitches come from published facts, named with their sources at the top of the `.cpp`; the rest is marked as an estimate.
- `osds.Audio.Nature 0` turns it off, with the recordings below. The World volume covers both.

### Recordings (4.4)

`FOsdsNaturePlayer` (`OsdsNatureRecordings.cpp`) adds 40 National Park Service recordings from `data/sound/nature/`. `rules.json` there says where, when, how loud and how far; `manifest.json` says where each file comes from and how we changed it.

- **Beds** (wind, rain, dawn chorus in the West, chorus frogs) lie all round the ear. At most three play, more only while they fade over.
- **Calls** sit at points beside the road, at most eight at once. Surf and streams sit at the nearest drawn shore or bank. A stream is heard when it is narrow and falls; a sea canal has no surf (estimates).
- **Thunder** comes only when the live weather reports it.
- **No doubling:** where a recorded robin, blackbird, cricket or wind plays, the code-made one does that much less (`synth.share`).
- **The car covers them** as above; rain and thunder lose half as many decibels.
- The files load once on a worker thread, about 21 MB in memory.

| Setting | What it does |
| --- | --- |
| `osds.Audio.NatureRecordings` | `1` on, `0` only the code-made sounds, `2` rare calls 20 times as often, for listening |
| `osds.Audio.NatureRecordingsDb` | Decibels added to all recordings, -40 to 12 |
| `OSDS.Env.Weather 1 5 1 90 4 10 1` | Rain with thunder, to test |

Still open: nobody has listened to the files, and the licence text of the two National Park Service pages is not saved.

## Tests

Run them with `scripts\check.ps1 -Filter OSDS.Audio`.

| Test | What it checks |
| --- | --- |
| `OSDS.Audio.InlineFour`, `CrossPlaneV8`, `Limiter`, `InlineFourSweep` | the 2.0 voice; these are unchanged |
| `OSDS.Audio.LoopBank` | Between two loops there is one firing line at rpm ÷ 30, not two. The sound gets louder with revs and with load. A 1000 to 6000 rpm sweep has no clicks. Borrowed sets work. A stall goes silent. |
| `OSDS.Audio.Turbo` | There is no boost off idle and the turbo spools at 4000 rpm. The whine is at the shaft's frequency. Lifting off makes a hiss. |
| `OSDS.Audio.ElectricMotor` | The order-18 whine and the gear mesh are present. It is louder pulling than coasting and rises with speed. |
| `OSDS.Audio.PulseEngine` | The pulse model: the firing line at rpm ÷ 30 stands 12 dB over the half orders; louder on throttle and with revs; one engine cycle is never a copy of the last (correlation under 0.995) but is the same engine (over 0.5); the flat six has the 1.5 order; a stall is silent; a sweep to the limiter stays finite and within ±0.94. |
| `OSDS.Audio.V6` | The firing frequency is rpm ÷ 20. Order 1.5 is present with alternating banks and absent with equal ones. |
| `OSDS.Audio.CarVoices` | **The spectrogram check for every car** (its voice file, else its CarPresentation entry). The same level in 512-sample blocks as in one block (no buffer kept from the last block). At 1500, 3000 and 4500 rpm, the firing line (rpm × events ÷ 120) stands 6 dB over the other half orders. Each step is louder than the one below. Throttle on is louder than off. Where `data/sound/reference/<car>.json` exists, the order levels are compared with the recording's (median error under its tolerance). |
| `OSDS.Audio.Nature.Spectrum`, `.Rules`, `.Masking` | Each caller stays in its band and is no steady tone; nothing clips; no birds at night, no crickets at 0 °C, the city quieter than the country; at 100 km/h at least 20 dB under the road noise in the cabin. |
| `OSDS.Audio.Nature.Recordings` | The rules give the levels of the 11 worked places in `rules.json`; at most three beds and eight calls; no clipping; silent at 160 km/h, without data and when switched off; a robin is not doubled. |
| `OSDS.Audio.Nature.Wav` (editor) | It writes 20 s of dawn in the country, midday in a suburb and a summer night, heard outside, to `Saved/Audio/nature-*.wav`, and dawn and the summer night again from the driver's seat (`-seat`, without the engine's own sound). |
| `OSDS.Audio.CarSweeps` (editor) | It writes every car's pull, lift and limiter, inside and outside, to `Saved/Audio/<car>-<view>.wav`. This is the A/B material. |

Results on 18 November 2026: every car passes. Median order-level errors against the references are 6.7 dB for the roadsters (exterior idle), 8.3 dB for the Mid-Engine V8 and 11.7 dB for the Eighties V8 Coupe. The roadster's cabin idle is 3.4 dB from its recording (`OSDS.Audio.InlineFour`). The family references (the 2001 V8 for the Mid-Engine V8, the 1974 V8 for the Eighties V8 Coupe) use a 12 dB tolerance. They are the same engine family, not the same car. The tolerance should drop to about 4 dB once each car has its own recording.

## Blind A/B for the owner

The 2.2 target: in a blind A/B, the owner picks the real engine less than 60 % of the time.

1. Run the editor tests once (`scripts\check.ps1 -Filter OSDS.Audio`) so `Saved/Audio/` has the game's renders.
2. Make ten pairs from a real recording and the game's render at the same engine speed. For example, the roadster at idle, outside:

   ```bash
   python scripts/engine-sound/ab_test.py make --real "Miata Start and Stop Exterior.wav:2:4.5" --game Saved/Audio/nb2001-outside.wav:0.3:1.4 --trials 10 --out ab-miata
   ```

3. Listen to each pair on headphones. Write A or B on its own line in `answers.txt` for the clip you think is real. Do not open `key.json`.
4. Score it:

   ```bash
   python scripts/engine-sound/ab_test.py score ab-miata answers.txt
   ```

The clips are levelled to the same loudness, so loudness gives no clue. Use the owner's own recordings as the "real" side when they exist; they are the fairest test. For now, expect the synth to fail this test above idle. Recorded loops are what will pass it.

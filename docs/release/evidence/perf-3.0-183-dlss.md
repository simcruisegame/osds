# #183: GPU baseline and DLSS Super Resolution (2026-12-01/02)

Machine: Lenovo 20URS08T00, NVIDIA GeForce RTX 2070 Super with Max-Q Design (8 GB), driver 621.14, on AC, Windows power mode "Best performance".

## Power state (read this first)

The Owner's brief says the laptop runs this GPU at 88 W. **This PC did not.** `nvidia-smi` reports Current Power Limit 30 W (requested and default 90 W), and in every sample above 85 % GPU use during all runs below (about 700 samples), `clocks_event_reasons.sw_power_cap` was Active. Draw averaged 28 W (max 31 W) and the SM clock 770-1000 MHz (peak 1800). The cap comes from the Lenovo firmware or Vantage thermal mode, a system setting that was not changed. Everything below is therefore a **28 W** measurement, the state of #141 ("power-capped runs are 2.6x slower"). To repeat it at another power state, run the game with `-game -windowed -ResX=1920 -ResY=1080 -ForceRes -OsdsDriveCapture -OsdsUtc=2026-11-11T17:00:00Z -OsdsNoLive -OsdsDrivePerf=medium,high,ultra -OsdsDrivePerfProfile "-ExecCmds=DisableAllScreenMessages,osds.Traffic.Cars 0"` through `scripts/editor.ps1`, plus `-OsdsBundledStart` (city), `-OsdsStart=40.56724,-96.5909` (rural, Princeton Road, NE) or `-OsdsStart=35.4792763,-83.9327265` (forest, US 129, TN), and `-OsdsUpscaler=tsr` for the "before".

Setup: 1920x1080 window, parked on the parking brake, no HUD, traffic 0, 10 s window after a 6 s settle, dynamic resolution as the game ships it (the frame guard; at 28 W it sat at its floor: Medium 50 %, High 63.75 %, Ultra 85 % of the output, read from the TSR pass). GPU ms is `RHIGetGPUFrameCycles`.

## Baseline: main 35ebd2ef (TSR on every preset; includes #188, #191, #195, #198, #199)

| Place | View | Medium GPU avg / p95 ms (fps) | High | Ultra |
|---|---|---|---|---|
| City (Ocean Drive) | seat | 31.7 / 37.7 (30.4) | 50.4 / 55.6 (19.3) | 84.9 / 87.7 (11.5) |
| City | chase | 27.8 / 29.5 (34.8) | 41.9 / 43.7 (23.3) | 63.3 / 66.0 (15.5) |
| Rural (Princeton Rd, NE) | seat | 24.4 / 27.1 (39.5) | 36.2 / 39.6 (26.8) | 64.6 / 66.7 (15.1) |
| Rural | chase | 22.1 / 24.1 (43.6) | 28.9 / 30.8 (33.6) | 47.6 / 49.4 (20.6) |
| Forest (US 129, TN) | seat | 25.8 / 29.1 (37.4) | 54.9 / 59.5 (17.8) | 82.6 / 88.0 (11.9) |
| Forest | chase | 27.2 / 34.2 (35.1) | 48.3 / 52.2 (20.3) | 64.6 / 68.8 (15.2) |

An earlier baseline on b084d239 (before #188, #191 and #198) gave City High seat 46.9 ms, Rural 40.7 and Forest 49.7 with the same method, so those changes added several ms at High.

## After: this branch (High = DLSS K at 58 %, the guard's floor 50 %; Medium and Ultra unchanged)

| Place | View | Medium | High | Ultra |
|---|---|---|---|---|
| City | seat | 32.0 / 37.7 (30.2) | **45.1 / 50.6 (21.5)**, -5.3 ms | 84.3 / 87.2 (11.6) |
| City | chase | 28.1 / 29.6 (34.5) | **37.8 / 39.5 (25.7)**, -4.1 ms | 62.7 / 64.4 (15.6) |
| Rural | seat | 23.9 / 26.7 (40.3) | **33.6 / 36.6 (28.8)**, -2.6 ms | 65.0 / 67.1 (15.1) |
| Rural | chase | 21.9 / 23.5 (44.0) | 29.3 / 31.1 (33.1), +0.4 ms | 47.3 / 49.3 (20.7) |
| Forest | seat | 25.7 / 28.8 (37.4) | **48.5 / 52.1 (20.1)**, -6.4 ms | 86.5 / 91.1 (11.4) |
| Forest | chase | 26.0 / 30.7 (36.8) | **44.3 / 46.6 (22.1)**, -4.1 ms | 66.1 / 70.5 (14.9) |

Medium and Ultra differences are noise (run to run about 1 ms, 3 ms at Ultra). The seat view at High, where the player spends the time, drops 5-12 %.

The DLSS pass (K, Turing, 28 W) takes about 8.1 ms at 50 % input (ProfileGPU, three places), of which the motion-vector shader is 0.14-0.19 ms; TSR's pass took 5.0-8.0 ms at its 63.75 % input. DLSS wins because it holds the picture at a smaller render size (50 % against 63.75 %: 40 % fewer pixels to light), not because the pass is cheaper.

## Fixed-resolution A/B at High (dynamic resolution off), GPU ms avg / p95, seat, parked

| Variant | City | Rural | Forest |
|---|---|---|---|
| TSR 100 % (native) | 75.5 / 81.2 | 65.3 / 68.9 | 77.1 / 82.1 |
| TSR 75 % (old High top) | 58.0 / 63.2 | 49.4 / 53.2 | 51.9 / 56.0 |
| TSR 63.75 % (what the guard held) | 47.3 / 52.5 | 38.8 / 42.6 | 43.4 / 47.6 |
| TSR 50 % | 39.4 / 44.7 | 30.6 / 34.3 | 33.9 / 38.1 |
| DLSS K, DLAA 100 % | 71.9 / 77.2 | 61.8 / 65.7 | 71.0 / 75.7 |
| DLSS K Quality 66.7 % | 51.5 / 56.8 | 42.7 / 46.1 | 47.5 / 51.1 |
| DLSS K Balanced 58 % | 47.2 / 52.4 | 38.5 / 42.1 | 42.2 / 45.9 |
| DLSS K Performance 50 % | 44.1 / 49.1 | 35.2 / 38.7 | 38.5 / 42.0 |
| DLSS M Performance 50 % | 46.7 / 51.7 | 37.8 / 41.8 | 42.9 / 47.3 |
| DLSS J Performance 50 % | 44.0 / 48.9 | 35.0 / 39.0 | 38.3 / 41.9 |
| DLSS L Performance 50 % | 50.3 / 55.8 | 41.6 / 45.6 | 47.0 / 51.5 |
| DLSS E (CNN) Quality 66.7 % | 45.8 / 51.0 | 36.7 / 40.3 | 42.0 / 46.2 |
| DLSS E (CNN) Performance 50 % | 38.6 / 43.7 | 29.7 / 33.4 | 32.9 / 36.6 |
| DLSS F (CNN) Performance 50 % | 38.8 / 44.0 | 29.9 / 33.9 | 32.9 / 36.8 |

(These ran on b084d239 plus the module, before #188/#191/#198; compare rows with each other, not with the tables above.)

Read: at the same render size the transformer presets cost more than TSR (K at 50 % is +4.7 ms in the city against TSR 50 %), the convolutional presets E and F cost less (E at 50 %: -0.8 ms). L (+10.8 ms) and M (+7.3 ms) are slower on Turing, as NVIDIA's guide says (they peak on RTX 40 and up); J equals K. E and F are marked deprecated in the SDK header and behave as the cheaper convolutional model here.

The picture decides: see [`docs/images/unreal/dlss-183/`](https://github.com/simcruisegame/osds/tree/v4.3.0/docs/images/unreal/dlss-183). TSR at 50 % and 63.75 % shows holes and shimmer in palm fronds and tree canopies that DLSS K at 50 % does not (the transformer reconstructs thin leaves); the convolutional preset E is smoother but visibly softer. PSNR against a native TSR frame is not a useful judge (the reference shares TSR's own look; DLSS scores 24-32 dB, TSR at other sizes 27-38 dB), so the frames were judged by eye. Clouds drift between captures, so sky differences in the strips are not DLSS.

K at 58 % costs the same as TSR at 63.75 % (47.2 against 47.3 ms in the city) with a cleaner picture; K at 50 % is 3.2-4.9 ms cheaper than TSR at 63.75 %. High therefore asks for 58 % and the guard's floor (50 %) is what a 28 W laptop sits at.

Other presets, city seat, GPU ms avg (same older build):

| Medium preset | ms | Ultra preset | ms |
|---|---|---|---|
| TSR 58 % | 33.5 | TSR 100 % | 100.5 |
| TSR 50 % | 31.3 | TSR 75 % | 72.3 |
| DLSS K 58 % | 38.6 | DLSS K, DLAA 100 % | 95.2 |
| DLSS K 50 % | 36.6 | DLSS K 66.7 % | 67.8 |
| DLSS E 50 % | 31.2 | DLSS K 58 % | 61.7 |

Medium keeps TSR (K costs 5 ms more there and E saves nothing). Ultra keeps TSR at 100 %: DLAA would save about 5 ms and clean the anti-aliasing, but it changes the look of every sign-off frame, which is the art director's call.

## At the Owner's current display (3440x1440, 2026-12-02), power the same 28 W

High, seat: city TSR 82.1 ms against DLSS K 58 % 69.4 ms (-15 %); rural 74.1 against 61.8; forest 88.0 against 67.6 (-23 %). At that size nothing above Low is near 30 fps at 28 W.

## Where the time goes (ProfileGPU, one frame after each window, mean of the three places, share of the profiled frame, baseline)

| | Medium | High | Ultra |
|---|---|---|---|
| Lumen (scene update, probe gather, reflections) | 18 % | 20 % | 27 % |
| Virtual shadow maps | 21 % | 13 % | 9 % |
| Base pass, prepass, velocity, Nanite | 14 % | 14 % | 14 % |
| Sky, volumetric clouds, fog | 12 % | 13 % | 16 % |
| Post and TSR | 14 % | 22 % | 18 % |
| Direct lighting, translucency, RT scene, other | 4 % | 6 % | 7 % |
| Rear-view mirror capture (a second scene render, every 2nd frame at High, 9-10 ms when it runs) | 0 | 3 % | 6 % |

One profiled frame per window is noisy, so read the shares, not the milliseconds.

## DLSS Ray Reconstruction on the Lumen shade: not done, and why

RR replaces the denoiser and the upscaler in one pass and needs, every frame, the noisy ray-traced colour plus diffuse albedo, specular albedo, normals with roughness, specular hit distance and specular motion vectors (DLSS-RR Integration Guide, section 3.4). Lumen does not produce those signals: its ray hits are gathered into screen probes and filtered by Lumen's own temporal and spatial denoisers before they reach the lighting, so there is no noisy per-pixel input to hand RR without engine changes. RR also does not support dynamic resolution (the frame guard here), and it costs several times the super-resolution pass (guide table 3: 4.4 ms at 1080p Performance on an RTX 3060, against about 1 ms for SR) before the 28 W cap. Not feasible on stock UE 5.8 for this ticket.

## Frame generation, Lumen Lite

Frame generation is out (RTX 20). "Evaluate Lumen Lite for High" (issue body) was not done here: the High seat frame is still 34-49 ms with DLSS, so it is the next lever; the profile puts Lumen at 20 % and virtual shadow maps at 13 % of the High frame.

# Neural graphics for OSDS 4.3 on an RTX 2070 (20 December 2026)

**[M]** = measured in our repo, **[S]** = stated by the source, **(estimate)** = my calculation. "90 W" and "30 W" are the laptop GPU's two power states.

## 1. The answer

1. No neural engine we can get today turns our frame into a photo on a 2070. The fastest open one takes 29.6 ms at 1080p on an RTX 4070 Super [S1], so about 130 ms on our card (estimate: 35.5 / 8.1 shader TFLOPS).
2. Make detail **offline** with AI materials, as 4.2 began. Spend GPU time per frame only on **light and color**.
3. The experiment: a tiny net sees a 256x144 copy of the frame and outputs a coarse grid of color changes. It cannot draw or move anything. About 0.7 ms (estimate).
4. Make room first: 67 % TSR plus medium Lumen took Ultra from 23.5 to 12.6 ms GPU [M1].
5. Color is our weak spot. Scores against real photos, out of 100: detail 69, color 28, tone 26, sky 22 [M2; 22 Nov build, so measure 4.2 again].

**Already there:** Real-ESRGAN on aerial photos (NNE, DirectML), AI wall and road wear, color look per climate (one class fitted), DLSS (source builds only, Owner rule), surface-id view, offline repaint and bake, a filter timing test. ADR 0010 allows a runtime net only after a cost test.

## 2. Ranked options (effort: S = settings or script, M = new module, L = engine work or big training)

| # | Option | Cost on our card | Stable? Invents things? | Licence and data | Effort |
|---|---|---|---|---|---|
| 1 | TSR 67 % + medium Lumen | **Saves 10.9 ms** [M1] | Check leaves, dark spots. No | Epic | S |
| 2 | Fitted color table (LUT) per climate, sky, hour | 0 ms, in the engine's own LUT [M3] | Yes, if blended slowly. No | Fit on CC0 / CC BY photos | S |
| 3 | Offline AI materials, facades | 0.02 ms, 34 MB per 200 m bake [M4] | Yes. Can invent: check by eye | SDXL (in use); FLUX.2 klein 4B, Apache 2.0, 13 GB VRAM [S2] | M |
| 4 | **Color-grid net** | 0.7 ms, under 10 MB (estimate) | Smoothed over time. Color only | Our weights and data | M |
| 5 | Net that picks a LUT per frame | Under 2 ms at 4K, Titan RTX (Turing) [S3] | One change per frame. No | Train our own | M |
| 6 | Small G-buffer filter | 2.4 ms at 540p, 7.9 ms at 1080p, 155 MB at 540p (estimate) [M5] | Flicker untested. Can smear | Our weights | M |
| 7 | Upscalers | DLSS K 1.16 ms on a 2080 Ti [S4], 8.1 ms in our game at 28 W [M6]. FSR, XeSS: no Turing figure found | Good. Little | FSR 3.1: MIT [S5]. FSR 4.1: AMD GPUs, binary [S6]. XeSS: binary [S7] | S-M |
| 8 | Neural textures | On load: saves disk only. On sample: RTX 40+ advised [S8] | Yes. No | NVIDIA, beta | L |
| 9 | Neural radiance cache; Ray Reconstruction | Cache: 2.6 ms on a 3090, plus a path tracer [S9]. RR needs signals Lumen lacks [M6] | Can lag. No | NVIDIA | L |
| 10 | Gaussian splats | 5.35 M splats: 5.6 ms on an RTX 2080, reduced size [S10] | Yes, but light is baked in | Needs a capture of every street | L |
| 11 | Full repaint (EPE, REGEN, HyPER-GAN) | 29.6 to 181 ms on a 4070 Super [S1] | One flow test. Teacher invents plants, gloss | **Flag:** GTA V, Cityscapes | L |
| 12 | Diffusion renderers; DLSS 5 | 31.5 fps on an H200, 16 GB [S11]; RTX 50 only [S12] | Improving. Can invent | No public DLSS 5 SDK [S13] | No |

**Running a net in UE 5.8.** `NNERuntimeORTDml` is already on and works on Turing, but DirectML now gets fixes only [S14]. UE's own HLSL runtime is experimental. TensorRT for RTX supports Turing (3.8 against 5.7 ms on an RTX 5090) but its post-process path needs an engine build [S15]. Shader Model 6.10 matrix math went retail on 2 December for all RTX GPUs, with a developer driver [S16]; it needs Agility SDK 1.621 and UE 5.8 ships 1.618.5. So test with DirectML and ship plain HLSL compute: no extra DLL or driver, and it runs on AMD.

## 3. Recommended design: "bake the detail, grade the light"

**Offline:** AI materials and facades per surface type. Color only, no baked shadows. Never touch road paint, signs or text.

**Each frame, after the upscaler:** (1) shrink color, depth, normal and surface class to 256x144; (2) add climate, sun height, cloud and season; (3) run 6 small conv layers (114k weights, 0.21 GFLOP, estimate); (4) output a 32x18x8 grid of 3x4 color matrices, blended with past grids and reset on a camera cut; (5) apply at full size, with a strength limit. Paint, signs, lights and glass are masked to "no change".

| 1080p Ultra, 90 W | GPU ms |
|---|---|
| Frame at TSR 67 % + medium Lumen | 12.6 [M1; 6 Dec, before the 4.2 street art] |
| New baked materials | 0.3 (estimate) |
| Grid net: shrink 0.1, net 0.4, apply 0.2 | 0.7 (estimate; the math alone is 0.1 ms at our 2.5 GFLOP/ms [M5], the rest is pass overhead) |
| **Total, and room left to 16.7 ms (60 fps)** | **13.6, with 3.1 left** |

At 30 W, Ultra took 75 ms against 23.9 ms at 90 W [M7]. This plan does not give 30 fps at 30 W, and the laptop read 30 W again today.

## 4. Three experiments, cheapest first

Before each: take the GPU lock, and check that `nvidia-smi --query-gpu=enforced.power.limit --format=csv` says 90.

**A. Is the room still there in 4.2? (no code)**
1. A/B file: `base=r.VSync 0`, `tsr67=r.ScreenPercentage 67;r.Tonemapper.Sharpen 0.8`, `lite=sg.GlobalIlluminationQuality 1`, `both=` the last two together.
2. Run `-OsdsDriveCapture -OsdsDriveAB=FILE -OsdsPerfCmds="r.DynamicRes.OperationMode 0"` on Ocean Drive, a forest road and a city.
3. Drive Ocean Drive with `both` through `preflight.ps1 -ShowWindow`. Look at the pictures.
- **Pass:** 14 ms GPU or less parked at all three, and frame p95 33.3 ms or less moving.
- **Stop:** over 16 ms parked, or p95 over 33.3 ms. Then do speed work first and no net. (14 to 16: trim, run once more.)

**B. Can color alone close the gap? (CPU math, no training)**
1. Run `scripts/realism.ps1` once for the 20 poses.
2. Fit a LUT on 10 poses. Score the other 10 with `lab/realism/score.py`.
3. Fit a color grid directly to each of those 10 photos: the best any grid net could do.
- **Pass:** the LUT gains 2 points or more (one frame is ±2 [M3]) **and** the perfect grid gains 4 more.
- **Stop:** grid gains under 4: ship the LUT, drop the net. LUT gains under 2: keep today's look.

**C. Cost and flicker of the net (only if A and B pass)**
1. Time it in the game with random weights, through NNE and then HLSL, at 90 W and 30 W.
2. Train on our renders and CC0 / CC BY photos, matching blurred color only. Keep the 20 test photos out (16 are CC BY-SA).
3. Film parked and at 60 mph, net on and off.
- **Pass:** 1.0 ms p95 or less at 90 W, under 50 MB, flicker at most 0.5 L* above off (estimate), and 3 points over the LUT on unseen poses.
- **Stop:** over 1.0 ms in HLSL, or visible pumping after two smoothing tries.

**Owner decision before C:** ADR 0010 asks for 5 GFLOPs in 1.0 ms. Our lab rate means about 2 ms, so that gate very likely fails (estimate). The ADR needs a line for a 0.21 GFLOP grid net.

## 5. What not to do

- **Full-frame repaint:** too slow, restricted data, and it changes real streets.
- **Wait for DLSS 5:** RTX 50 only. Never use leaked files.
- **Build on tensor cores now:** developer driver, and a newer SDK than UE 5.8 ships.
- **Neural textures or splats:** they do not fix our color, and splats need captures of the whole US.
- **More ground detail first:** the 5 cm bake gave a small gain [M4], and detail is our best score.

## 6. Sources

**Ours (D:\osds-4.1):** M1 `lab/look/illusion-pass.md` (watts not noted; its 23.5 ms matches M7 at 90 W). M2 `lab/realism/baseline-3.0.md`, my mean of 16 poses. M3 `lab/look/README.md`. M4 `lab/look/baked-ai-detail.md`. M5 `lab/look/neural-filter.md` (GPU alone, not in the game). M6 `docs/release/evidence/perf-3.0-183-dlss.md`. M7 [`docs/team/cycles/v4.2-working-plan.md`](https://github.com/simcruisegame/osds/blob/v4.3.0/docs/team/cycles/v4.2-working-plan.md).

**Web:** S1 [HyPER-GAN](https://arxiv.org/html/2603.10604), [REGEN](https://arxiv.org/html/2508.17061v2), [EPE](https://arxiv.org/abs/2105.04619) · S2 [FLUX.2 klein](https://huggingface.co/black-forest-labs/FLUX.2-klein-4B) · S3 [Adaptive 3D LUT](https://arxiv.org/abs/2009.14468); grid idea from [HDRNet](https://people.csail.mit.edu/hasinoff/pubs/GharbiEtAl17-hdrnet.pdf) · S4 [DLSS guide](https://github.com/NVIDIA/DLSS/tree/main/doc) · S5 [FSR SDK 1.1.4](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/tree/v1.1.4) · S6 [FSR SDK 2.4](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK) · S7 [XeSS licence](https://github.com/intel/xess/blob/main/LICENSE.txt) · S8 [RTX NTC](https://github.com/NVIDIA-RTX/RTXNTC) · S9 [Radiance caching](https://arxiv.org/abs/2106.12372) · S10 [Ray-based splats](https://arxiv.org/abs/2503.18682) · S11 [AlayaRenderer-Flash](https://arxiv.org/html/2607.18703) · S12 [DLSS 5](https://research.nvidia.com/labs/adlr/DLSS5/) · S13 [NVIDIA staff, Nov 2026](https://forums.developer.nvidia.com/t/official-dlss-5-neural-rendering-plugin-access-for-unreal-engine-5-8-2/382731) · S14 [DirectML](https://github.com/microsoft/DirectML) · S15 [TensorRT for NNE](https://developer.nvidia.com/blog/speed-up-unreal-engine-nne-inference-with-nvidia-tensorrt-for-rtx-runtime/) · S16 [Shader Model 6.10](https://devblogs.microsoft.com/directx/agility-sdk-1-621-retail-and-shader-model-6-10/)

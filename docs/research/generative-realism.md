# Generative realism: the game as a generator, photographs as the critic (December 2026)

Goal from the Owner: review our graphics technology, research modern approaches, and test a new way for this game to make hyper-real pictures that fits how the game works (it generates the world from data), in a build-test-measure loop, until the picture is at least **80 real** on the highest setting this PC holds at a steady 30 fps or more.

This page is the lab notebook: what we have, what the field does, the hypothesis, how "real" is measured, and each loop's result.

## 1. What we have (review, main at d9cee9a)

| Part | What it does now | Where |
|---|---|---|
| Renderer | UE 5.8 deferred, Lumen GI and reflections (hardware ray tracing on High and Ultra), virtual shadow maps, TSR or DLSS SR (preset K) | `Config/DefaultEngine.ini`, `Environment/OsdsGraphics.cpp` |
| Presets | Ultra: 100 % screen percentage, Lumen GI at High; High: 75 % (DLSS 58 %) | `FOsdsGraphics::Spec` |
| Camera | Photographer-style auto exposure, local exposure (HL 0.55, SC 0.7), white balance, saturation; `OSDS.Env.Look` changes them live | `Environment/OsdsEnvironment*` |
| Sky | Physical sky atmosphere, volumetric clouds; cloud cover per pose | `OsdsLiveSky`, `OsdsWeather` |
| World look | Code-built materials, CC0 detail photos, NAIP aerial on far ground, CARLA props, hex-tiled detail kit | `World/OsdsWorldResources` |
| AI in the picture | Real-ESRGAN aerial detail (CPU, offline per tile); nothing per frame | `Live/OsdsNeuralDetail` |
| Measure | `scripts/realism.ps1`: renders the exact spot of a licensed street photograph, scores 6 image statistics (layout, structure, tone, detail, colour, sky) | `lab/realism` |

Past numbers: 44.6 on one pose (12 Nov), mean 40.0 over 16 poses (22 Nov), 49 to 60 on three poses (2 Dec).

## 2. The measure had to be fixed first

The score compares a game frame with **one** photograph, so it rewards being that exact moment. A second real photograph of the same spot never scores 100. `lab/realism/calibrate.py` measures that ceiling: it fetches real Panoramax frames near each pose that look the same way and scores them against the pose photograph.

Result (11 December 2026, 11 poses with neighbours):

| Pose | Real frame 10-60 m away, same drive | Real frame, another drive |
|---|---|---|
| lummus | 66.0 | - |
| bronx | 86.6 | - |
| ankeny | 69.7 | 36.6 |
| rawlins | 71.9 | 56.3 |
| chicago | 55.4 | - |
| nebraska | 89.9 | - |
| r30-1-mountains | 76.9 | - |
| r30-2-plains | 92.6 | - |
| r30-6-suburb | 89.1 | - |
| r30-7-gravel | 83.9 | - |
| r30-8-bronx-ny | 66.0 | - |
| **mean** | **77.1** | 46.5 |

So a raw 80 is above what a real camera 30 m away gets on average; a photo from another day gets about 47. Raw score is not "realness".

**Definition used from here on.** For each pose, *realness* = 100 x game score / same-drive real score (capped at 100). The headline number is the mean over the poses that have a ceiling. **80 real** means: the game frame comes 80 % as close to the photograph as a real photograph taken a few seconds earlier on the same drive. With the ceilings above, that is a raw score of about 62 on average (44 to 74 per pose).

Two guards, so the number cannot be gamed:

1. **Held-out poses.** Parameters are fitted on one half of the poses and the headline is read on the other half and on Random US poses (the rule: it must work at a random place).
2. **Blind look.** A reviewer who does not know which is which gets the game frame among real frames of the same spot and picks the fake; the fraction of wrong picks is reported (50 % would be indistinguishable). Numbers without pictures are not accepted (car look gate rule).

## 3. Research: what the field does (December 2026)

| Approach | What it is | Fits a 2070 Max-Q at 30 fps? | Licence | Verdict for us |
|---|---|---|---|---|
| Full neural repaint (EPE 2021, REGEN 2025, HyPER-GAN 2026) | image-to-image network over each frame, conditioned on G-buffers (EPE) | REGEN 33 ms at 960x512 on an RTX 4090; HyPER-GAN is a lighter U-Net, still trained on Cityscapes-like data | training sets non-commercial | No: too slow, flicker, invents things, licence |
| DLSS 5 neural rendering | NVIDIA last stage that adds light and material detail | RTX 50 only | NVIDIA SDK | Later, optional switch for other players |
| DLSS 4.5 Ray Reconstruction | learned denoiser for ray-traced light; runs on every RTX card (Aug 2026) | yes, cost on Turing not published | NVIDIA SDK | Worth an A/B with hardware Lumen |
| Image-adaptive 3D LUT (Zeng et al. 2020, SepLUT 2022, LLF-LUT++ 2025) | a tiny CNN picks a blend of basis colour tables per frame | under 2 ms at 4K on a Titan RTX; our version runs at 1/16 size | own training, clean data possible | Yes, as the "camera" of the game |
| Meta-Sim (NVIDIA 2019) and Meta-Sim2 | fit the parameters of a procedural scene generator so that its output distribution matches real images | offline | method only | **Yes: this is the core idea below** |
| World models (Genie 3, Matrix-Game 4.0) | a video model is the game | far too slow, not controllable | mixed | No |
| Gaussian splats of real places | captured radiance fields | needs captures of every road | data licences | No for "anywhere in the US" |

Sources: [REGEN](https://arxiv.org/abs/2508.17061), [HyPER-GAN](https://arxiv.org/abs/2603.10604), [Enhancing Photorealism Enhancement](https://arxiv.org/abs/2105.04619), [Image-adaptive 3D LUT](https://arxiv.org/abs/2009.14468), [SepLUT](https://arxiv.org/abs/2207.08351), [Meta-Sim](https://arxiv.org/abs/1904.11621), [Meta-Sim2](https://arxiv.org/abs/2008.09092), [DLSS 4.5 RR on every RTX card](https://www.thefpsreview.com/2026/08/27/dlss-4-5-ray-reconstruction-is-out-now-and-it-works-on-every-rtx-card-you-own/), [Matrix-Game 4.0](https://arxiv.org/abs/2610.27999). Earlier team research: `docs/research/materials/ai-and-game-graphics.md`, `docs/research/innovation/hyper-detail-proposals.md`.

## 4. The new way of thinking: the game is the generator, photographs are the critic

Every image-AI system for "photoreal games" puts a network **after** the renderer and lets it repaint the frame. That is the wrong place for OSDS: our world is already *generated* from data and rules, so every visual choice (sun, sky, exposure, material colour, wear, plant density, haze) is a **parameter of a generator**. A diffusion model learns its generator from photographs; we can do the same with our own generator, the game, without putting a network in the frame.

**The loop (analysis by synthesis, Meta-Sim style):**

1. **Render once per pose with the buffers** (HDR scene colour, base colour, normals, depth, material ids) at the photograph's place, time and sky.
2. **Offline surrogate.** In Python, re-make the final picture from those buffers with the game's camera and look model (exposure, tone curve, local contrast, white balance, saturation by hue, haze, black level, grain, lens), and per-material colour and roughness multipliers. This takes milliseconds, so the optimiser can try thousands of settings per pose.
3. **Critic.** The calibrated realness score against the photograph (section 2), on the training poses.
4. **Fit** the generator parameters per kind of place (climate x land cover x sky), not per pose, with CMA-ES or a gradient-free search, with priors from physics (measured albedo ranges in `materials-scientist` notes) so the fit cannot paint a wrong world.
5. **Write back** the fitted parameters as data the game reads at run time (`data/look/*.json`), so it costs nothing per frame and works at any place of that kind.
6. **Verify in the game** at the held-out poses and Random US places; frame-time check; blind look. Keep the change only if held-out realness rises and 30 fps holds.

**Hypotheses, each with its test:**

- H1 (camera): the camera and look model alone (tone, colour, sky; 35 % of the score's weight) can raise held-out realness by 10 points or more at zero GPU cost. Test: fit on half the poses, verify in-game on the other half.
- H2 (materials): per-class material albedo and roughness fitted within physical ranges lift layout and tone further. Test: same split.
- H3 (structure): what remains is content (missing poles, signs, barriers, wrong surface types, terrain shapes). The surrogate cannot fix it; its residual map says where it is, and each fix is a normal content change measured the same way.
- H4 (budget): the highest preset that holds a 30 fps 1 % low on this PC is Ultra at native resolution or Ultra with DLSS; measure with `scripts/framecheck.ps1`.

## 5. Loop log

(filled as loops land)

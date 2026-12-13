# Real-time "repaint" filter: cost test (2026-12-06)

The question: can a small learned image filter, the open DLSS-5-like path, run inside the frame on the Owner's RTX 2070 Super Max-Q? This is a timing test only. The weights are random and nothing is trained.

## What was measured

[`neural_filter_cost.py`](neural_filter_cost.py) builds a small U-Net in ONNX: encoder-decoder with skip connections, 3x3 convolutions and ReLU, a residual output on the colour, and two levels down to quarter resolution. Its shape follows HyPER-GAN (github.com/stefanos50/HyPER-GAN, MIT). None of HyPER-GAN's released weights are used, because they are trained on non-commercial Cityscapes and Mapillary data.

The script times the U-Net with ONNX Runtime 1.x and the DirectML provider. That is the same runtime as Unreal's `NNERuntimeORTDml`. Inputs and outputs stay bound on the GPU, so there are no copies. The script takes 20 warm-up runs, then 200 timed runs, and reports the median and p95.

The input has 10 channels: scene colour (3), depth (1), normal (3) and a surface-id embedding (3), the ids in [`data/look/composite-rules.json`](../../data/look/composite-rules.json). The output has 3 channels.

"s2d" variants use pixel unshuffle (SpaceToDepth 2): the net runs at half resolution with 4 times the channels, then DepthToSpace back.

## Results (GPU alone, nothing else rendering)

| Net | Params | Precision | 960x540 | 1280x720 | 1920x1080 |
|---|---|---|---|---|---|
| tiny (8/16/32) | 30 k | fp16 | 3.63 ms (p95 5.02) | 6.01 | 12.92 |
| tiny | 30 k | fp32 | 6.14 | 10.48 | 23.53 |
| small (16/32/64) | 117 k | fp16 | 7.08 | 11.03 | 23.90 |
| medium (24/48/96) | 262 k | fp16 | 10.30 | 17.64 | 39.33 |
| **tiny-s2d (16/24/32)** | 58 k | fp16 | **2.40 ms (p95 3.36)** | 3.79 | 7.88 |
| small-s2d (32/48/64) | 216 k | fp16 | 3.72 | 5.93 | 12.66 |

Raw rows: `C:\aiwork\look-lane\neural-filter\cost.json` and `...\neural-filter-s2d\cost.json`. The activation memory, estimated from the tensor sizes, is about 155 MB for tiny-s2d at 960x540 in fp16 and 300 MB for small-s2d.

## What it means

- Only **tiny-s2d at 960x540 in fp16** fits the 3 ms target, at a median of 2.4 ms with p95 3.4 ms. The filter would run at quarter screen area, and its output would be upscaled to the screen. With 58 k parameters it can correct colour, contrast, material tone and haze per surface. It cannot invent texture detail.
- fp32 costs about twice as much. Every network bigger than "tiny" is over budget on this GPU with DirectML.
- The frame is already at about 21.5 ms at Ultra against a 16.7 ms target, so 2.4 ms more is real cost. It should be an option, off by default on this card, unless the light pass frees time.
- NVIDIA reports its TensorRT for RTX NNE runtime (`NNERuntimeTRT`, Turing and newer) at about 1.5x to 2x faster than DirectML (NVIDIA developer blog, "Speed Up Unreal Engine NNE Inference with NVIDIA TensorRT for RTX Runtime"). That would put small-s2d near 2-2.5 ms. The plugin is published for UE 5.7. Its use in Neural Post Processing needs a rebuilt engine (a hard-coded runtime list), but a game's own scene view extension can call the NNE RDG interface directly. Whether it loads on UE 5.8 is not tested yet.

## Not done yet

- The in-game timing through NNE (`NNERuntimeORTDml` RDG model on a scene view extension, after tonemapping, Ultra, Ocean Drive) and the VRAM reading in-game. The standalone numbers above are the GPU's best case: inside the frame the net shares the GPU with the renderer, so expect a little more.
- TensorRT-for-RTX on UE 5.8.
- Training. Targets may only come from open, commercial-use models (SDXL family outputs) and open-licence photographs (CC0, public domain, CC BY). No Higgsfield output is used: their terms forbid training on it.

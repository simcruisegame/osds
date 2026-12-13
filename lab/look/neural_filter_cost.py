"""Cost test for a small real-time image filter (the open, DLSS-5-like "repaint" idea).

Builds a tiny U-Net in ONNX with random weights (timing only: nothing is trained) and times it with
ONNX Runtime + DirectML, the same runtime Unreal's NNERuntimeORTDml uses, on the GPU of this PC.
The network is a reference shape in the spirit of HyPER-GAN (github.com/stefanos50/HyPER-GAN, MIT):
encoder-decoder with skips, residual output. No weights from that project are used.

Input: 10 channels = scene colour (3) + depth (1) + normal (3) + surface id one-hot/embedding (3).
Output: colour (3), added to the input colour (residual).

usage: uv run --with onnx --with onnxruntime-directml --with numpy python lab/look/neural_filter_cost.py OUTDIR
Prints one line per (size, resolution, precision): median and p95 GPU ms over 200 runs, IO bound on the GPU.
"""
import json
import statistics
import sys
import time
from pathlib import Path

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper

IN_CH = 10
SIZES = {"tiny": (8, 16, 32), "small": (16, 32, 64), "medium": (24, 48, 96), "tiny-s2d": (16, 24, 32), "small-s2d": (32, 48, 64)}
RESOLUTIONS = [(960, 540), (1280, 720), (1920, 1080)]


def build(widths, dtype, s2d=False):
    np_t = np.float16 if dtype == "fp16" else np.float32
    onnx_t = TensorProto.FLOAT16 if dtype == "fp16" else TensorProto.FLOAT
    rng = np.random.default_rng(1)
    nodes, inits = [], []
    n = [0]

    def name(p):
        n[0] += 1
        return f"{p}{n[0]}"

    def conv(x, cin, cout, stride=1, relu=True):
        w = name("w")
        b = name("b")
        inits.append(numpy_helper.from_array((rng.standard_normal((cout, cin, 3, 3)) * (2.0 / (9 * cin)) ** 0.5).astype(np_t), w))
        inits.append(numpy_helper.from_array(np.zeros(cout, np_t), b))
        y = name("c")
        nodes.append(helper.make_node("Conv", [x, w, b], [y], kernel_shape=[3, 3], pads=[1, 1, 1, 1], strides=[stride, stride]))
        if relu:
            z = name("r")
            nodes.append(helper.make_node("Relu", [y], [z]))
            return z
        return y

    c0, c1, c2 = widths
    src, cin = "input", IN_CH
    if s2d:
        # Pixel unshuffle: the net runs at half resolution on 4x the channels (common trick for cheap filters).
        src, cin = name("s2d"), IN_CH * 4
        nodes.append(helper.make_node("SpaceToDepth", ["input"], [src], blocksize=2))
    e0 = conv(conv(src, cin, c0), c0, c0)                # full res (half with s2d)
    e1 = conv(conv(e0, c0, c1, 2), c1, c1)                # 1/2
    e2 = conv(conv(e1, c1, c2, 2), c2, c2)                # 1/4 (bottleneck)
    scales = name("s")
    inits.append(numpy_helper.from_array(np.array([1, 1, 2, 2], np.float32), scales))
    u1 = name("u")
    nodes.append(helper.make_node("Resize", [e2, "", scales], [u1], mode="nearest"))
    k1 = name("k")
    nodes.append(helper.make_node("Concat", [u1, e1], [k1], axis=1))
    d1 = conv(conv(k1, c2 + c1, c1), c1, c1)
    u0 = name("u")
    nodes.append(helper.make_node("Resize", [d1, "", scales], [u0], mode="nearest"))
    k0 = name("k")
    nodes.append(helper.make_node("Concat", [u0, e0], [k0], axis=1))
    d0 = conv(conv(k0, c1 + c0, c0), c0, 12 if s2d else 3, relu=False)
    if s2d:
        d2s = name("d2s")
        nodes.append(helper.make_node("DepthToSpace", [d0], [d2s], blocksize=2, mode="CRD"))
        d0 = d2s
    # Residual on the colour channels.
    starts, ends, axes = name("st"), name("en"), name("ax")
    inits += [numpy_helper.from_array(np.array([0], np.int64), starts), numpy_helper.from_array(np.array([3], np.int64), ends),
              numpy_helper.from_array(np.array([1], np.int64), axes)]
    rgb = name("rgb")
    nodes.append(helper.make_node("Slice", ["input", starts, ends, axes], [rgb]))
    nodes.append(helper.make_node("Add", [rgb, d0], ["output"]))
    graph = helper.make_graph(nodes, "osds_filter",
                              [helper.make_tensor_value_info("input", onnx_t, [1, IN_CH, "H", "W"])],
                              [helper.make_tensor_value_info("output", onnx_t, [1, 3, "H", "W"])], inits)
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 17)])
    model.ir_version = 8
    onnx.checker.check_model(model)
    params = sum(int(np.prod(i.dims)) for i in inits)
    return model, params


def time_model(path, w, h, dtype):
    h = (h + 7) // 8 * 8  # padded so every level divides (540 -> 544, 1080 -> 1088)
    import onnxruntime as ort
    so = ort.SessionOptions()
    so.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_ALL
    sess = ort.InferenceSession(str(path), so, providers=["DmlExecutionProvider"])
    np_t = np.float16 if dtype == "fp16" else np.float32
    x = ort.OrtValue.ortvalue_from_numpy(np.random.rand(1, IN_CH, h, w).astype(np_t), "dml", 0)
    y = ort.OrtValue.ortvalue_from_shape_and_type([1, 3, h, w], np_t, "dml", 0)
    io = sess.io_binding()
    io.bind_ortvalue_input("input", x)
    io.bind_ortvalue_output("output", y)
    for _ in range(20):
        sess.run_with_iobinding(io)
    io.synchronize_outputs()
    ts = []
    for _ in range(200):
        t = time.perf_counter()
        sess.run_with_iobinding(io)
        io.synchronize_outputs()
        ts.append((time.perf_counter() - t) * 1000.0)
    ts.sort()
    return statistics.median(ts), ts[int(0.95 * len(ts))]


def main():
    out = Path(sys.argv[1] if len(sys.argv) > 1 else "neural-filter")
    out.mkdir(parents=True, exist_ok=True)
    rows = []
    only = sys.argv[2].split(",") if len(sys.argv) > 2 else list(SIZES)
    for size, widths in ((k, v) for k, v in SIZES.items() if k in only):
        for dtype in ("fp16", "fp32"):
            if dtype == "fp32" and size.endswith("s2d"):
                continue
            model, params = build(widths, dtype, size.endswith("s2d"))
            path = out / f"filter-{size}-{dtype}.onnx"
            onnx.save(model, path)
            for w, h in RESOLUTIONS:
                med, p95 = time_model(path, w, h, dtype)
                vram_mb = (IN_CH + 3) * w * h * (2 if dtype == "fp16" else 4) / 2**20 \
                    + sum(widths) * 2 * w * h * (2 if dtype == "fp16" else 4) / 2**20  # rough activations
                row = {"size": size, "widths": widths, "params": params, "dtype": dtype, "res": f"{w}x{h}",
                       "median_ms": round(med, 2), "p95_ms": round(p95, 2), "activations_mb_est": round(vram_mb, 1)}
                rows.append(row)
                print(f"FILTER {size:6s} {dtype} {w}x{h}: median {med:.2f} ms  p95 {p95:.2f} ms  params {params}  act~{vram_mb:.0f} MB")
    (out / "cost.json").write_text(json.dumps(rows, indent=1), encoding="utf-8")


if __name__ == "__main__":
    main()

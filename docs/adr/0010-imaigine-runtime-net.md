# Imaigine: a small runtime net is allowed if the cost test passes

Owner decision, 2026-12-05 ("you can do whatever you want", the answer to the question below). This changes one line of ADR 0009: "AI runs offline, never as a per-frame repaint."

A small neural net may run every frame (a residual layer, called Imaigine) when all of these hold:

- **Cost test first.** A random-weight net of 5, 20 and 60 GFLOPs runs at two hooks (before and after DLSS) on the RTX 2070 Super Max-Q at 28 W and about 90 W. It passes at 1.0, 4 and 11 ms or less at 1080p. If it fails, this ADR gives no permission and the layer stays offline.
- **Smooth residual only.** The net adds a smooth correction to the lit image. It never changes road markings, signs, text or glass.
- **Our weights, our data.** Weights are trained on our own renders and our own video, or on data whose licence allows commercial use. ADR 0009 still applies: record name, version, licence and link in `licenses/`. Do not use weights with a non-commercial licence.
- **No closed SDK is required.** DLSS 5 and other closed SDKs may be an optional provider behind `osds.Imaigine=ours|dlss5|off` only after the SDK licence is read and recorded. The default is `ours` or `off`.
- **Switch and fallback.** A CVar turns the layer off. Frames with it off must look as good as 3.0.

The plan, the cost table and the three-step spike are in the 4.0 plan document, section "Imaigine".

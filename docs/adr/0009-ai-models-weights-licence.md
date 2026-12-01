# AI models: the weights licence is enough

Owner decision, 2026-12-01. An AI model may be used in OSDS (offline tools, or shipped with the game) when its published weights licence allows our use: commercial use, and redistribution if we ship the weights. We do not also require that the model was trained only on clean, licensed data.

What this binds:

- **Check the weights licence, per model.** Record each model's name, version, licence and link in `licenses/` before it is used. A licence that forbids commercial use (for example a research-only or "non-commercial" release) still rules the model out.
- **Our outputs follow our rules.** Whatever a model makes still has to pass the usual rules: no brand logos or badges, every realism number names its source or says "(estimate)".
- **Offline first.** This does not change ADR 0008 or the 3.0 spec (#176): AI runs offline, never as a per-frame repaint.

What it unblocks: tier B models (SDXL, Marigold, and FLUX releases whose licence allows commercial use) for the AI look, aerial reading of materials and the material generator; the shipped Real-ESRGAN model and the SDXL detail kit stay.

# DLSS 5 (Neural Rendering) as an RTX 50 option: status (2026-12-06)

The Owner agreed to DLSS 5 as an optional setting for RTX 50 cards only. It would be an exception to the open-source rule. This note records what is available today, so that the decision can be checked again later.

## Findings

- **Not publicly available.** On 2026-11-09, NVIDIA staff said on the NVIDIA developer forums that DLSS 5 Neural Rendering is partner-only, with no evaluation licence. No public SDK, Streamline plugin or Unreal plugin carries it.
- **The UE 5.8 DLSS plugin** that NVIDIA publishes is v8.9.0. That is DLSS 4.5: Super Resolution, Ray Reconstruction and Multi Frame Generation, on Streamline 2.14.16 and NGX 310.9.16. It has no Neural Rendering feature.
- **Licence:** the Streamline GitHub repository's licence covers the source code only, under MIT-style terms. The NVIDIA RTX SDK licence governs the DLLs that ship with games. We did not find redistribution terms that a free open-source game could accept without checking. The licence-auditor agent must review them before any NVIDIA binary is bundled.
- **Leaked DLLs:** a leaked `nvngx_dlssnr.dll` is passed around online. We never use it.

## Decision

- We add no DLSS 5 setting now, because there is nothing legal to ship.
- When NVIDIA publishes a DLSS 5 SDK or a UE plugin, we review the licence first. If the terms allow it, the plan is:
  - put it behind `osds.Look.NeuralRendering`, off by default;
  - hide the setting unless the GPU reports Blackwell (RTX 50) and the NGX feature query succeeds;
  - have the player download the NVIDIA plugin themselves, so that no NVIDIA binary sits in our installer unless the licence allows it.
- Until then, the open path is the small neural filter in [neural-filter.md](neural-filter.md). Tiny-s2d at 960x540 costs 2.4 ms with ONNX Runtime and DirectML on the RTX 2070 Super Max-Q.
- DLSS 4.5 Super Resolution and Ray Reconstruction would also need the licence review before shipping, but they would help on RTX 20 and newer cards. The `streamline-agent-skills:integrate-dlss-sr` skill covers that integration.

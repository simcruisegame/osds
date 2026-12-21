// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "OsdsGraphics.generated.h"

/** The four graphics presets (Unreal scalability levels 0-3 plus OSDS's own settings). */
UENUM(BlueprintType)
enum class EOsdsGraphicsPreset : uint8
{
	Low,
	Medium,
	High,
	Ultra
};

/** The player's selection; Auto resolves to a preset for the graphics adapter. */
enum class EOsdsGraphicsChoice : uint8
{
	Auto,
	Low,
	Medium,
	High,
	Ultra
};

/** What brings the 3D picture up to the screen's size: the engine's own TSR (the default), AMD FSR or NVIDIA DLSS. */
enum class EOsdsUpscalerChoice : uint8
{
	Engine,
	Fsr,
	Dlss,
	Count
};

/** What a preset sets on top of Unreal's scalability groups. */
struct OSDS_API FOsdsPresetSpec
{
	/** Unreal scalability level for every group (0 Low .. 3 Epic). */
	int32 ScalabilityLevel = 2;
	/** 3D resolution before the upscaler (DLSS or TSR) brings it to the output, percent of the output's height. */
	float ScreenPercentage = 67.0f;
	/** With DLSS Super Resolution (where this PC can run it): the 3D resolution it renders at instead of
	 *  ScreenPercentage; 0 means the preset always upscales with TSR. */
	float DlssScreenPercentage = 0.0f;
	/** The DLSS model: E or F (convolutional), J, K, L or M (transformer). */
	const TCHAR* DlssPreset = TEXT("K");
	/** Lumen reflections on (else the sky light and screen-space reflections). */
	bool bLumenReflections = true;
	/** Lumen global illumination on (else the sky light with distance-field AO). */
	bool bLumenGI = true;
	/** Frame-rate the preset is tuned to hold: the dynamic-resolution budget (High is tuned to the
	 *  owner's RTX 2070 Super Max-Q laptop, taking about 45 fps for a sharper, better-lit picture). */
	float TargetFps = 60.0f;
	/** Lumen traces the scene with hardware ray tracing (works on the meshes the game builds at run
	 *  time, which get no distance fields outside the editor); falls back to software where the GPU
	 *  or driver has none. */
	bool bHardwareLumen = false;
	/** Global illumination at Epic (else held at High). */
	bool bEpicGI = false;
	/** The scalability level of global illumination alone (sg.GlobalIlluminationQuality). */
	int32 GiLevel() const { return bEpicGI ? ScalabilityLevel : FMath::Min(ScalabilityLevel, 2); }
	/** Scale on CARLA roadside plant density and foliage draw distance. */
	float FoliageScale = 1.0f;
	/** Mirrors render every Nth frame. */
	int32 MirrorInterval = 3;
};

struct OSDS_API FOsdsGraphics
{
	static FString Name(EOsdsGraphicsPreset Preset);

	/** "low" / "medium" / "high" / "ultra" (any case). */
	static bool Parse(const FString& Text, EOsdsGraphicsPreset& OutPreset);

	static FOsdsPresetSpec Spec(EOsdsGraphicsPreset Preset);
	/** Lowest internal resolution the frame guard can use for this preset's starting percentage. */
	static float DynamicResolutionFloor(float ScreenPercentage) { return FMath::Max(50.0f, ScreenPercentage * 0.85f); }
	/** Tonemapper sharpening (r.Tonemapper.Sharpen) for a TSR screen percentage: stronger when the internal picture is smaller. */
	static float SharpenFor(float ScreenPercentage);

	/**
	 * The preset this GPU should start on. Integrated and software adapters get Low;
	 * names are matched against the tiers measured in docs/unreal-architecture.md, with
	 * laptop (Max-Q / Laptop) parts one tier below their desktop name. Unknown adapters fall back
	 * to Unreal's synthetic benchmark when bAllowBenchmark is true, otherwise Medium.
	 */
	static EOsdsGraphicsPreset AutoPick(const FString& AdapterName, bool bIntegrated, int64 DedicatedVideoMemoryMB, bool bAllowBenchmark = false);

	/** AutoPick for the adapter the renderer actually opened. */
	static EOsdsGraphicsPreset AutoPickForThisMachine(bool bAllowBenchmark = true);

	/** Applies a preset now (scalability groups, screen percentage, TSR and the extras). */
	static void Apply(EOsdsGraphicsPreset Preset);

	/** The preset last applied (High before any Apply). */
	static EOsdsGraphicsPreset Current();
	/** The upscaler the player asked for (preference "upscaler", else the older "dlss"; -OsdsUpscaler=tsr|fsr|dlss wins). The engine's own by default. */
	static EOsdsUpscalerChoice UpscalerChoice();
	/** Saves the choice and applies the current preset again. */
	static void SetUpscalerChoice(EOsdsUpscalerChoice Choice);
	/** "tsr", "fsr" or "dlss": the saved word; upper case it is the name on the Settings page. */
	static FString UpscalerName(EOsdsUpscalerChoice Choice);
	/** This PC can run FSR (the plugin is loaded and the renderer is Direct3D 12). */
	static bool IsFsrAvailable();
	/** What upscales now, in words: "FSR", or OsdsUpscaler::Describe. */
	static FString UpscalerText();
	/** Whether the player chose DLSS (default no: TSR is the default upscaler). */
	static bool WantsDlss();
	/** Saves the player's DLSS choice and applies the current preset again. */
	static void SetWantsDlss(bool bWants);
	/** Saves the frame generation choice (osds.Graphics.FrameGen, AMD FSR) and turns it on or off now;
	 *  the frame cap follows (half the cap in real frames, so the screen still gets the cap). */
	static void SetWantsFrameGen(bool bWants);

	/** The five choices shown on the Settings page and saved in preferences. */
	static FString ChoiceName(EOsdsGraphicsChoice Choice);
	static bool ParseChoice(const FString& Text, EOsdsGraphicsChoice& OutChoice);
	static EOsdsGraphicsChoice StepChoice(EOsdsGraphicsChoice Choice, int32 Direction);
	static EOsdsGraphicsChoice SavedChoice();
	static FString ChoiceDisplay();
	static void ApplyChoice(EOsdsGraphicsChoice Choice);
	static void SelectChoice(EOsdsGraphicsChoice Choice);
	/** Handle the Settings row: -1/1 step, 0 advances, and 2 resets to Auto. */
	static void ChooseQuality(int32 Direction);
};

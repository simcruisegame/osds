// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The temporal upscaler of the 3D picture: DLSS Super Resolution where this PC can run it, else the
 * engine's TSR. The console variable osds.Upscaler asks for one ("dlss" or "tsr"); osds.DLSS.Preset
 * picks the DLSS model (E, F: convolutional; J, K, L, M: transformer). -OsdsUpscaler=tsr on the
 * command line keeps TSR whatever the graphics preset asks.
 */
namespace OsdsUpscaler
{
	/** DLSS was initialised on this machine (the SDK built in, an NVIDIA GPU, D3D12, the DLL) and has not failed since. */
	OSDSUPSCALER_API bool IsDlssAvailable();

	/** Fired on the game thread when DLSS fails mid-run (feature creation or evaluate): IsDlssAvailable() is false from then on,
	 *  so a listener applies its TSR settings (the graphics presets do). */
	OSDSUPSCALER_API FSimpleMulticastDelegate& OnDlssFailed();

	/** What draws now: "DLSS preset K", or "TSR (why DLSS is not used)". */
	OSDSUPSCALER_API FString Describe();

	/** The DLSS quality mode for a render width over output width, as a name ("quality", "dlaa", ...). */
	OSDSUPSCALER_API const TCHAR* QualityModeName(float Fraction);

	/** NVSDK_NGX_DLSS_Hint_Render_Preset for "E".."M" (any case); 0 (the SDK default) otherwise. */
	OSDSUPSCALER_API int32 ParseDlssPreset(const FString& Letter);

	/**
	 * Frame generation: AMD FSR (Plugins/FSR, MIT) shows one made-up frame between each two real ones.
	 * It sits after whichever upscaler draws (TSR or DLSS) and does not change it. Off by default; the
	 * switch is osds.Graphics.FrameGen (0/1), set at the start from -OsdsFrameGen=0|1 or the saved
	 * preference "frame_gen" (test runs with -unattended ignore the preference).
	 */
	/** The FSR plugin is loaded and the renderer is D3D12. */
	OSDSUPSCALER_API bool IsFrameGenAvailable();
	/** The switch is on (whether or not this PC can run it). */
	OSDSUPSCALER_API bool WantsFrameGen();
	/** Frame generation draws now: the switch is on and the plugin can run. */
	OSDSUPSCALER_API bool IsFrameGenOn();
	/** Turns the switch on or off now. FSR's own paced swap chain is chosen at the start only, so a
	 *  switch turned on mid-run presents through Unreal's swap chain until the next start. */
	OSDSUPSCALER_API void SetFrameGen(bool bOn);
	/** FSR's paced swap chain was turned on at the start. */
	OSDSUPSCALER_API bool IsFrameGenPaced();
}

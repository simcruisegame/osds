// Copyright OSDS contributors. All Rights Reserved.

#include "OsdsUpscaler.h"
#include "OsdsDlss.h"

#include "HAL/IConsoleManager.h"
#include "Dom/JsonObject.h"
#include "DynamicRHI.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "ShaderCore.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/SlateRenderer.h"
#include "RHIResources.h"
#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <dxgi.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsUpscaler, Log, All);

TAutoConsoleVariable<FString> CVarOsdsUpscaler(TEXT("osds.Upscaler"), TEXT("tsr"),
	TEXT("Temporal upscaler of the 3D picture: dlss (falls back to tsr where it cannot run) or tsr. The graphics preset sets it."));
TAutoConsoleVariable<FString> CVarOsdsDlssPreset(TEXT("osds.DLSS.Preset"), TEXT("K"),
	TEXT("DLSS model: E or F (convolutional), J, K, L or M (transformer). Anything else: the SDK's default."));

TAutoConsoleVariable<int32> CVarOsdsFrameGen(TEXT("osds.Graphics.FrameGen"), 0,
	TEXT("AMD FSR frame generation (Plugins/FSR): 0 off (default), 1 on, one made-up frame between each two real ones. ")
	TEXT("Works after TSR or DLSS. Set at the start by -OsdsFrameGen=0|1 or the saved preference; on at the start also turns on FSR's paced swap chain."));

namespace
{
	bool bDlssAvailable = false;
	FString WhyNot = TEXT("not started yet");
	bool bFrameGenPaced = false;

	IConsoleVariable* FindVar(const TCHAR* Name) { return IConsoleManager::Get().FindConsoleVariable(Name); }

	// The player's saved choice, read straight from the preference file of the OSDS module
	// (Saved/OSDS/preferences.json, or OSDS_QA_PREFS_DIR): this module starts before that one
	// and before the swap chain exists, which is when the choice has to be known.
	bool SavedFrameGen()
	{
		if (FParse::Param(FCommandLine::Get(), TEXT("unattended"))) return false;
		const FString Dir = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_QA_PREFS_DIR"));
		const FString File = FPaths::Combine(Dir.IsEmpty() ? FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("OSDS")) : Dir, TEXT("preferences.json"));
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *File)) return false;
		TSharedPtr<FJsonObject> Doc;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
		bool bOn = false;
		return FJsonSerializer::Deserialize(Reader, Doc) && Doc.IsValid() && Doc->TryGetBoolField(TEXT("frame_gen"), bOn) && bOn;
	}

	// r.FidelityFX.FI.Enabled follows the switch; the FSR upscaler itself stays off (TSR or DLSS upscale).
	void ApplyFrameGen()
	{
		if (IConsoleVariable* Fi = FindVar(TEXT("r.FidelityFX.FI.Enabled")))
		{
			Fi->Set(OsdsUpscaler::IsFrameGenOn() ? 1 : 0, ECVF_SetByCode);
		}
	}
}

namespace
{
	// -OsdsPresentStats: every 5 s, the frames the swap chain showed (frame generation's made-up frames
	// count; DXGI frame statistics of the real swap chain, which FSR's paced one forwards) against the
	// real frames the engine drew. For measuring frame generation; off otherwise.
	void StartPresentStats()
	{
		if (!FParse::Param(FCommandLine::Get(), TEXT("OsdsPresentStats"))) return;
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float) -> bool
		{
#if PLATFORM_WINDOWS
			static double LastTime = 0.0;
			static uint64 LastFrames = 0;
			static UINT LastCalls = 0, LastShown = 0, LastRefresh = 0;
			if (!GEngine || !GEngine->GameViewport || !FSlateApplication::IsInitialized() || !FSlateApplication::Get().GetRenderer()) return true;
			const TSharedPtr<SWindow> Window = GEngine->GameViewport->GetWindow();
			if (!Window.IsValid()) return true;
			// Unreal 5.8: the Slate renderer's viewport resource is the window's FRHIViewport.
			FRHIViewport* Rhi = static_cast<FRHIViewport*>(FSlateApplication::Get().GetRenderer()->GetViewportResource(*Window));
			IDXGISwapChain* Chain = Rhi ? static_cast<IDXGISwapChain*>(Rhi->GetNativeSwapChain()) : nullptr;
			DXGI_FRAME_STATISTICS Stats = {};
			UINT Calls = 0;
			if (!Chain || FAILED(Chain->GetFrameStatistics(&Stats)) || FAILED(Chain->GetLastPresentCount(&Calls))) return true;
			const double Now = FPlatformTime::Seconds();
			if (LastTime > 0.0)
			{
				const double Dt = Now - LastTime;
				UE_LOG(LogOsdsUpscaler, Display, TEXT("PRESENT STATS shown=%.1f/s presents=%.1f/s real=%.1f/s refreshes=%.1f/s frame_gen=%d"),
					(Stats.PresentCount - LastShown) / Dt, (Calls - LastCalls) / Dt, (GFrameCounter - LastFrames) / Dt,
					(Stats.SyncRefreshCount - LastRefresh) / Dt, OsdsUpscaler::IsFrameGenOn() ? 1 : 0);
			}
			LastTime = Now; LastFrames = GFrameCounter; LastCalls = Calls; LastShown = Stats.PresentCount; LastRefresh = Stats.SyncRefreshCount;
#endif
			return true;
		}), 5.0f);
	}
}

bool OsdsUpscaler::IsFrameGenAvailable()
{
	return FindVar(TEXT("r.FidelityFX.FI.Enabled")) != nullptr && GDynamicRHI && FString(GDynamicRHI->GetName()) == TEXT("D3D12");
}

bool OsdsUpscaler::WantsFrameGen()
{
	return CVarOsdsFrameGen.GetValueOnGameThread() != 0;
}

bool OsdsUpscaler::IsFrameGenOn()
{
	return WantsFrameGen() && IsFrameGenAvailable();
}

void OsdsUpscaler::SetFrameGen(bool bOn)
{
	CVarOsdsFrameGen->Set(bOn ? 1 : 0, ECVF_SetByConsole);
	ApplyFrameGen();
}

bool OsdsUpscaler::IsFrameGenPaced()
{
	return bFrameGenPaced;
}

bool OsdsUpscaler::IsDlssAvailable()
{
	return bDlssAvailable && !OsdsDlss::HasFailed();
}

FSimpleMulticastDelegate& OsdsUpscaler::OnDlssFailed()
{
	static FSimpleMulticastDelegate Delegate;
	return Delegate;
}

FString OsdsUpscaler::Describe()
{
	const bool bAsked = CVarOsdsUpscaler.GetValueOnGameThread().Equals(TEXT("dlss"), ESearchCase::IgnoreCase);
	if (bAsked && bDlssAvailable && OsdsDlss::HasFailed())
	{
		return TEXT("TSR (DLSS failed this run, see the log)");
	}
	if (bAsked && bDlssAvailable)
	{
		return FString::Printf(TEXT("DLSS preset %s"), *CVarOsdsDlssPreset.GetValueOnGameThread().ToUpper());
	}
	return bAsked ? FString::Printf(TEXT("TSR (%s)"), *WhyNot) : TEXT("TSR");
}

const TCHAR* OsdsUpscaler::QualityModeName(float Fraction)
{
	// DLSS's modes render at 1.0 (DLAA), 0.667, 0.58, 0.5 and 0.333 of the output's width (DLSS Programming Guide,
	// quality modes); each takes the fractions nearest its own. The cut-offs between them (0.62, 0.54, 0.42) are
	// midpoints, an estimate: DLSS accepts any render size inside a mode's range, so only the preset hint depends on it.
	if (Fraction >= 0.99f) return TEXT("dlaa");
	if (Fraction >= 0.62f) return TEXT("quality");
	if (Fraction >= 0.54f) return TEXT("balanced");
	if (Fraction >= 0.42f) return TEXT("performance");
	return TEXT("ultra-performance");
}

int32 OsdsUpscaler::ParseDlssPreset(const FString& Letter)
{
	if (Letter.Len() != 1) return 0;
	const TCHAR C = FChar::ToUpper(Letter[0]);
	// NVSDK_NGX_DLSS_Hint_Render_Preset: E = 5, F = 6, J = 10, K = 11, L = 12, M = 13.
	if (C == 'E' || C == 'F' || (C >= 'J' && C <= 'M')) return C - 'A' + 1;
	return 0;
}

class FOsdsUpscalerModule final : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		// The intro film (Content/Movies, DefaultGame.ini) is for a person who starts the game: scripts and test runs
		// go straight in. Decided here because this module loads before the engine reads the film's name.
		{
			const FString Line = FString(TEXT(" ")) + FString(FCommandLine::Get()).ToLower();
			for (const TCHAR* Flag : { TEXT(" -osds"), TEXT(" \"-osds"), TEXT(" -unattended"), TEXT(" -renderoffscreen"), TEXT(" -nullrhi"), TEXT(" -benchmark"), TEXT(" -execcmds") })
			{
				if (!Line.Contains(Flag)) continue;
				if (GConfig) GConfig->RemoveKey(TEXT("/Script/MoviePlayer.MoviePlayerSettings"), TEXT("StartupMovies"), GGameIni);
				break;
			}
		}
		// Frame generation: decided now, before the game window's swap chain is made, because FSR's paced
		// swap chain (r.FidelityFX.FI.OverrideSwapChainDX12, read-only, off in DefaultEngine.ini) can only be
		// chosen then. Off, the FSR plugin leaves Unreal's own swap chain alone.
		{
			int32 FrameGen = SavedFrameGen() ? 1 : 0;
			FParse::Value(FCommandLine::Get(), TEXT("OsdsFrameGen="), FrameGen);
			CVarOsdsFrameGen->Set(FrameGen != 0 ? 1 : 0, ECVF_SetByConsole);
			if (FrameGen != 0)
			{
				if (IConsoleVariable* Paced = FindVar(TEXT("r.FidelityFX.FI.OverrideSwapChainDX12")))
				{
					Paced->Set(1, ECVF_SetByCode);
					bFrameGenPaced = true;
				}
			}
			CVarOsdsFrameGen.AsVariable()->OnChangedDelegate().AddLambda([](IConsoleVariable*) { ApplyFrameGen(); });
		}
		// Global shaders: the directory has to be mapped before the engine compiles them.
		AddShaderSourceDirectoryMapping(TEXT("/OsdsShaders"), FPaths::Combine(FPaths::ProjectDir(), TEXT("Shaders")));
		PostEngineInit = FCoreDelegates::GetOnPostEngineInit().AddLambda([]()
		{
			FString Forced;
			if (FParse::Value(FCommandLine::Get(), TEXT("OsdsUpscaler="), Forced))
			{
				// Outranks what the graphics preset sets.
				CVarOsdsUpscaler.AsVariable()->Set(*Forced, ECVF_SetByCommandline);
			}
			// -OsdsUpscaler=tsr: DLSS is not even started, so presets keep their TSR resolutions (the "before" of an A/B).
			if (Forced.Equals(TEXT("tsr"), ESearchCase::IgnoreCase)) { WhyNot = TEXT("forced by -OsdsUpscaler=tsr"); bDlssAvailable = false; }
			else { bDlssAvailable = OsdsDlss::Initialize(WhyNot); }
			UE_LOG(LogOsdsUpscaler, Display, TEXT("DLSS %s%s%s"), bDlssAvailable ? TEXT("available") : TEXT("unavailable: "),
				bDlssAvailable ? TEXT("") : *WhyNot, bDlssAvailable ? TEXT("") : TEXT("; TSR upscales"));
			ApplyFrameGen();
			StartPresentStats();
			UE_LOG(LogOsdsUpscaler, Display, TEXT("Frame generation %s (switch %d, FSR plugin %s, paced swap chain %d)"),
				OsdsUpscaler::IsFrameGenOn() ? TEXT("on") : TEXT("off"), CVarOsdsFrameGen.GetValueOnGameThread(),
				OsdsUpscaler::IsFrameGenAvailable() ? TEXT("ready") : TEXT("not available"), bFrameGenPaced ? 1 : 0);
		});
		PreExit = FCoreDelegates::OnEnginePreExit.AddLambda([]()
		{
			if (bDlssAvailable)
			{
				bDlssAvailable = false;
				OsdsDlss::Shutdown();
			}
		});
	}

	virtual void ShutdownModule() override
	{
		FCoreDelegates::GetOnPostEngineInit().Remove(PostEngineInit);
		FCoreDelegates::OnEnginePreExit.Remove(PreExit);
	}

private:
	FDelegateHandle PostEngineInit;
	FDelegateHandle PreExit;
};

IMPLEMENT_GAME_MODULE(FOsdsUpscalerModule, OsdsUpscaler);

// Copyright OSDS contributors. All Rights Reserved.

#include "OsdsUpscaler.h"
#include "OsdsDlss.h"

#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "ShaderCore.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsUpscaler, Log, All);

TAutoConsoleVariable<FString> CVarOsdsUpscaler(TEXT("osds.Upscaler"), TEXT("tsr"),
	TEXT("Temporal upscaler of the 3D picture: dlss (falls back to tsr where it cannot run) or tsr. The graphics preset sets it."));
TAutoConsoleVariable<FString> CVarOsdsDlssPreset(TEXT("osds.DLSS.Preset"), TEXT("K"),
	TEXT("DLSS model: E or F (convolutional), J, K, L or M (transformer). Anything else: the SDK's default."));

namespace
{
	bool bDlssAvailable = false;
	FString WhyNot = TEXT("not started yet");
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

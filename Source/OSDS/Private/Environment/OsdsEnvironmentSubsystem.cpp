// Copyright OSDS contributors. All Rights Reserved.

#include "Environment/OsdsEnvironmentSubsystem.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsGraphics.h"
#include "Environment/OsdsLightingLab.h"
#include "Environment/OsdsPerfSampler.h"
#include "Environment/OsdsTimeOfDay.h"
#include "Engine/Level.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/DefaultValueHelper.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsEnvironmentSubsystem, Log, All);

namespace
{
	AOsdsEnvironment* FindEnvironment(UWorld* World)
	{
		if (UOsdsEnvironmentSubsystem* Subsystem = UOsdsEnvironmentSubsystem::Get(World))
		{
			return Subsystem->GetEnvironment();
		}
		return nullptr;
	}

	void ApplyCommandLine(AOsdsEnvironment& Env)
	{
		const TCHAR* Cmd = FCommandLine::Get();
		double Latitude = Env.LatitudeDeg;
		double Longitude = Env.LongitudeDeg;
		double Elevation = Env.ElevationM;
		const bool bPlace = FParse::Value(Cmd, TEXT("OsdsLat="), Latitude) | FParse::Value(Cmd, TEXT("OsdsLon="), Longitude)
			| FParse::Value(Cmd, TEXT("OsdsElevation="), Elevation);
		if (bPlace)
		{
			Env.SetPlace(Latitude, Longitude, Elevation);
		}

		FString Iso;
		FDateTime Utc;
		if (FParse::Value(Cmd, TEXT("OsdsUtc="), Iso, false) && FDateTime::ParseIso8601(*Iso, Utc))
		{
			Env.SetUtcTime(Utc);
		}
		else if (FParse::Param(Cmd, TEXT("OsdsRealTime")))
		{
			Env.FollowSystemClock();
		}
		else if (const int32 Asked = OsdsTimeOfDay::LaunchChoice(Cmd); Asked != INDEX_NONE)
		{
			Env.SetTimeChoice(Asked);
		}
		else if (!OsdsTimeOfDay::IsFixedStart())
		{
			// Owner decision (22 Dec 2026): the clock of the player's PC, unless Settings > Time of day says otherwise.
			Env.StartFromSettings();
		}
		else
		{
			// Scripts, films, robots and tests keep the 10:00 start.
			Env.StartInDaylight();
		}
		float TimeScale = 1.0f;
		if (FParse::Value(Cmd, TEXT("OsdsTimeScale="), TimeScale))
		{
			// A clock that keeps in step cannot run faster: it starts from now instead.
			if (Env.bFollowSystemClock) Env.SetUtcTime(Env.GetUtcTime());
			Env.TimeScale = TimeScale;
		}

		FOsdsWeatherConditions Weather = Env.GetWeather();
		bool bWeather = false;
		FString ConditionsPath;
		if (FParse::Value(Cmd, TEXT("OsdsConditions="), ConditionsPath, false))
		{
			FString Json;
			FString Error;
			if (FFileHelper::LoadFileToString(Json, *ConditionsPath) && FOsdsWeather::ParseConditionsJson(Json, Weather, Error))
			{
				bWeather = true;
			}
			else
			{
				UE_LOG(LogOsdsEnvironmentSubsystem, Warning, TEXT("Could not read conditions %s: %s"), *ConditionsPath, *Error);
			}
		}
		float Cloud = 0.0f;
		if (FParse::Value(Cmd, TEXT("OsdsCloud="), Cloud))
		{
			Weather.CloudCover = Cloud;
			bWeather = true;
		}
		float VisibilityKm = 0.0f;
		if (FParse::Value(Cmd, TEXT("OsdsVisibilityKm="), VisibilityKm))
		{
			Weather.VisibilityM = VisibilityKm * 1000.0f;
			bWeather = true;
		}
		if (FParse::Value(Cmd, TEXT("OsdsHumidity="), Weather.HumidityPct)) bWeather = true;
		float WindMs = 0.0f;
		if (FParse::Value(Cmd, TEXT("OsdsWindMs="), WindMs))
		{
			FOsdsWeather::SetWind(Weather, WindMs);
			bWeather = true;
		}
		if (FParse::Value(Cmd, TEXT("OsdsLiveWind="), WindMs)) bWeather = true; // SetWeather puts it in
		if (FParse::Param(Cmd, TEXT("OsdsRain")))
		{
			Weather.bRaining = true;
			bWeather = true;
			Weather.bThunder = FParse::Param(Cmd, TEXT("OsdsThunder"));
			FParse::Value(Cmd, TEXT("OsdsRainMm="), Weather.RainMmPerH); // mm an hour (none said: moderate rain)
			// Rain brings its clouds (it fell from a blue sky), unless the sky was chosen as well.
			const float ChosenCloud = Weather.CloudCover, ChosenVisibilityM = Weather.VisibilityM;
			if (AOsdsEnvironment::RainBringsClouds())
			{
				Weather = FOsdsWeather::WithRainSky(Weather);
				if (FParse::Value(Cmd, TEXT("OsdsCloud="), Cloud)) Weather.CloudCover = ChosenCloud;
				if (FParse::Value(Cmd, TEXT("OsdsVisibilityKm="), VisibilityKm)) Weather.VisibilityM = ChosenVisibilityM;
			}
		}
		if (bWeather)
		{
			Env.SetWeather(Weather);
		}
	}

#if !UE_BUILD_SHIPPING
	void ApplyPerfOverrides(const TCHAR* CommandLine)
	{
		// The quotes after '=' keep the assignments and their values in one launch argument.
		constexpr TCHAR Option[] = TEXT("-OsdsPerfCmds=");
		const TCHAR* Start = FCString::Strifind(CommandLine, Option, true);
		if (!Start)
		{
			return;
		}
		Start += UE_ARRAY_COUNT(Option) - 1;
		const TCHAR* End = *Start == TEXT('"') ? FCString::Strchr(Start + 1, TEXT('"')) : nullptr;
		if (!End || End == Start + 1 || (End[1] && !FChar::IsWhitespace(End[1])))
		{
			UE_LOG(LogOsdsEnvironmentSubsystem, Warning, TEXT("Malformed -OsdsPerfCmds. Quote the full value: -OsdsPerfCmds=\"r.X 1;r.Y 0\""));
			return;
		}

		const FString Overrides(UE_PTRDIFF_TO_INT32(End - Start - 1), Start + 1);
		const TCHAR* RequestedPriority = GetConsoleVariableSetByName(ECVF_SetByConsole);
		TArray<FString> Entries;
		Overrides.ParseIntoArray(Entries, TEXT(";"), false);
		for (const FString& Entry : Entries)
		{
			const TCHAR* Cursor = *Entry;
			FString Name;
			FParse::Token(Cursor, Name, false);
			const FString Requested = FString(Cursor).TrimStartAndEnd();
			if (Name.IsEmpty() || Requested.IsEmpty())
			{
				UE_LOG(LogOsdsEnvironmentSubsystem, Warning, TEXT("Malformed -OsdsPerfCmds entry '%s'. Expected a CVar name followed by its value."), *Entry);
				continue;
			}

			IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Name);
			if (!Var)
			{
				UE_LOG(LogOsdsEnvironmentSubsystem, Warning, TEXT("-OsdsPerfCmds: not applied %s (requested '%s' at %s, unknown CVar)"),
					*Name, *Requested, RequestedPriority);
				continue;
			}
			if (Var->TestFlags(ECVF_ReadOnly))
			{
				UE_LOG(LogOsdsEnvironmentSubsystem, Warning, TEXT("-OsdsPerfCmds: not applied %s (requested '%s' at %s, effective '%s' at %s, read-only)"),
					*Name, *Requested, RequestedPriority, *Var->GetString(), GetConsoleVariableSetByName(Var->GetFlags()));
				continue;
			}

			Var->Set(*Requested, ECVF_SetByConsole);
			const FString Effective = Var->GetString();
			const EConsoleVariableFlags EffectiveFlags = Var->GetFlags();
			const TCHAR* EffectivePriority = GetConsoleVariableSetByName(EffectiveFlags);
			bool bMatches = Effective.Equals(Requested, ESearchCase::CaseSensitive);
			if (Var->IsVariableBool())
			{
				bMatches = Effective.Equals(Requested, ESearchCase::IgnoreCase) ||
					Requested == (Var->GetBool() ? TEXT("1") : TEXT("0"));
			}
			else if (Var->IsVariableFloat())
			{
				float Value = 0.f;
				bMatches = FDefaultValueHelper::ParseFloat(Requested, Value) && Value == Var->GetFloat();
			}
			else if (Var->IsVariableInt())
			{
				int32 Value = 0;
				bMatches = FDefaultValueHelper::ParseInt(*Requested, Value) && Value == Var->GetInt();
			}
			if (bMatches && (EffectiveFlags & ECVF_SetByMask) == ECVF_SetByConsole)
			{
				UE_LOG(LogOsdsEnvironmentSubsystem, Display, TEXT("-OsdsPerfCmds: applied %s (requested '%s' at %s, effective '%s' at %s)"),
					*Name, *Requested, RequestedPriority, *Effective, EffectivePriority);
			}
			else
			{
				UE_LOG(LogOsdsEnvironmentSubsystem, Warning, TEXT("-OsdsPerfCmds: not applied %s (requested '%s' at %s, effective '%s' at %s)"),
					*Name, *Requested, RequestedPriority, *Effective, EffectivePriority);
			}
		}
	}
#endif

	void ApplyGraphicsFromCommandLine()
	{
		// Once per process: the command line's preset, else the auto-pick for this GPU.
		// "-OsdsGraphics=keep" leaves Unreal's saved scalability alone.
		static bool bApplied = false;
		if (bApplied)
		{
			return;
		}
		bApplied = true;
		FString Choice = TEXT("auto");
		const bool bExplicit = FParse::Value(FCommandLine::Get(), TEXT("OsdsGraphics="), Choice);
		if (Choice.Equals(TEXT("keep"), ESearchCase::IgnoreCase))
		{
			return;
		}
		// Nothing to pick for without a renderer (-nullrhi tests, servers), and Play-In-Editor
		// shares the editor's own scalability: there only an explicit preset is applied.
		if (!bExplicit && (!FApp::CanEverRender() || GIsEditor))
		{
			return;
		}
		if (!bExplicit)
		{
			Choice = FOsdsGraphics::ChoiceName(FOsdsGraphics::SavedChoice());
		}
		EOsdsGraphicsPreset Preset = EOsdsGraphicsPreset::High;
		if (Choice.Equals(TEXT("auto"), ESearchCase::IgnoreCase))
		{
			Preset = FOsdsGraphics::AutoPickForThisMachine(true);
		}
		else if (!FOsdsGraphics::Parse(Choice, Preset))
		{
			UE_LOG(LogOsdsEnvironmentSubsystem, Warning, TEXT("Unknown graphics preset '%s'"), *Choice);
			return;
		}
		FOsdsGraphics::Apply(Preset);
#if !UE_BUILD_SHIPPING
		const TCHAR* CommandLine = FCommandLine::Get();
		FString DrivePerfPresets;
		// The drive performance capture applies its console commands after each sampled preset.
		if (!FParse::Param(CommandLine, TEXT("OsdsDriveCapture")) ||
			!FParse::Value(CommandLine, TEXT("OsdsDrivePerf="), DrivePerfPresets, false) ||
			DrivePerfPresets.IsEmpty())
		{
			ApplyPerfOverrides(CommandLine);
		}
#endif
	}

	FAutoConsoleCommandWithWorldAndArgs GTimeCommand(
		TEXT("OSDS.Env.Time"),
		TEXT("OSDS.Env.Time <ISO-8601 UTC, e.g. 2025-04-24T16:20:00Z> [timescale] | now | mine | place | morning | noon | sunset | night | 0..23: set the sky clock"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			AOsdsEnvironment* Env = FindEnvironment(World);
			if (!Env || Args.IsEmpty())
			{
				return;
			}
			FDateTime Utc;
			if (Args[0].Equals(TEXT("now"), ESearchCase::IgnoreCase))
			{
				Env->FollowSystemClock();
			}
			else if (const int32 Choice = OsdsTimeOfDay::Parse(Args[0]); Choice != INDEX_NONE)
			{
				Env->SetTimeChoice(Choice);
			}
			else if (FDateTime::ParseIso8601(*Args[0], Utc))
			{
				Env->SetUtcTime(Utc);
				Env->TimeScale = Args.Num() > 1 ? FCString::Atof(*Args[1]) : 0.0f;
			}
			UE_LOG(LogOsdsEnvironmentSubsystem, Display, TEXT("%s"), *Env->Describe());
		}));

	FAutoConsoleCommandWithWorldAndArgs GPlaceCommand(
		TEXT("OSDS.Env.Place"),
		TEXT("OSDS.Env.Place <latitude> <longitude> [elevation m]: move the observer"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			AOsdsEnvironment* Env = FindEnvironment(World);
			if (!Env || Args.Num() < 2)
			{
				return;
			}
			Env->SetPlace(FCString::Atod(*Args[0]), FCString::Atod(*Args[1]), Args.Num() > 2 ? FCString::Atod(*Args[2]) : 0.0);
			UE_LOG(LogOsdsEnvironmentSubsystem, Display, TEXT("%s"), *Env->Describe());
		}));

	FAutoConsoleCommandWithWorldAndArgs GWeatherCommand(
		TEXT("OSDS.Env.Weather"),
		TEXT("OSDS.Env.Weather <cloud 0-1> [visibility km] [rain 0/1] [humidity %] [wind m/s] [mm of rain an hour] [thunder 0/1]: set the weather at once"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			AOsdsEnvironment* Env = FindEnvironment(World);
			if (!Env || Args.IsEmpty())
			{
				return;
			}
			FOsdsWeatherConditions Weather = Env->GetWeather();
			Weather.CloudCover = FCString::Atof(*Args[0]);
			if (Args.Num() > 1)
			{
				Weather.VisibilityM = FCString::Atof(*Args[1]) * 1000.0f;
			}
			if (Args.Num() > 2)
			{
				Weather.bRaining = FCString::Atoi(*Args[2]) != 0;
				Weather.RainMmPerH = Args.Num() > 5 ? FMath::Max(FCString::Atof(*Args[5]), 0.0f) : 0.0f;
				Weather.bThunder = Args.Num() > 6 && FCString::Atoi(*Args[6]) != 0;
			}
			if (Args.Num() > 3) Weather.HumidityPct = FCString::Atof(*Args[3]);
			if (Args.Num() > 4) FOsdsWeather::SetWind(Weather, FCString::Atof(*Args[4]));
			Env->SetWeather(Weather);
			Env->SettleAir();
			UE_LOG(LogOsdsEnvironmentSubsystem, Display, TEXT("%s"), *Env->Describe());
		}));

	FAutoConsoleCommandWithWorldAndArgs GLookCommand(
		TEXT("OSDS.Env.Look"),
		TEXT("OSDS.Env.Look <name> <value>: look development. Names: a cloud material scalar (Cloud_GlobalCoverage, Cloud_GlobalDensity), LayerBottomKm, LayerHeightKm, AerosolScaleHeightKm, AerosolAlbedo, MieAnisotropy, MultiScattering, ExposureCompensation, OpenStops, DaylightOpenStops, DriverDaylightOpenStops, LowPercent, CloseStops, Saturation, WhiteBalanceK (0 = auto)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (AOsdsEnvironment* Env = FindEnvironment(World); Env && Args.Num() >= 2)
			{
				Env->SetLookParameter(FName(*Args[0]), FCString::Atof(*Args[1]));
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GReportCommand(
		TEXT("OSDS.Env.Report"),
		TEXT("OSDS.Env.Report: log place, time, sun, moon, exposure and weather"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* World)
		{
			if (AOsdsEnvironment* Env = FindEnvironment(World))
			{
				UE_LOG(LogOsdsEnvironmentSubsystem, Display, TEXT("%s"), *Env->Describe());
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GGraphicsCommand(
		TEXT("OSDS.Graphics"),
		TEXT("OSDS.Graphics <auto|low|medium|high|ultra>: apply a graphics preset"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld*)
		{
			EOsdsGraphicsPreset Preset = EOsdsGraphicsPreset::High;
			if (Args.IsEmpty() || Args[0].Equals(TEXT("auto"), ESearchCase::IgnoreCase))
			{
				Preset = FOsdsGraphics::AutoPickForThisMachine(true);
			}
			else if (!FOsdsGraphics::Parse(Args[0], Preset))
			{
				return;
			}
			FOsdsGraphics::Apply(Preset);
		}));

	FAutoConsoleCommandWithWorldAndArgs GPerfCommand(
		TEXT("OSDS.Perf"),
		TEXT("OSDS.Perf <seconds> [label]: log frame, GPU, game and render thread times"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld*)
		{
			const float Seconds = Args.Num() > 0 ? FCString::Atof(*Args[0]) : 10.0f;
			FOsdsPerfSampler::Start(Args.Num() > 1 ? Args[1] : FOsdsGraphics::Name(FOsdsGraphics::Current()), Seconds);
		}));

	FAutoConsoleCommandWithWorldAndArgs GCaptureCommand(
		TEXT("OSDS.Capture"),
		TEXT("OSDS.Capture <name>: save the frame (no UI) to Saved/Screenshots/<name>.png"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld*)
		{
			const FString Name = Args.Num() > 0 ? Args[0] : TEXT("capture");
			FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir() / TEXT("Screenshots") / (Name + TEXT(".png")), false, false);
		}));
}

bool UOsdsEnvironmentSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	return Super::ShouldCreateSubsystem(Outer);
}

void UOsdsEnvironmentSubsystem::Deinitialize()
{
	if (LevelAddedHandle.IsValid())
	{
		FWorldDelegates::LevelAddedToWorld.Remove(LevelAddedHandle);
		LevelAddedHandle.Reset();
	}
	Super::Deinitialize();
}

void UOsdsEnvironmentSubsystem::HandleLevelAdded(ULevel* Level, UWorld* World)
{
	if (Level && World == GetWorld() && IsValid(Environment))
	{
		Environment->TakeOverLevelLighting(Level);
	}
}

UOsdsEnvironmentSubsystem* UOsdsEnvironmentSubsystem::Get(const UWorld* World)
{
	return World ? World->GetSubsystem<UOsdsEnvironmentSubsystem>() : nullptr;
}

void UOsdsEnvironmentSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (!InWorld.IsGameWorld())
	{
		return;
	}
	const TCHAR* Cmd = FCommandLine::Get();
	ApplyGraphicsFromCommandLine();
	if (FParse::Param(Cmd, TEXT("OsdsNoEnvironment")))
	{
		return;
	}

	for (TActorIterator<AOsdsEnvironment> It(&InWorld); It; ++It)
	{
		Environment = *It;
		break;
	}
	if (!Environment)
	{
		FActorSpawnParameters Params;
		Params.Name = TEXT("OsdsEnvironment");
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Environment = InWorld.SpawnActor<AOsdsEnvironment>(AOsdsEnvironment::StaticClass(), FTransform::Identity, Params);
	}
	if (!Environment)
	{
		return;
	}
	Environment->TakeOverLevelLighting();
	if (!LevelAddedHandle.IsValid())
	{
		LevelAddedHandle = FWorldDelegates::LevelAddedToWorld.AddUObject(this, &UOsdsEnvironmentSubsystem::HandleLevelAdded);
	}
	ApplyCommandLine(*Environment);
	UE_LOG(LogOsdsEnvironmentSubsystem, Display, TEXT("OSDS environment: %s"), *Environment->Describe());

	if (FParse::Param(Cmd, TEXT("OsdsLab")))
	{
		FActorSpawnParameters Params;
		Params.Name = TEXT("OsdsLightingLab");
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Lab = InWorld.SpawnActor<AOsdsLightingLab>(AOsdsLightingLab::StaticClass(), FTransform::Identity, Params);
	}
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPerfOverridesTest, "OSDS.Environment.Graphics.PerfOverrides",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
	EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)

bool FOsdsPerfOverridesTest::RunTest(const FString&)
{
	IConsoleManager& Console = IConsoleManager::Get();
	IConsoleVariable* First = Console.RegisterConsoleVariable(TEXT("osds.Test.PerfOverrideFirst"), 0, TEXT("Diagnostic test"));
	IConsoleVariable* Second = Console.RegisterConsoleVariable(TEXT("osds.Test.PerfOverrideSecond"), 0, TEXT("Diagnostic test"));
	IConsoleVariable* Boolean = Console.RegisterConsoleVariable(TEXT("osds.Test.PerfOverrideBool"), true, TEXT("Diagnostic test"));
	IConsoleVariable* Decimal = Console.RegisterConsoleVariable(TEXT("osds.Test.PerfOverrideFloat"), 0.f, TEXT("Diagnostic test"));

	AddExpectedMessage(TEXT("Malformed -OsdsPerfCmds"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	ApplyPerfOverrides(TEXT("-OsdsPerfCmds=osds.Test.PerfOverrideFirst 1"));
	TestEqual(TEXT("a value outside the quotes leaves the CVar untouched"), First->GetInt(), 0);

	ApplyPerfOverrides(TEXT("-OsdsGraphics=ultra -OsdsPerfCmds=\"osds.Test.PerfOverrideFirst 1; osds.Test.PerfOverrideSecond 5\" -game"));
	TestEqual(TEXT("first quoted override reaches the CVar"), First->GetInt(), 1);
	TestEqual(TEXT("second quoted override reaches the CVar"), Second->GetInt(), 5);
	TestTrue(TEXT("the override takes effect at console priority"), (First->GetFlags() & ECVF_SetByMask) == ECVF_SetByConsole);

	AddExpectedMessage(TEXT("applied osds.Test.PerfOverrideBool"), ELogVerbosity::Display, EAutomationExpectedMessageFlags::Contains, 1, false);
	AddExpectedMessage(TEXT("applied osds.Test.PerfOverrideFloat"), ELogVerbosity::Display, EAutomationExpectedMessageFlags::Contains, 1, false);
	ApplyPerfOverrides(TEXT("-OsdsPerfCmds=\"osds.Test.PerfOverrideBool 0;osds.Test.PerfOverrideFloat 0.12345678\""));
	TestFalse(TEXT("a numeric renderer bool takes effect"), Boolean->GetBool());
	TestEqual(TEXT("float readback keeps precision beyond the display value"), Decimal->GetFloat(), 0.12345678f);

	Console.UnregisterConsoleObject(Decimal, false);
	Console.UnregisterConsoleObject(Boolean, false);
	Console.UnregisterConsoleObject(Second, false);
	Console.UnregisterConsoleObject(First, false);
	return true;
}
#endif

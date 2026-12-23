// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceRobot.h"

#include "Algo/Count.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsPlayerController.h"
#include "Gameplay/OsdsRaceSubsystem.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "World/OsdsHitch.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsRaceRobot, Log, All);

namespace OsdsRaceRobotLimits
{
	/** The race drivers' level: Club, the menu's middle one, whatever this PC's player chose. */
	constexpr int32 Level = 3;
	/** The place, or the track and its grid, may take this long (s; the first visit downloads map data). */
	constexpr double LoadS = 900.0;
	/** A race that has no flag by then is stopped (s): twice the longest that passes, with room for slow frames. */
	constexpr double RaceS = 1800.0;
	/** The other cars' time to cross the line after the player's flag (s): about four laps of Bristol. */
	constexpr double OthersS = 60.0;
}

bool UOsdsRaceRobot::ShouldCreateSubsystem(UObject* Outer) const
{
	int32 N = 0;
	return FParse::Value(FCommandLine::Get(), TEXT("OsdsRaceRepeat="), N) && N > 0 && Super::ShouldCreateSubsystem(Outer);
}

bool UOsdsRaceRobot::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game;
}

TStatId UOsdsRaceRobot::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UOsdsRaceRobot, STATGROUP_Tickables);
}

void UOsdsRaceRobot::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	FParse::Value(FCommandLine::Get(), TEXT("OsdsRaceRepeat="), Races);
	Races = FMath::Clamp(Races, 1, 100);
	if (!FParse::Value(FCommandLine::Get(), TEXT("OsdsQuickRace="), QuickId) && OsdsQuickRace::All().Num() > 0) QuickId = OsdsQuickRace::All()[0].Id;
}

void UOsdsRaceRobot::Quit(const FString& Why)
{
	UE_LOG(LogOsdsRaceRobot, Display, TEXT("RACEROBOT done: %d of %d races, %s"), Index, Races, *Why);
	Stage = EStage::Done;
	FPlatformMisc::RequestExit(false, TEXT("OsdsRaceRobot"));
}

void UOsdsRaceRobot::EndOne(const TCHAR* How)
{
	UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(GetWorld());
	++Index;
	Result.End = How;
	UE_LOG(LogOsdsRaceRobot, Display, TEXT("%s"), *Result.Line(Index, Races, FOsdsRaceRobotResult::P95(FrameMs)));
	if (!Race) return Quit(TEXT("no race system"));
	const int32 Level = Race->GetLevel();
	if (Race->IsOn()) Race->EndRace();
	if (Index >= Races) return Quit(TEXT("all run"));
	// The next one as the results' "Race again" does it.
	FString Why;
	if (!Race->StartRace(Level, &Why, QuickId)) return Quit(FString::Printf(TEXT("the next race did not start: %s"), *Why));
	Stage = EStage::Grid;
	StageS = 0.0;
}

void UOsdsRaceRobot::Tick(float DeltaTime)
{
	OSDS_HITCH_SCOPE("tick: race robot");
	Super::Tick(DeltaTime);
	UWorld* World = GetWorld();
	UOsdsRaceSubsystem* Race = UOsdsRaceSubsystem::Get(World);
	const AOsdsGameMode* Mode = World ? World->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	AOsdsPlayerController* PC = World ? Cast<AOsdsPlayerController>(World->GetFirstPlayerController()) : nullptr;
	if (Stage == EStage::Done || !Race || !Mode || !PC) return;
	const double Now = FPlatformTime::Seconds(), FrameS = LastTickS > 0.0 ? Now - LastTickS : 0.0;
	LastTickS = Now;
	StageS += FrameS;
	const EOsdsRacePhase Phase = Race->GetPhase();
	switch (Stage)
	{
	case EStage::Place:
	{
		if (!Mode->IsDriveReady())
		{
			if (StageS > OsdsRaceRobotLimits::LoadS) Quit(TEXT("the start place did not load"));
			break;
		}
		const FOsdsQuickRace* Quick = OsdsQuickRace::Find(QuickId);
		if (!Quick)
		{
			Quit(FString::Printf(TEXT("no quick race \"%s\""), *QuickId));
			break;
		}
		PC->StartRaceAt(Quick->TrackId, Quick->Id, OsdsRaceRobotLimits::Level);
		Stage = EStage::Grid;
		StageS = 0.0;
		break;
	}
	case EStage::Grid:
		if (Phase != EOsdsRacePhase::Off && Phase != EOsdsRacePhase::Waiting)
		{
			Result = FOsdsRaceRobotResult();
			FrameMs.Reset();
			Stage = EStage::Race;
			StageS = 0.0;
		}
		else if (StageS > OsdsRaceRobotLimits::LoadS || (Phase == EOsdsRacePhase::Off && !Race->IsRaceAsked()))
		{
			Quit(TEXT("no cars came to the grid"));
		}
		break;
	case EStage::Race:
	{
		if (Phase == EOsdsRacePhase::Off)
		{
			EndOne(TEXT("ended"));
			break;
		}
		FrameMs.Add(float(1000.0 * FrameS));
		const TArray<FOsdsRaceStanding>& Standings = Race->GetStandings();
		Result.Cars = Standings.Num();
		Result.Finishers = static_cast<int32>(Algo::CountIf(Standings, [](const FOsdsRaceStanding& S) { return S.FinishS > 0.0; }));
		Result.Laps = Race->GetLaps();
		Race->GetCarResets(Result.Stuck, Result.Off);
		if (Phase != EOsdsRacePhase::Finished)
		{
			Result.GridToFlagS += DeltaTime;
			Result.GreenToFlagS = Race->GetRaceTimeS();
			if (StageS > OsdsRaceRobotLimits::RaceS) EndOne(TEXT("timeout"));
		}
		else if (Result.Finishers >= Result.Cars || Race->GetFinishedForS() > OsdsRaceRobotLimits::OthersS)
		{
			EndOne(TEXT("flag"));
		}
		break;
	}
	default: break;
	}
}

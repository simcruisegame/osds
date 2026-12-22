// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsQuickRace.h"
#include "Subsystems/WorldSubsystem.h"
#include "OsdsRaceRobot.generated.h"

/**
 * The race robot (scripts/race-robot.ps1): runs a quick race N times in a row through the same call as the
 * start screen's row, writes one RACEROBOT line for each, and quits. Only with -OsdsRaceRepeat=N; the player's
 * car needs -OsdsRaceBot. It judges nothing: the script does.
 */
UCLASS()
class OSDS_API UOsdsRaceRobot : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

private:
	enum class EStage : uint8 { Place, Grid, Race, Done };
	void EndOne(const TCHAR* How);
	void Quit(const FString& Why);

	EStage Stage = EStage::Place;
	FString QuickId;
	int32 Races = 0, Index = 0;
	/** Real time in this stage, and the last tick's (s). */
	double StageS = 0.0;
	double LastTickS = 0.0;
	FOsdsRaceRobotResult Result;
	TArray<float> FrameMs;
};

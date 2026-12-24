// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsRaceLength;

/** A whole race behind one choice on the start screen: the track, the car, the laps and the field (data/racing/quick.json). */
struct OSDS_API FOsdsQuickRace
{
	FString Id, Title, TrackId, CarId;
	/** The field in the player's words ("stock cars"). */
	FString CarsName;
	int32 Laps = 0;
	/** The race cars against the player. */
	int32 Cars = 0;
	bool bStages = false;

	/** Makes a race's length this race's: its laps, no time limit, and no stages unless it asks for them. */
	void ApplyTo(FOsdsRaceLength& Length) const;
	/** "12 stock cars, 32 laps at Bristol, Tennessee"; AtLaps: the laps the player chose, 0 the race's own. */
	FString Note(const FString& TrackName, int32 AtLaps = 0) const;
	/** Its title names its own race ("Coffee Break Race"): with other laps it is a "Quick race". */
	FString TitleAt(int32 AtLaps) const;
};

namespace OsdsQuickRace
{
	/** Reads quick.json's text: false and why when it, or one race in it, is not usable. */
	OSDS_API bool Parse(const FString& Json, TArray<FOsdsQuickRace>& Out, FString* OutError = nullptr);
	/** The repository's races, read once (empty when the file is missing or bad). */
	OSDS_API const TArray<FOsdsQuickRace>& All();
	/** By id, a race of a season too (OsdsRaceSeason); null for an empty or unknown one. */
	OSDS_API const FOsdsQuickRace* Find(const FString& Id);
}

/** One race of the race robot (UOsdsRaceRobot), as its log line gives it. */
struct OSDS_API FOsdsRaceRobotResult
{
	int32 Cars = 0, Finishers = 0;
	/** How often a car was put back on the track because it stood still, and because it was off it. */
	int32 Stuck = 0, Off = 0;
	int32 Laps = 0;
	/** Game time from the grid to the player's flag, and from the green flag. */
	double GridToFlagS = 0.0, GreenToFlagS = 0.0;
	/** "flag" (the player's car finished), "timeout" or "ended" (the race went away). */
	FString End;

	/** The real time between frames that 95 % of FrameMs do not pass (0 with none). */
	static double P95(TArray<float> FrameMs);
	/** "RACEROBOT race 1 of 5: end=flag minutes=9.61 green=8.70 cars=12 finishers=12 stuck=0 off=0 laps=32 p95ms=28.1". scripts/race-robot.ps1 reads it. */
	FString Line(int32 Index, int32 Of, double P95Ms) const;
};

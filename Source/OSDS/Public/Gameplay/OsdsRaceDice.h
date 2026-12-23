// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsRaceStart.h"
#include "Math/RandomStream.h"

/**
 * The race's own dice: when the red lights go out, and where in the zone the leader goes, at the start and at
 * each restart. The same seed gives the same throws in the same order, whatever else in the game throws dice.
 * (The drivers' small mistakes have seeds of their own, by grid slot: FOsdsRaceDriver::Init.)
 * Pure C++ (no world); tests in OsdsRaceDiceTests.cpp.
 */
struct FOsdsRaceDice
{
	/** The lights hold this long after the fifth has come on (s): 0.2 to 3 in Formula One; here 0.4 to 2. */
	static constexpr double HoldMinS = 0.4, HoldMaxS = 2.0;

	/** Begins a race: the seed asked for, or for 0 the new one given. */
	void Start(int32 AskedSeed, int32 NewSeed)
	{
		Seed = AskedSeed != 0 ? AskedSeed : NewSeed != 0 ? NewSeed : 1;
		Stream.Initialize(static_cast<int32>(Mix(static_cast<uint32>(Seed))));
	}

	/** The race's seed, never 0: as osds.Race.Seed it gives these throws again. */
	int32 GetSeed() const { return Seed; }

	/** A standing start: five lights, one a second, then out after the hold (s from the first tick of the countdown). */
	double ThrowLightsOutAtS() { return 5.0 + Stream.FRandRange(HoldMinS, HoldMaxS); }

	/** A rolling start or a restart: the leader goes somewhere in the zone, not at its first metre every time (m before the line). */
	double ThrowLeaderGoAtM(const FOsdsStartPlan& Plan)
	{
		return Stream.FRandRange(FMath::Lerp(Plan.ZoneToM, Plan.ZoneFromM, 0.2), FMath::Max(Plan.ZoneFromM - 5.0, Plan.ZoneToM));
	}

private:
	/** Spreads the seeds: the stream's first throws for 1, 2, 3 lie close together (MurmurHash3's last step, 32 bit). */
	static uint32 Mix(uint32 H)
	{
		H ^= H >> 16;
		H *= 0x85ebca6bu;
		H ^= H >> 13;
		H *= 0xc2b2ae35u;
		H ^= H >> 16;
		return H;
	}

	int32 Seed = 1;
	FRandomStream Stream{ 1 };
};

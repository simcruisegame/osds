// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsQuickRace;
struct FOsdsRaceLength;

/**
 * The laps of a race are the player's choice, in every race: 1 lap to the full distance, with the minutes beside them,
 * remembered for each race (a track, a quick race, a race of a season). Pure but for the memory (OsdsPreferences), so
 * the rule is tested without a world. UOsdsRaceSubsystem::LengthFor puts it to use.
 */
namespace OsdsRaceLaps
{
	/** osds.Race.LapsFirst. Off: the menus and the lengths of 4.3 (a quick race's laps are fixed). */
	OSDS_API bool IsFirst();

	/** The most laps a race can have (osds.Race.Laps' own limit). */
	inline constexpr int32 MostLaps = 1000;
	/** A race lap over the planned lap, which is a faultless one alone: 16 s over the 14.9 s pole at Bristol (data/racing/quick.json). (estimate for the other tracks) */
	inline constexpr double RaceLapFactor = 1.07;

	/** A lap (s) to count with: the planned one, or with none the lap at 90 mph (estimate). 0 when neither is known. */
	OSDS_API double LapS(double PlannedLapS, double LengthMi);
	/** The full distance in laps: the real race's laps, or its hours at a race lap. MostLaps when neither is known. */
	OSDS_API int32 FullLaps(const FOsdsRaceLength& Length, double LapS);

	/** The laps offered, 1 first and the full distance last: every lap to 10, then in wider steps. Usual (the race's own laps) is always one of them. */
	OSDS_API TArray<int32> Choices(int32 Full, int32 Usual);
	/** The next choice up (Dir 1) or down (-1) from Now. bRound: past the last one comes the first. */
	OSDS_API int32 Step(int32 Now, int32 Full, int32 Usual, int32 Dir, bool bRound);

	/** Gives a race this many laps (1 to its full distance) and no time limit; its stages follow in proportion. A quick race keeps its own rule for stages.
	 *  Laps 0: the length stays, but a race to a time gets the laps that time comes to. Needs Length.FullLaps for the cap. */
	OSDS_API void Apply(FOsdsRaceLength& Length, int32 Laps, const FOsdsQuickRace* Quick = nullptr);

	/** Minutes from the grid to the flag with no caution (estimate). BeforeS: the time behind the pace car or under the lights. */
	OSDS_API double Minutes(int32 Laps, double LapS, double BeforeS);
	/** "20 laps · about 16 min", "200 laps · about 2 h 45 min"; the laps alone when Minutes is 0. */
	OSDS_API FString Text(int32 Laps, double Minutes);

	/** The laps chosen last for this race (a track's or a quick race's id), or Else. */
	OSDS_API int32 Remembered(const FString& RaceKey, int32 Else);
	OSDS_API void Remember(const FString& RaceKey, int32 Laps);
}

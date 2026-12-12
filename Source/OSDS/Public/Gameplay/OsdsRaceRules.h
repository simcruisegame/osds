// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The rules of a race, pure C++ (no world): when a car takes the chequered flag, the order of the
 * classification, the white flag, and the track limits. UOsdsRaceSubsystem feeds them; the tests drive
 * them directly (OsdsRaceRulesTests.cpp).
 */
namespace OsdsRaceRules
{
	/**
	 * A car crossing the line finishes once it has done the race's laps, or once the chequered flag is out
	 * (the leader has finished): from then on every car finishes at its next crossing, whatever laps it has
	 * done, as a real race ends (FIA WEC: the order is the distance each car covered up to the showing of the
	 * chequered flag, https://fiawec.com/en/race-finish-and-classification/127). LapsDone counts this crossing.
	 */
	OSDS_API bool FinishesAtCrossing(int32 LapsDone, int32 RaceLaps, bool bFlagOut);

	/**
	 * The car is on its last lap: the flag will fall for it at its next crossing. True once the flag is out
	 * (every running car), when its own next lap is the race's last, or when it began its lap after the
	 * leader began the last lap (the white flag was out when it crossed: a lapped car's last lap too).
	 * WhiteFlagAtS is the race time the leader began the last lap, < 0 not yet.
	 */
	OSDS_API bool IsOnLastLap(int32 LapsDone, int32 RaceLaps, double LapStartS, double WhiteFlagAtS, bool bFlagOut);

	/** One car as the classification sees it. */
	struct OSDS_API FEntry
	{
		/** Laps completed (at the flag for a finished car). */
		int32 Laps = 0;
		/** Distance raced (m): laps times the lap plus the way round this lap. */
		double ProgressM = 0.0;
		/** Race time at the flag with penalties (s), 0 while still running. */
		double FinishS = 0.0;
		bool IsFinished() const { return FinishS > 0.0; }
	};

	/**
	 * The laps a car will have at the flag: a finished car's own; a running car's, plus the one it is on
	 * once the flag is out (it finishes at its next crossing); before the flag, just the laps done.
	 */
	OSDS_API int32 FinalLaps(const FEntry& E, bool bFlagOut);

	/**
	 * True when A is classified ahead of B. More laps first; on the same laps a car that has finished is
	 * ahead of one still running, two finished cars by their time (penalties in it), two running cars by
	 * distance. A car still running after the flag counts the lap it is on, so it stays ahead of a lapped car
	 * that has already taken the flag a lap down.
	 */
	OSDS_API bool IsAhead(const FEntry& A, const FEntry& B, bool bFlagOut);

	/** "+1 lap", "+3 laps" (empty for none). */
	OSDS_API FString LapsDownText(int32 LapsDown);

	/** The index of the fastest lap among the cars' best laps (0 or less: none), or INDEX_NONE. */
	OSDS_API int32 FastestLap(const TArray<double>& BestLapsS);
}

enum class EOsdsLimitsEvent : uint8
{
	None,
	/** A cut that gained time: a warning (the first two). */
	Warning,
	/** The third: the black and white flag; the next one is a penalty. */
	LastWarning,
	/** The fourth and every one after: a time penalty (PenaltyPerS). */
	Penalty,
};

/**
 * Track limits in a race, as Formula One applies them: leaving the track and gaining by it is an offence;
 * the third brings the black and white flag, the fourth and every one after a 5 s time penalty
 * (PlanetF1, "Explained: F1's track limits rules", https://www.planetf1.com/news/explained-f1-track-limits-rules;
 * FIA F1 Sporting Regulations 33.3: no leaving the track without a justifiable reason).
 *
 * The car is off when no part of it is on the track: the caller judges it from the map's racing surface
 * (UOsdsRaceSubsystem::IsOnRacingSurface, with KerbM plus HalfCarM past the edge), not from the curated
 * course line, whose points lie up to a kilometre apart and cut the real corners. While it is off, the
 * distance it gains round the lap beyond the distance it drives is summed; when it comes back on, a gain of
 * GainM or more is one offence. Running wide on the outside of a corner gains nothing (the car drives
 * further than it goes round), so it is never one.
 */
class OSDS_API FOsdsTrackLimits
{
public:
	/** A kerb's width past the painted edge that still counts as track (m, estimate: kerbs are 1-1.5 m wide, as the lap timer's). */
	static constexpr double KerbM = 1.5;
	/** Half a car's width (m, estimate: a small sports car is about 1.7 m wide). */
	static constexpr double HalfCarM = 0.85;
	/** Gained round the lap while off, for an offence (m, estimate: about a car length and a half; less is a wheel over and back). */
	static constexpr double GainM = 8.0;
	static constexpr int32 Warnings = 3;
	static constexpr double PenaltyPerS = 5.0;

	void Reset();
	/** One step of the car: how far it went round the lap (m along the line, + forward), how far it drove (m), and whether the whole car is off the track. */
	EOsdsLimitsEvent Update(double RoundM, double DrivenM, bool bWhollyOff);

	/** Offences so far. */
	int32 GetStrikes() const { return Strikes; }
	/** Time added by the offences (s). */
	double GetPenaltyS() const { return PenaltyS; }
	bool IsOff() const { return bOff; }

private:
	bool bOff = false;
	double GainedM = 0.0;
	int32 Strikes = 0;
	double PenaltyS = 0.0;
};

// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceRules.h"

namespace OsdsRaceRules
{
	bool FinishesAtCrossing(int32 LapsDone, int32 RaceLaps, bool bFlagOut)
	{
		if (LapsDone < 1) return false;  // the crossing from the grid, or a lap backed over
		return LapsDone >= RaceLaps || bFlagOut;
	}

	bool IsOnLastLap(int32 LapsDone, int32 RaceLaps, double LapStartS, double WhiteFlagAtS, bool bFlagOut)
	{
		if (bFlagOut) return true;
		if (LapsDone + 1 >= RaceLaps) return true;
		return WhiteFlagAtS >= 0.0 && LapStartS >= WhiteFlagAtS && LapsDone >= 0;
	}

	int32 FinalLaps(const FEntry& E, bool bFlagOut)
	{
		if (E.IsFinished()) return E.Laps;
		return FMath::Max(E.Laps, 0) + (bFlagOut ? 1 : 0);
	}

	bool IsAhead(const FEntry& A, const FEntry& B, bool bFlagOut)
	{
		const int32 La = FinalLaps(A, bFlagOut), Lb = FinalLaps(B, bFlagOut);
		if (La != Lb) return La > Lb;
		if (A.IsFinished() != B.IsFinished()) return A.IsFinished();
		if (A.IsFinished()) return A.FinishS < B.FinishS;
		return A.ProgressM > B.ProgressM;
	}

	FString LapsDownText(int32 LapsDown)
	{
		if (LapsDown <= 0) return FString();
		return LapsDown == 1 ? TEXT("+1 lap") : FString::Printf(TEXT("+%d laps"), LapsDown);
	}

	int32 FastestLap(const TArray<double>& BestLapsS)
	{
		int32 Best = INDEX_NONE;
		for (int32 i = 0; i < BestLapsS.Num(); ++i)
		{
			if (BestLapsS[i] > 0.0 && (Best == INDEX_NONE || BestLapsS[i] < BestLapsS[Best])) Best = i;
		}
		return Best;
	}
}

void FOsdsTrackLimits::Reset()
{
	bOff = false;
	GainedM = 0.0;
	Strikes = 0;
	PenaltyS = 0.0;
}

EOsdsLimitsEvent FOsdsTrackLimits::Update(double RoundM, double DrivenM, double FromCentreM, double WidthM)
{
	const bool bNowOff = FMath::Abs(FromCentreM) > 0.5 * WidthM + KerbM + HalfCarM;
	if (bNowOff)
	{
		// What the cut saved: round the lap beyond what the car drove (negative running wide).
		GainedM += RoundM - FMath::Max(DrivenM, 0.0);
		bOff = true;
		return EOsdsLimitsEvent::None;
	}
	if (!bOff) return EOsdsLimitsEvent::None;
	bOff = false;
	const double Gained = GainedM;
	GainedM = 0.0;
	if (Gained < GainM) return EOsdsLimitsEvent::None;
	++Strikes;
	if (Strikes < Warnings) return EOsdsLimitsEvent::Warning;
	if (Strikes == Warnings) return EOsdsLimitsEvent::LastWarning;
	PenaltyS += PenaltyPerS;
	return EOsdsLimitsEvent::Penalty;
}

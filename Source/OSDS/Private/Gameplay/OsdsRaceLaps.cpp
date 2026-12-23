// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceLaps.h"

#include "Gameplay/OsdsPreferences.h"
#include "Gameplay/OsdsQuickRace.h"
#include "Gameplay/OsdsRaceSeries.h"
#include "HAL/IConsoleManager.h"

namespace
{
	TAutoConsoleVariable<int32> CVarRaceLapsFirst(TEXT("osds.Race.LapsFirst"), 1,
		TEXT("1: every race asks for its laps first (1 to the full distance, the minutes beside them, remembered for each race). 0: the race menus of 4.3 (a share of the full race; the ten-minute race is fixed)."));

	/** This run's choices: where nothing is saved (a check, a capture) a choice still holds until the game ends. */
	TMap<FString, int32>& LapsThisRun()
	{
		static TMap<FString, int32> Laps;
		return Laps;
	}

	FString LapsPreferenceKey(const FString& RaceKey) { return TEXT("race_laps_at_") + RaceKey; }
}

bool OsdsRaceLaps::IsFirst()
{
	return CVarRaceLapsFirst.GetValueOnGameThread() != 0;
}

double OsdsRaceLaps::LapS(double PlannedLapS, double LengthMi)
{
	if (PlannedLapS > 0.0) return PlannedLapS;
	return LengthMi > 0.0 ? LengthMi / 90.0 * 3600.0 : 0.0;
}

int32 OsdsRaceLaps::FullLaps(const FOsdsRaceLength& Length, double LapS)
{
	if (Length.FullLaps > 0) return FMath::Min(Length.FullLaps, MostLaps);
	// A race to a time ends on the lap the time runs out in.
	if (Length.FullHours > 0.0 && LapS > 0.0) return FMath::Clamp(FMath::CeilToInt32(Length.FullHours * 3600.0 / (LapS * RaceLapFactor)), 1, MostLaps);
	return MostLaps;
}

TArray<int32> OsdsRaceLaps::Choices(int32 Full, int32 Usual)
{
	const int32 Last = FMath::Clamp(Full, 1, MostLaps);
	TArray<int32> Out;
	for (int32 N = 1; N < Last; N += N < 10 ? 1 : N < 50 ? 5 : N < 100 ? 10 : N < 200 ? 25 : 50) Out.Add(N);
	if (Usual > 0 && Usual < Last) Out.AddUnique(Usual);
	Out.Add(Last);
	Out.Sort();
	return Out;
}

int32 OsdsRaceLaps::Step(int32 Now, int32 Full, int32 Usual, int32 Dir, bool bRound)
{
	const TArray<int32> All = Choices(Full, Usual);
	if (Dir >= 0)
	{
		for (const int32 N : All) if (N > Now) return N;
		return bRound ? All[0] : All.Last();
	}
	for (int32 i = All.Num() - 1; i >= 0; --i) if (All[i] < Now) return All[i];
	return bRound ? All.Last() : All[0];
}

void OsdsRaceLaps::Apply(FOsdsRaceLength& Length, int32 Laps, const FOsdsQuickRace* Quick)
{
	const int32 Most = Length.FullLaps > 0 ? FMath::Min(Length.FullLaps, MostLaps) : MostLaps;
	int32 Now = Laps;
	if (Now <= 0)
	{
		if (Quick) Now = Quick->Laps;
		else if (Length.IsTimed())
		{
			if (Length.FullLaps <= 0) return;  // no lap time to count with: it stays a race to a time
			Now = FMath::RoundToInt32(Length.FullLaps * (Length.Share > 0.0 ? Length.Share : 1.0));
		}
		else if (Length.Laps <= Most) return;  // the length the player had
		else Now = Length.Laps;
	}
	Now = FMath::Clamp(Now, 1, Most);
	if (Quick)
	{
		FOsdsQuickRace Mine = *Quick;
		Mine.Laps = Now;
		Mine.ApplyTo(Length);
		return;
	}
	Length.Share = 0.0;
	Length.Laps = Now;
	Length.TimeLimitS = 0.0;
	Length.StageEnds = OsdsRaceSeries::ScaleStages(Length.FullStageEnds, Length.FullLaps, Now);
	Length.Why = TEXT("laps chosen by the driver");
}

double OsdsRaceLaps::Minutes(int32 Laps, double LapS, double BeforeS)
{
	return LapS > 0.0 ? (Laps * LapS * RaceLapFactor + FMath::Max(BeforeS, 0.0)) / 60.0 : 0.0;
}

FString OsdsRaceLaps::Text(int32 Laps, double Minutes)
{
	const FString Count = FString::Printf(TEXT("%d %s"), Laps, Laps == 1 ? TEXT("lap") : TEXT("laps"));
	if (Minutes <= 0.0) return Count;
	const int32 M = FMath::Max(FMath::RoundToInt32(Minutes), 1);
	return M < 60 ? FString::Printf(TEXT("%s · about %d min"), *Count, M) : FString::Printf(TEXT("%s · about %d h %d min"), *Count, M / 60, M % 60);
}

int32 OsdsRaceLaps::Remembered(const FString& RaceKey, int32 Else)
{
	if (const int32* Laps = LapsThisRun().Find(RaceKey)) return *Laps;
	const int32 Saved = OsdsPreferences::GetInt(LapsPreferenceKey(RaceKey), 0, 0, MostLaps);
	return Saved > 0 ? Saved : Else;
}

void OsdsRaceLaps::Remember(const FString& RaceKey, int32 Laps)
{
	const int32 Kept = FMath::Clamp(Laps, 1, MostLaps);
	LapsThisRun().Add(RaceKey, Kept);
	OsdsPreferences::SetInt(LapsPreferenceKey(RaceKey), Kept);
}

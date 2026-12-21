// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceStart.h"

EOsdsRaceCarClass OsdsRaceStart::ClassOf(const FString& CarId)
{
	if (CarId == TEXT("stockcar") || CarId == TEXT("nextgenstock")) return EOsdsRaceCarClass::StockCar;
	if (CarId == TEXT("ovalcar")) return EOsdsRaceCarClass::OvalOpenWheel;
	if (CarId == TEXT("formulacar")) return EOsdsRaceCarClass::Formula;
	if (CarId == TEXT("prototype") || CarId == TEXT("gt1")) return EOsdsRaceCarClass::SportsCar;
	return EOsdsRaceCarClass::Road;
}

EOsdsStartType OsdsRaceStart::SeriesStart(EOsdsTrackKind Kind, EOsdsRaceCarClass Class)
{
	if (Kind == EOsdsTrackKind::Oval) return EOsdsStartType::Rolling;
	// A road or street course: only formula cars stand (FIA B5.7.1). NASCAR and IMSA roll; INDYCAR rolls (Rulebook 2026, 7.6:
	// the pace car's lights go off, the start at the line); a road car's club race rolls (SCCA GCR 2026 6.5.3 A: the SCCA
	// standard rolling start at all SCCA races).
	return Class == EOsdsRaceCarClass::Formula ? EOsdsStartType::Standing : EOsdsStartType::Rolling;
}

FOsdsStartPlan OsdsRaceStart::Plan(EOsdsTrackKind Kind, EOsdsRaceCarClass Class, EOsdsStartChoice Choice, double LapM, double LengthMi, const FString& TrackId)
{
	FOsdsStartPlan P;
	P.Type = SeriesStart(Kind, Class);
	if (Kind != EOsdsTrackKind::Oval)
	{
		if (Choice == EOsdsStartChoice::Standing) P.Type = EOsdsStartType::Standing;
		else if (Choice == EOsdsStartChoice::Rolling) P.Type = EOsdsStartType::Rolling;
	}
	// Three abreast: the Indianapolis 500's rows (indycar.com, "Three-wide starts at Pocono, Fontana", 2013).
	P.Abreast = Kind == EOsdsTrackKind::Oval && Class == EOsdsRaceCarClass::OvalOpenWheel && TrackId == TEXT("indianapolis") ? 3 : 2;
	// Pace speed, inside pit road's 35 to 55 mph (estimates): 45 on a short oval, 55 on the others, 50 on a road course.
	const double PaceMph = Kind != EOsdsTrackKind::Oval ? 50.0 : LengthMi > 0.0 && LengthMi < ShortOvalMi ? 45.0 : 55.0;
	P.PaceMps = PaceMph * MphToMps;
	// One pace lap, or half of a lap over 3 km (estimate: under about two minutes of waiting).
	const double Lap = FMath::Max(LapM, 0.0);
	P.PaceDistanceM = Lap > 3000.0 ? 0.5 * Lap : Lap;
	// The lights go off 600 m out, or a third of the way on a short lap; the zone is 150 m to 50 m before the line (estimates).
	P.LightsOffM = FMath::Min(600.0, P.PaceDistanceM / 3.0);
	P.ZoneFromM = FMath::Min(150.0, 0.5 * P.LightsOffM);
	P.ZoneToM = FMath::Min(50.0, 0.5 * P.ZoneFromM);
	P.bPassAtGreen = Kind == EOsdsTrackKind::Oval;
	return P;
}

void OsdsRaceStart::FormationSlot(int32 Index, int32 Abreast, double& OutBehindM, int32& OutLane)
{
	const int32 Wide = FMath::Max(Abreast, 1);
	const int32 I = FMath::Max(Index, 0);
	OutBehindM = (I / Wide) * RowGapM;
	OutLane = I % Wide;
}

FOsdsStartPlan OsdsRaceStart::RestartPlan(const FOsdsStartPlan& Start, EOsdsRaceCarClass Class, double LapM)
{
	FOsdsStartPlan R = Start;
	R.Type = EOsdsStartType::Rolling;
	R.Abreast = Class == EOsdsRaceCarClass::OvalOpenWheel || Class == EOsdsRaceCarClass::Formula ? 1 : 2;
	R.PaceDistanceM = LapM;
	R.LightsOffM = FMath::Max(LapM, 0.0) + 1.0;
	return R;
}

void FOsdsCaution::Reset(int32 InRaceLaps, bool bOval)
{
	Phase = EOsdsCautionPhase::Green;
	RaceLaps = InRaceLaps;
	CalledOnLap = 0;
	Count = 0;
	bAllowed = bOval && InRaceLaps >= MinRaceLaps;
}

bool FOsdsCaution::MayCall(int32 LeaderLaps) const
{
	return bAllowed && Phase == EOsdsCautionPhase::Green && LeaderLaps >= 0 && LeaderLaps < RaceLaps - 1;
}

void FOsdsCaution::Call(int32 LeaderLaps)
{
	if (!MayCall(LeaderLaps)) return;
	Phase = EOsdsCautionPhase::Yellow;
	CalledOnLap = LeaderLaps;
	++Count;
}

bool FOsdsCaution::OnLeaderLap(int32 LeaderLaps)
{
	if (Phase == EOsdsCautionPhase::Yellow && LeaderLaps >= CalledOnLap + 1 + YellowLaps)
	{
		Phase = EOsdsCautionPhase::OneToGo;
		return true;
	}
	return false;
}

void FOsdsCaution::End()
{
	Phase = EOsdsCautionPhase::Green;
}

void FOsdsRollingStart::Reset(const FOsdsStartPlan& InPlan)
{
	StartPlan = InPlan;
	Phase = EOsdsRollPhase::Pace;
	SlowS = 0.0;
	bToldEarly = bToldSlow = false;
}

EOsdsRollFault FOsdsRollingStart::Update(double LeaderToLineM, double LeaderMps, double DeltaS)
{
	if (Phase == EOsdsRollPhase::Green) return EOsdsRollFault::None;
	const bool bGoing = LeaderMps > StartPlan.PaceMps * GoFactor;
	EOsdsRollFault Fault = EOsdsRollFault::None;

	if (Phase == EOsdsRollPhase::Pace && LeaderToLineM <= StartPlan.LightsOffM) Phase = EOsdsRollPhase::LightsOff;
	if (Phase == EOsdsRollPhase::LightsOff)
	{
		if (LeaderToLineM <= StartPlan.ZoneFromM) Phase = EOsdsRollPhase::Zone;
		else
		{
			if (bGoing && !bToldEarly)
			{
				bToldEarly = true;
				Fault = EOsdsRollFault::WentEarly;
			}
			SlowS = LeaderMps < StartPlan.PaceMps * SlowFactor ? SlowS + FMath::Max(DeltaS, 0.0) : 0.0;
			if (SlowS >= SlowForS && !bToldSlow)
			{
				bToldSlow = true;
				if (Fault == EOsdsRollFault::None) Fault = EOsdsRollFault::TooSlow;
			}
		}
	}
	// In the zone the leader's move is the green; at its end the green is declared whatever the leader does.
	if (Phase == EOsdsRollPhase::Zone && (bGoing || LeaderToLineM <= StartPlan.ZoneToM)) Phase = EOsdsRollPhase::Green;
	return Fault;
}

bool FOsdsRollingStart::MayPass(bool bCarPastLine) const
{
	if (Phase != EOsdsRollPhase::Green) return false;
	return StartPlan.bPassAtGreen || bCarPastLine;
}

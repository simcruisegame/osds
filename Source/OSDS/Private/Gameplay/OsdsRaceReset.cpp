// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceReset.h"

namespace
{
	/** Metres from A forward round the lap to B (0 .. LapM). */
	double ResetAheadM(double A, double B, double LapM)
	{
		const double D = FMath::Fmod(B - A, LapM);
		return D < 0.0 ? D + LapM : D;
	}
}

bool FOsdsSafeReset::IsFree(double S, double LapM, const TArray<FOsdsResetCar>& Others)
{
	if (LapM <= 0.0) return true;
	for (const FOsdsResetCar& O : Others)
	{
		const double ToSpotM = ResetAheadM(O.S, S, LapM);
		if (FMath::Min(ToSpotM, LapM - ToSpotM) < NearM) return false;
		if (O.SpeedMps > 0.5 && (ToSpotM - CarLengthM) / O.SpeedMps < ReachS) return false;
	}
	return true;
}

double FOsdsSafeReset::ClearSpot(double S, double LateralM, double LapM, const TArray<FOsdsResetCar>& Others)
{
	if (LapM <= 0.0) return S;
	for (double Back = 0.0; Back < FMath::Min(0.5 * LapM, 200.0); Back += 4.0)
	{
		const double At = ResetAheadM(0.0, S - Back, LapM);
		const bool bTaken = Others.ContainsByPredicate([At, LateralM, LapM](const FOsdsResetCar& O)
		{
			const double D = ResetAheadM(O.S, At, LapM);
			return FMath::Min(D, LapM - D) < CarLengthM + 1.0 && FMath::Abs(O.LateralM - LateralM) < 2.4;
		});
		if (!bTaken) return At;
	}
	return S;
}

bool FOsdsSafeReset::StepRaceCar(double Dt, double& WaitS, double S, double LapM, const TArray<FOsdsResetCar>& Others)
{
	WaitS += Dt;
	return WaitS >= RaceCarWaitS || IsFree(S, LapM, Others);
}

bool FOsdsSafeReset::DroveOn(double Dt, double SpeedMps, bool bOnTrack)
{
	if (!bWaiting) return false;
	MovingS = bOnTrack && SpeedMps > GoingMps ? MovingS + Dt : 0.0;
	if (MovingS < GoingForS) return false;
	bWaiting = false;
	return true;
}

bool FOsdsSafeReset::Step(double Dt, double S, double LapM, const TArray<FOsdsResetCar>& Others)
{
	if (!bWaiting) return false;
	WaitedS += Dt;
	if (WaitedS < MaxWaitS && !IsFree(S, LapM, Others)) return false;
	bWaiting = false;
	return true;
}

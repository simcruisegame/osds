// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/** Another car, as a reset sees it: where it is round the lap (m), metres left of the track's centre, its speed (m/s). */
struct OSDS_API FOsdsResetCar
{
	double S = 0.0;
	double LateralM = 0.0;
	double SpeedMps = 0.0;
};

/**
 * Putting a car back on the track in a race without dropping it in front of another: it waits, up to MaxWaitS,
 * until no car would reach the spot within ReachS at its present speed and none is within NearM of it; then it goes back anyway.
 * The player's car and the race cars follow the same check. Pure C++ (no world); the numbers are estimates.
 */
struct OSDS_API FOsdsSafeReset
{
	static constexpr double MaxWaitS = 8.0;
	static constexpr double ReachS = 4.0;
	static constexpr double NearM = 12.0;
	/** Nose to middle and tail to middle of two cars (m): taken off the distance of a car coming. */
	static constexpr double CarLengthM = 5.0;

	/** No car comes to the point S (m round a lap of LapM) too soon, and none is close to it. */
	static bool IsFree(double S, double LapM, const TArray<FOsdsResetCar>& Others);
	/** S, or the nearest point behind it where no car stands on the spot itself (the wait ran out with a car there). */
	static double ClearSpot(double S, double LateralM, double LapM, const TArray<FOsdsResetCar>& Others);

	/** The driver asks to be put back (asking again while waiting changes nothing). */
	void Ask()
	{
		if (!bWaiting) WaitedS = 0.0;
		bWaiting = true;
	}
	void Cancel() { bWaiting = false; }
	bool IsWaiting() const { return bWaiting; }
	double GetWaitedS() const { return WaitedS; }
	/** One frame of the wait: true once, when the car goes back now. */
	bool Step(double Dt, double S, double LapM, const TArray<FOsdsResetCar>& Others);

private:
	bool bWaiting = false;
	double WaitedS = 0.0;
};

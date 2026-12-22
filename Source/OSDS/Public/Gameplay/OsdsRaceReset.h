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
 * The player's car and the race cars follow the same check; a race car waits RaceCarWaitS at most. Pure C++ (no world); the numbers are estimates.
 */
struct OSDS_API FOsdsSafeReset
{
	static constexpr double MaxWaitS = 8.0;
	static constexpr double ReachS = 4.0;
	static constexpr double NearM = 12.0;
	/** A race car is put back after this long stopped (s, estimate), stopped close behind another car, or off the track. */
	static constexpr double StuckDueS = 6.0;
	static constexpr double HeldDueS = 15.0;
	static constexpr double OffDueS = 5.0;
	/** A race car's own longest wait. The ticket (#272) asked for the player's 8 s; it is 4 s on purpose. Race control sees
	 *  a car stopped after 3 s (off the track: 2 s) and makes a full caution of its local yellow LocalToFullS (8 s) later:
	 *  at 11 s (10 s). The car is due at 6 s (5 s), so 4 s more has it back at 10 s (9 s), a second before the caution;
	 *  8 s would bring out the pace car for each stuck car in traffic (OSDS.Gameplay.Race.ResetComesBeforeTheCaution). */
	static constexpr double RaceCarWaitS = 4.0;
	/** Faster than this for this long on the track, the car needs no reset (m/s and s, estimates). */
	static constexpr double GoingMps = 8.0;
	static constexpr double GoingForS = 1.0;
	/** Nose to middle and tail to middle of two cars (m): taken off the distance of a car coming. */
	static constexpr double CarLengthM = 5.0;

	/** No car comes to the point S (m round a lap of LapM) too soon, and none is close to it. */
	static bool IsFree(double S, double LapM, const TArray<FOsdsResetCar>& Others);
	/** S, or the nearest point behind it where no car stands on the spot itself (the wait ran out with a car there). */
	static double ClearSpot(double S, double LateralM, double LapM, const TArray<FOsdsResetCar>& Others);

	/** A race car's time to be put back has come. bHeld: a car close ahead holds it up; one that only drives past once
	 *  the wait has begun does not stop it. WaitS (see StepRaceCar) starts again only when the car is neither stopped nor off. */
	static bool IsRaceCarDue(double StuckS, double OffS, bool bHeld, double& WaitS)
	{
		if (StuckS <= 0.0 && OffS <= 0.0) WaitS = 0.0;
		return StuckS > (bHeld && WaitS <= 0.0 ? HeldDueS : StuckDueS) || OffS > OffDueS;
	}
	/** For the count of cars put back: stopped this long (s, estimate) is stuck, off the track or on its roof too.
	 *  Off is due before stuck, so the due time alone would call every wreck past the edge "off". */
	static constexpr double StoodS = 2.0;
	static bool WasStuck(double StuckS) { return StuckS > StoodS; }
	/** One frame of a due race car's wait (WaitS, kept by the caller): true when it goes back now. */
	static bool StepRaceCar(double Dt, double& WaitS, double S, double LapM, const TArray<FOsdsResetCar>& Others);

	/** The driver asks to be put back (asking again while waiting changes nothing). */
	void Ask()
	{
		if (!bWaiting) WaitedS = MovingS = 0.0;
		bWaiting = true;
	}
	/** One frame of the car's own driving while it waits: true once, when it has got going by itself and the wait is off.
	 *  bOnTrack: upright on the surface, facing the race's way. */
	bool DroveOn(double Dt, double SpeedMps, bool bOnTrack);
	void Cancel() { bWaiting = false; }
	bool IsWaiting() const { return bWaiting; }
	double GetWaitedS() const { return WaitedS; }
	/** One frame of the wait: true once, when the car goes back now. */
	bool Step(double Dt, double S, double LapM, const TArray<FOsdsResetCar>& Others);

private:
	bool bWaiting = false;
	double WaitedS = 0.0, MovingS = 0.0;
};

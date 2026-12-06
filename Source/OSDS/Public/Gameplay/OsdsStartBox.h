// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The start box of a race track: a painted bay on the start/finish straight, behind the line. A driver
 * who stops in it gets the track menu (a hot lap against the ghost, or a race against other cars).
 *
 * The box is made from the track's data alone (its start/finish line and racing direction), so every
 * track has one. Positions are in the line's frame: Along is metres past the line in the racing
 * direction (behind the line is negative), Across is metres to the right of the line's centre.
 *
 * This is the rule only (no world, no drawing): FOsdsDriveHud lays the paint and feeds it the car.
 */
struct OSDS_API FOsdsStartBox
{
	/** The box's centre behind the line (m). (estimate: behind a grid of six cars, 10 m + 8 m a slot) */
	static constexpr double BehindLineM = 60.0;
	/** Half the box's length along the track (m): a car length and a half each way. (estimate) */
	static constexpr double HalfLengthM = 6.0;
	/** The box goes across the track to 1 m inside each edge, and is no wider than this each side of the centre (m). (estimate) */
	static constexpr double MaxHalfWidthM = 6.0;
	/** Slower than this is stopped (m/s), and stopped for this long opens the menu (s). (estimate) */
	static constexpr double StopSpeedMps = 0.5;
	static constexpr double StopForS = 0.8;

	/** The box of a track this wide (m), its centre CentreAlongM past the line (negative: behind it). */
	void Set(double TrackWidthM, double CentreAlongM = -BehindLineM)
	{
		HalfWidthM = FMath::Clamp(0.5 * TrackWidthM - 1.0, 1.5, MaxHalfWidthM);
		CentreM = CentreAlongM;
		bArmed = true;
		StoppedS = 0.0;
	}

	bool IsInside(double AlongM, double AcrossM) const
	{
		return FMath::Abs(AlongM - CentreM) <= HalfLengthM && FMath::Abs(AcrossM) <= HalfWidthM;
	}

	/**
	 * One frame of the car. True once, when the car has stood in the box for StopForS.
	 *
	 * After that (and after a frame in the box with bBlocked: a race on, a menu open, the game having put
	 * the car there) the box waits for the car to leave it before it can open the menu again: closing the
	 * menu does not open it again, and the last grid slot of a race can lie in the box.
	 */
	bool Update(double AlongM, double AcrossM, double SpeedMps, double DeltaS, bool bBlocked)
	{
		const bool bIn = IsInside(AlongM, AcrossM);
		if (!bIn)
		{
			bArmed = true;
			StoppedS = 0.0;
			return false;
		}
		if (bBlocked)
		{
			bArmed = false;
			StoppedS = 0.0;
			return false;
		}
		if (!bArmed || FMath::Abs(SpeedMps) > StopSpeedMps)
		{
			StoppedS = 0.0;
			return false;
		}
		StoppedS += FMath::Max(DeltaS, 0.0);
		if (StoppedS < StopForS) return false;
		bArmed = false;
		StoppedS = 0.0;
		return true;
	}

	double GetHalfWidthM() const { return HalfWidthM; }
	double GetCentreAlongM() const { return CentreM; }
	bool IsArmed() const { return bArmed; }

private:
	double HalfWidthM = MaxHalfWidthM;
	double CentreM = -BehindLineM;
	bool bArmed = true;
	double StoppedS = 0.0;
};

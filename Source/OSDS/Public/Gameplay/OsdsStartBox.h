// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The start box of a race track: a painted bay on the start/finish straight, behind the line. A driver
 * who stops in it gets the track menu (a hot lap against the ghost, or a race against other cars).
 *
 * The box is made from the track's data alone (its start/finish line, racing direction and course), so
 * every raceway with a start line has one. Positions the rule gets are in the box's own frame: Along is
 * metres from the box's centre in the racing direction, Across is metres to the right of it.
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

	/** The box of a track this wide (m). */
	void Set(double TrackWidthM)
	{
		HalfWidthM = FMath::Clamp(0.5 * TrackWidthM - 1.0, 1.5, MaxHalfWidthM);
		bArmed = true;
		StoppedS = 0.0;
	}

	bool IsInside(double AlongM, double AcrossM) const
	{
		return FMath::Abs(AlongM) <= HalfLengthM && FMath::Abs(AcrossM) <= HalfWidthM;
	}

	/**
	 * Where the box is: AlongM round the track's course from the start/finish line (negative: behind it).
	 *
	 * Course: the track's line in metres with the start/finish line at the origin, closed or not, in either
	 * order; LineDir: the racing direction at the line (unit). The line is put on the course segment it lies
	 * on (the nearest one that runs along LineDir: a course's points can be a kilometre apart, and another
	 * part of the circuit can pass nearer to the line than its own segment's ends), and the distance is
	 * walked from there. False (and the point AlongM along LineDir) when the course has no such segment.
	 */
	static bool Place(const TArray<FVector2d>& Course, const FVector2d& LineDir, double AlongM, FVector2d& OutCentreM, FVector2d& OutDir)
	{
		OutCentreM = LineDir * AlongM;
		OutDir = LineDir;
		TArray<FVector2d> Pts = Course;
		if (Pts.Num() > 2 && !Pts.Last().Equals(Pts[0], 0.01)) Pts.Add(FVector2d(Pts[0]));  // closed: the last point is the first (a copy: Add takes no element of its own array)
		const int32 Segs = Pts.Num() - 1;
		if (Segs < 2) return false;
		int32 Best = INDEX_NONE;
		double BestD2 = TNumericLimits<double>::Max(), BestT = 0.0;
		for (int32 i = 0; i < Segs; ++i)
		{
			const FVector2d AB = Pts[i + 1] - Pts[i];
			const double L2 = AB.SizeSquared();
			if (L2 < 1.0e-6) continue;
			// Along the racing direction or against it (the course's order is not known), not across it.
			if (FMath::Abs(FVector2d::DotProduct(AB, LineDir)) < 0.7 * FMath::Sqrt(L2)) continue;
			const double T = FMath::Clamp(-FVector2d::DotProduct(Pts[i], AB) / L2, 0.0, 1.0);
			const double D2 = (Pts[i] + AB * T).SizeSquared();
			if (D2 < BestD2) { BestD2 = D2; Best = i; BestT = T; }
		}
		// The line must be on the course: within a track's width of it.
		if (Best == INDEX_NONE || BestD2 > FMath::Square(30.0)) return false;
		const int32 Way = FVector2d::DotProduct(Pts[Best + 1] - Pts[Best], LineDir) >= 0.0 ? 1 : -1;
		// Forward: toward higher points. The distance left to walk, from the line's place on its segment.
		const bool bForward = (AlongM >= 0.0) == (Way > 0);
		double ToGo = FMath::Abs(AlongM);
		int32 Seg = Best;
		double T = BestT;
		for (int32 Guard = 0; Guard <= Segs; ++Guard)
		{
			const FVector2d AB = Pts[Seg + 1] - Pts[Seg];
			const double Len = AB.Size();
			const double Room = bForward ? (1.0 - T) * Len : T * Len;
			if (ToGo <= Room && Len > 1.0e-3)
			{
				T += (bForward ? 1.0 : -1.0) * ToGo / Len;
				OutCentreM = Pts[Seg] + AB * T;
				OutDir = (AB / Len) * double(Way);
				return true;
			}
			ToGo -= Room;
			Seg = bForward ? (Seg + 1) % Segs : (Seg + Segs - 1) % Segs;
			T = bForward ? 0.0 : 1.0;
		}
		return false;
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

	/** The game put the car in the box (Restart): it opens the menu only after the car has left the box once. */
	void Disarm()
	{
		bArmed = false;
		StoppedS = 0.0;
	}

	double GetHalfWidthM() const { return HalfWidthM; }
	bool IsArmed() const { return bArmed; }

private:
	double HalfWidthM = MaxHalfWidthM;
	bool bArmed = true;
	double StoppedS = 0.0;
};

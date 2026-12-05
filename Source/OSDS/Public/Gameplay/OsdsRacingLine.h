// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsCarDefinition;

/** What a car can do, for the line's speed plan: grip, brakes, power and drag (SI units). */
struct OSDS_API FOsdsLineCar
{
	/** Sustained cornering, in g (a street car on street tyres about 0.9; estimate from the car's skidpad). */
	double GripG = 0.9;
	/** Straight-line braking, in g. */
	double BrakeG = 0.95;
	double MassKg = 1100.0;
	/** Power at the wheels (W). */
	double WheelPowerW = 80000.0;
	/** Cd times frontal area (m^2). */
	double DragAreaM2 = 0.65;
	double TopSpeedMps = 55.0;

	/** From a car's data: mass, drag, peak engine power less driveline loss, and its tyres' friction. */
	static FOsdsLineCar FromCar(const FOsdsCarDefinition& Car);
};

/** One numbered corner of the line, in racing order from the start/finish line. */
struct OSDS_API FOsdsLineCorner
{
	int32 Number = 0;
	/** Distance from the line (m): where braking starts, where the car turns in, the slowest point. */
	double BrakeS = 0.0, TurnInS = 0.0, ApexS = 0.0;
	double EntrySpeedMps = 0.0, ApexSpeedMps = 0.0;
	/** +1 a left-hander, -1 a right-hander. */
	int32 Direction = 0;
	/** How far the car turns through it (degrees, from turn-in to where the bend eases off). */
	double AngleDeg = 0.0;
};

/**
 * A racing line round a closed course and the speed a car can carry along it: the turn helpers (the
 * HUD's line and corner card, the braking boards) and the race cars all read it.
 *
 * The line is the course's centre moved sideways within the track to the smoothest path (each point
 * pulled toward its neighbours' midpoint, held a car's half width plus a margin inside each edge: the
 * minimum-curvature line racing drivers approximate, Braghin et al. 2008). The speed plan is the classic
 * three passes: the grip limit v = sqrt(a / curvature), then forward under the power and drag, then
 * backward under the brakes, both inside the friction circle with the cornering already used.
 */
struct OSDS_API FOsdsRacingLine
{
	/** Metres between points. */
	static constexpr double StepM = 4.0;

	/** Points in local metres (+X east, +Y north), the loop not closed: the point after the last is the first. */
	TArray<FVector2d> Centre;
	TArray<FVector2d> Line;
	/** Unit left normal of the centre per point (the line sits Offset along it). */
	TArray<FVector2d> Left;
	TArray<double> Offset;
	/** Distance along the line from point 0 (m), signed curvature (1/m, + turning left) and planned speed (m/s). */
	TArray<double> S, Kappa, Speed;
	double LengthM = 0.0;
	TArray<FOsdsLineCorner> Corners;

	bool IsValid() const { return Line.Num() >= 8 && LengthM > 0.0; }

	/**
	 * Builds the line round a closed loop (local metres; the last point may repeat the first) of the given
	 * paved width, starting at the loop point nearest StartM and running toward StartDir.
	 */
	bool Build(const TArray<FVector2d>& LoopM, double WidthM, const FVector2d& StartM, const FVector2d& StartDir, const FOsdsLineCar& Car);

	/** The speed plan alone, for the current Line (Kappa set): used by Build and by a race car's own skill. */
	void PlanSpeed(const FOsdsLineCar& Car, TArray<double>& OutSpeed) const;

	/** Index of the line point nearest P, searched near Hint when Hint is valid (a car moves a little per frame). */
	int32 Nearest(const FVector2d& P, int32 Hint = INDEX_NONE) const;
	/** Wraps any index onto the loop. */
	int32 Wrap(int32 I) const { const int32 N = Line.Num(); return N > 0 ? ((I % N) + N) % N : 0; }
	/** The next corner whose apex lies ahead of distance S (wrapping round the lap), or null. */
	const FOsdsLineCorner* NextCorner(double S) const;
	/** Distance from S forward to T, round the lap (0..LengthM). */
	double Ahead(double FromS, double ToS) const;
	/** The planned lap's time (s): each step at the mean of its two ends' speeds. */
	double LapTimeS() const;
	/** Distance along the line (m) of the point nearest P: the nearest point, moved along its segment. */
	double ProjectS(const FVector2d& P, int32 Index) const;
};

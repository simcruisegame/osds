// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsCarDefinition;
struct FOsdsTrack;

/** What a car can do, for the line's speed plan: grip, brakes, power and drag (SI units). */
struct OSDS_API FOsdsLineCar
{
	/** Sustained cornering, in g (a street car on street tyres about 0.9; estimate from the car's skidpad). */
	double GripG = 0.9;
	/** Share of the grip lost for each extra car weight of load on the tyres (a steep banking); 0: none. */
	double LoadSensitivity = 0.0;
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

	/** The same car on a wet track: grip and brakes less the asphalt's wet loss (0.3, as AOsdsWorldTile gives the tyres) times WetShare 0..1. */
	FOsdsLineCar InRain(double WetShare) const
	{
		FOsdsLineCar Wet = *this;
		const double Left = 1.0 - 0.3 * FMath::Clamp(WetShare, 0.0, 1.0);
		Wet.GripG *= Left;
		Wet.BrakeG *= Left;
		return Wet;
	}
};

/**
 * The road under a racing line: its bank and its height, asked for at each point of the line. Without one
 * the line is planned on a flat road.
 */
struct OSDS_API FOsdsLineSurface
{
	/**
	 * At a point (the line's local metres, +X east, +Y north) with the line's left there (unit): the bank
	 * (rad, + when the road falls to the line's left, so a left-hander is banked for the car) and the road's
	 * height (m; NaN when not known, the line then has no slopes). False: no surface here (the line is flat).
	 */
	TFunction<bool(const FVector2d& PointM, const FVector2d& LeftDir, double& OutBankRad, double& OutHeightM)> At;

	/**
	 * A banked oval's surface from the track data (data/tracks/tracks.json: the published or measured
	 * banking round the loop; data/tracks/surfaces.json: the centre heights from USGS 3DEP), about the
	 * track's start. False for a track with no banking in the data (the road courses): their slopes are
	 * known only where the ground is loaded, so their lines stay flat.
	 */
	static bool ForTrack(const FOsdsTrack& Track, FOsdsLineSurface& Out);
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
 *
 * On a banked or sloping road (BankRad, GradeRad; empty on a flat one) the three passes use the banked
 * turn with friction of any mechanics text (for example Halliday, Resnick and Walker, Fundamentals of
 * Physics, "banked curves"): with the bank B toward the inside of a turn of curvature k, the tyres carry
 * N = g cos(slope) cos B + v^2 k sin B per unit mass and must give v^2 k cos B - g cos(slope) sin B
 * sideways, so the grip limit is v^2 = g cos(slope) (sin B + mu cos B) / (k (cos B - mu sin B)). The slope
 * adds g sin(slope) to the braking uphill and takes it from the drive.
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
	/**
	 * The road at each point, or empty for a flat road: the bank (rad, + falling to the line's left) and the
	 * slope along the line (rad, + uphill the racing way).
	 */
	TArray<double> BankRad, GradeRad;
	TArray<FOsdsLineCorner> Corners;

	bool IsValid() const { return Line.Num() >= 8 && LengthM > 0.0; }

	/**
	 * Builds the line round a closed loop (local metres; the last point may repeat the first) of the given
	 * paved width, starting at the loop point nearest StartM and running toward StartDir.
	 */
	bool Build(const TArray<FVector2d>& LoopM, double WidthM, const FVector2d& StartM, const FVector2d& StartDir, const FOsdsLineCar& Car,
		const FOsdsLineSurface* Surface = nullptr);

	/** What presses the tyres on the road at point I at speed V (m/s^2 per unit mass): g on a flat road, more on a banking at speed. */
	double NormalAccel(int32 I, double V) const;
	/** The share (0 to 1) of a car's grip (GripG, its friction in g) the corner at point I takes at speed V: v^2 k / (mu g) on a flat road. */
	double GripUse(double GripG, int32 I, double V) const;
	/** The fastest a car of this grip holds the curve at point I (m/s; very large on a straight or where the banking alone holds it). */
	double GripLimitSpeed(double GripG, int32 I) const;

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

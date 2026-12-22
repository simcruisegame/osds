// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * Cheaper physics for a race car that nothing is near (#284). The world keeps its 360 steps a second for every
 * car: the body, its contacts and the lap clock lose nothing. What a far car does less often is its own model
 * (the tyres' ground rays, springs, tyres, engine): once every HoldSteps steps, over the time of all of them,
 * with the wheels and driveline still at 360 a second inside it. The force it gives is held for those steps, so
 * the push on the body, the heat and the fuel all cover the same time as at the full rate.
 * A change of rate waits for the end of the held steps (at most 5.6 ms), so nothing is counted twice or missed.
 * The player's car is never far. The numbers are estimates.
 * Whether this is cheap enough is read from the whole physics step (FOsdsPhysicsClock, the PHYSICSCARS log line),
 * not from the cars' models alone. osds.Vehicle.FarRays 1 is the next saving if it is not.
 */
namespace OsdsFarPhysics
{
	/** The model runs on every third step: 120 a second. */
	inline constexpr int32 HoldSteps = 3;
	/** Cars that could come this close (m, body to body) within LookAheadS are near. The margin covers what two cars
	 *  can do in that time that their speeds do not show yet: 2 g apart for 0.5 s is 2.5 m. The look ahead is five
	 *  times the longest frame the physics catches up on (0.1 s). */
	inline constexpr double LookAheadS = 0.5;
	inline constexpr double CarMarginM = 3.5;
	/** A wall this close beside the car (m), or this close ahead, is near; more when the car moves toward it. */
	inline constexpr double WallSideM = 1.0;
	inline constexpr double WallAheadM = 3.0;
	inline constexpr double WallAheadS = 0.3;
	/** Slower than this (m/s) the way the car points stands for the way it goes. */
	inline constexpr double WallWayMps = 1.0;
	/** The car follows its nose while it goes within 10 degrees of it; past that it slides. */
	inline constexpr double NoseCos = 0.985;
	/** A path that bends this far (m) off a straight line is looked along in two parts. */
	inline constexpr double PathBendM = 0.1;
	/** With osds.Vehicle.FarRays 1, every how many model runs a far car still looks under the whole tread: 30 times a
	 *  second, 2 m apart at 60 m/s. Kerbs at a track are longer. */
	inline constexpr int32 WholeTreadEvery = 4;
	/** Nothing near for this long (s) before a car goes to the lower rate, so it does not go back and forth. */
	inline constexpr double SettleS = 0.5;
	/** Below this speed (m/s) the tyres hold a car almost still: full rate. */
	inline constexpr double MinSpeedMps = 5.0;
	/** A speed change this far off what the car's own forces give (m/s^2) is a touch: full rate. */
	inline constexpr double TouchMps2 = 1.0;

	enum class EMode : uint8
	{
		/** Full rate: the player's car, and any car near another car or a wall. */
		Near,
		/** Nothing near. */
		Far,
		/** A race car parked out of sight, where no ground is loaded: it is put back on its spot every frame. */
		Unseen,
	};

	/** The least distance between two points that keep their speeds, over the next LookAheadS. */
	inline double ClosestM(const FVector3d& ApartM, const FVector3d& RelativeMps)
	{
		const double Speed2 = RelativeMps.SizeSquared();
		const double At = Speed2 > 1.0e-6 ? FMath::Clamp(-ApartM.Dot(RelativeMps) / Speed2, 0.0, LookAheadS) : 0.0;
		return (ApartM + RelativeMps * At).Size();
	}

	/** Each radius is half the car's length: a circle round the car, so it is generous side by side. */
	inline bool AreCarsNear(const FVector3d& AM, const FVector3d& AMps, double ARadiusM, const FVector3d& BM, const FVector3d& BMps, double BRadiusM)
	{
		return ClosestM(BM - AM, BMps - AMps) < ARadiusM + BRadiusM + CarMarginM;
	}

	/** How far to look for a wall beside the car, from its side (m), at its speed toward that side. */
	inline double SideReachM(double TowardMps) { return WallSideM + FMath::Max(TowardMps, 0.0) * LookAheadS; }
	inline double AheadReachM(double SpeedMps) { return WallAheadM + FMath::Max(SpeedMps, 0.0) * WallAheadS; }

	/** The turn (rad/s) the car's path keeps: its own, or none for a car that slides or goes backwards (looked at straight ahead). */
	inline FVector3d PathTurn(const FVector3d& Mps, const FVector3d& Forward, const FVector3d& RadPerS)
	{
		return Mps.Dot(Forward) > NoseCos * Mps.Size() ? RadPerS : FVector3d::ZeroVector;
	}

	/**
	 * How far a point of the car, OffsetM from its middle, moves in AfterS while the car keeps its speed and its turn.
	 * A straight look ahead meets the outer wall of every banked turn: at 55 m/s it is 19.5 m long, 2.6 m outside a
	 * 74 m circle. A car that stops turning shows it within a frame, in its turn and in its speed toward the wall
	 * (SideReachM); at 55 m/s on that circle it needs 0.22 s for the metre that WallSideM keeps.
	 */
	inline FVector3d PathM(const FVector3d& OffsetM, const FVector3d& Mps, const FVector3d& TurnRadPerS, double AfterS)
	{
		const FVector3d PointMps = Mps + TurnRadPerS.Cross(OffsetM);
		return PointMps * AfterS + TurnRadPerS.Cross(PointMps) * (0.5 * AfterS * AfterS);
	}

	/** Did something else than the car's own forces and gravity change its speed over a step? */
	inline bool WasTouched(const FVector3d& ExpectedMps, const FVector3d& ActualMps, double StepS)
	{
		return (ActualMps - ExpectedMps).SizeSquared() > FMath::Square(TouchMps2 * StepS);
	}
}

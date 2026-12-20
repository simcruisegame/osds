// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/** Water against the car: a soaked road at speed, and a lake or river it drives into (4.2). SI units. Any thread. */
namespace OsdsWaterForces
{
	/**
	 * The speed (m/s) at which a rolling tyre rides up on standing water: 10.35 sqrt(psi) mph
	 * (Horne and Dreher, NASA TN D-2056, 1963). 32 psi: 58.5 mph.
	 */
	inline double AquaplaneSpeedMps(double TyrePsi) { return 0.44704 * 10.35 * FMath::Sqrt(FMath::Max(TyrePsi, 1.0)); }

	/**
	 * The share of the wet grip a tyre still has. Wetness: 0 dry to 1 soaked; the tread clears the film of a road less
	 * than half wet. The loss grows from 0.8 to 1.3 of the aquaplaning speed, to 40 % (estimate: a treaded tyre on rain
	 * water, not a bald one on a flooded runway). The rear tyres follow in the fronts' cleared tracks: 60 % of it (estimate).
	 */
	inline double AquaplaneGrip(double SpeedMps, double TyrePsi, double Wetness, bool bRear)
	{
		const double Film = FMath::Clamp((Wetness - 0.5) * 2.0, 0.0, 1.0);
		if (Film <= 0.0) return 1.0;
		const double Onset = AquaplaneSpeedMps(TyrePsi);
		return 1.0 - 0.4 * (bRear ? 0.6 : 1.0) * Film * FMath::SmoothStep(0.8 * Onset, 1.3 * Onset, FMath::Abs(SpeedMps));
	}

	/**
	 * Water DepthM deep (over the ground the tyres stand on) holding back a car: 1/2 rho v^2 Cd A, Cd 1.0 for a blunt
	 * body, over 1.8 m of width and at most 1.4 m of height (estimates). Never more than half the speed a step.
	 */
	inline FVector3d DragN(const FVector3d& VelocityMps, double DepthM, double MassKg, double Dt)
	{
		const double Speed = VelocityMps.Size();
		const double Area = 1.8 * FMath::Clamp(DepthM, 0.0, 1.4);
		if (Speed < 0.01 || Area <= 0.0) return FVector3d::ZeroVector;
		return -VelocityMps / Speed * FMath::Min(0.5 * 1000.0 * 1.0 * Area * Speed * Speed, 0.5 * MassKg * Speed / FMath::Max(Dt, 1.0e-4));
	}

	/**
	 * The lift of the water (N, up): what the body pushes aside above its 0.15 m of ground clearance, 45 % of its
	 * 1.8 x 4.3 m plan (the rest fills with water; estimates), at most half the weight: it wades, it is no boat.
	 */
	inline double LiftN(double DepthM, double MassKg)
	{
		return FMath::Min(1000.0 * 9.81 * 0.45 * 1.8 * 4.3 * FMath::Max(DepthM - 0.15, 0.0), 0.5 * MassKg * 9.81);
	}
}

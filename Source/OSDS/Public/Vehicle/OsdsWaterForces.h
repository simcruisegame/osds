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
	 * The speed (m/s) at which a tyre rides up in water DepthMm deep: Gallaway and others, Tentative Pavement and Geometric Design
	 * Criteria for Minimizing Hydroplaning (FHWA-RD-79-31, 1979), equation 3, at a spin-down of 10 %. Pressure in psi, tread in 32nds of an
	 * inch, water and texture (TextureMm) in inches: V = SD^0.04 P^0.3 (TD + 1)^0.06 A, mph. The data ends at 0.7 in of water.
	 */
	inline double PuddleAquaplaneMps(double TyrePsi, double DepthMm, double TreadMm, double TextureMm = 0.7)
	{
		const double Wd = FMath::Pow(FMath::Clamp(DepthMm / 25.4, 0.01, 0.7), 0.06);
		const double A = FMath::Max(10.409 / Wd + 3.507, (28.952 / Wd - 7.817) * FMath::Pow(FMath::Max(TextureMm, 0.05) / 25.4, 0.14));
		return 0.44704 * FMath::Pow(10.0, 0.04) * FMath::Pow(FMath::Max(TyrePsi, 1.0), 0.3) * FMath::Pow(FMath::Max(TreadMm, 0.0) / 0.79375 + 1.0, 0.06) * A;
	}

	/**
	 * The share of the wet grip left in a puddle. The loss starts at 0.9 of that speed and is whole at 1.3 of it, as for the film. How much can go
	 * depends on what the tread cannot take in: nothing under 1 mm, 85 % in water as deep as the tread and 1 mm more (estimates).
	 */
	inline double PuddleGrip(double SpeedMps, double TyrePsi, double DepthMm, double TreadMm)
	{
		const double Much = 0.85 * FMath::SmoothStep(1.0, 1.0 + FMath::Max(TreadMm, 1.0), DepthMm);
		if (Much <= 0.0) return 1.0;
		const double Onset = PuddleAquaplaneMps(TyrePsi, DepthMm, TreadMm);
		return 1.0 - Much * FMath::SmoothStep(0.9 * Onset, 1.3 * Onset, FMath::Abs(SpeedMps));
	}

	/**
	 * What a puddle holds one rolling tyre back with (N, against the way the tyre goes over the ground): 1/2 rho V^2 Cd S, Cd 0.75 for one tyre
	 * and S the depth times the tyre's width (AMJ 25X1591, as quoted in ICAS 2000 paper 663). Past the aquaplaning speed the drag
	 * falls there; here it only stops growing (estimate). Never more than a quarter of the speed a step.
	 */
	inline FVector3d PuddleDragN(const FVector3d& OverGroundMps, double DepthM, double TyreWidthM, double TyrePsi, double MassKg, double Dt)
	{
		const double Speed = OverGroundMps.Size();
		if (Speed < 0.1 || DepthM <= 0.0) return FVector3d::ZeroVector;
		const double V = FMath::Min(Speed, AquaplaneSpeedMps(TyrePsi));
		return -OverGroundMps / Speed * FMath::Min(0.5 * 1000.0 * 0.75 * DepthM * TyreWidthM * V * V, 0.0625 * MassKg * Speed / FMath::Max(Dt, 1.0e-4));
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

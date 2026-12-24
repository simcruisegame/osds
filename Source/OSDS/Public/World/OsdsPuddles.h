// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The water that stands on a wet road, for the tyres: the same puddles the asphalt shader draws (OsdsWorldResources, "Rain"), so a
 * wheel splashes where the eye sees one. The field is the shader's own noise in the same 32-bit arithmetic (FSC and FEB). Any thread.
 */
namespace OsdsPuddles
{
	/** Water starts to stand where the road lies this low, and covers it wholly from here on (the shader's two limits). */
	inline constexpr double EdgeLow = 0.93, FullLow = 0.82;
	/** A wheel path of an ordinary road lies this much lower than the lane beside it (in the field's units; the shader has the same). Estimate. */
	inline constexpr double RutLow = 0.10;
	/** mm of water for one unit below the edge, and the deepest. Estimates: ruts over about 5 mm (0.2 in) are where wet roads are known to pond. */
	inline constexpr double MmPerLow = 20.0, DeepestMm = 8.0;

	/** The shader's value noise at world texture metres M: -0.5 to 0.5 on a lattice of about WaveM metres. */
	OSDS_API double Noise(const FVector2d& M, double WaveM, float Salt);
	/** How high the road lies: 1 on average, under EdgeLow a low spot. */
	OSDS_API double Low(const FVector2d& M);
	/** How much of a wheel path this is (0-1): AcrossM from the centre line of a carriageway HalfM wide each side. */
	OSDS_API double Rut(double AcrossM, double HalfM);
	/** The depth (m): Wetness is the environment's road water (0-1), SlopeXY the level part of the ground's normal (a steep road drains). */
	OSDS_API double DepthM(const FVector2d& M, double RutShare, double Wetness, double SlopeXY);
	/** osds.Vehicle.Puddles. */
	OSDS_API bool IsOn();
}

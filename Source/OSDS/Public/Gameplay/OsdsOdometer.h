// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The car's own odometer: fed once on each physics step with the body's speed, so a reset, a teleport
 * or the world's origin moving adds nothing (they change the place, not the speed). Pure.
 */
struct OSDS_API FOsdsOdometer
{
	/** Fewer wheels than this on the ground: a jump or a roll, not driving. */
	static constexpr int32 MinWheelsDown = 2;
	/** Slower than this (m/s) the car stands: the solver's small creep is not a drive. */
	static constexpr double MinSpeedMps = 0.2;

	double DistanceM = 0.0;
	double TimeS = 0.0;

	void Step(int32 WheelsDown, double SpeedMps, double StepS)
	{
		if (WheelsDown < MinWheelsDown || !(SpeedMps >= MinSpeedMps) || !(StepS > 0.0)) return;
		DistanceM += SpeedMps * StepS;
		TimeS += StepS;
	}
};

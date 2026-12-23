// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class AOsdsEnvironment;
class UMaterialInstanceDynamic;

/**
 * What the weather and the road leave on a car's paint: water that beads and dries, dust that gathers with the distance
 * and goes in the rain. The car master materials draw it (their Weather parameter); the paint's own colour is not touched.
 * osds.Cars.RichPaint 0: none of it, and flakes only from close by, as in 4.3.
 */
struct OSDS_API FOsdsCarWeather
{
	/** 0 dry, 1 beads all over. */
	double Wet = 0.0;
	/** The dirt a car shows, 1 as it comes from the car data. */
	double Dust = 1.0;

	static constexpr double CleanDust = 0.35;
	static constexpr double MostDust = 2.0;

	/** The player's car, a moment on. */
	void Step(double DeltaS, double RainMmPerH, double SpeedMps, double RoadWetness);
	/** Cars nobody follows (traffic, parked): what the road's own water says. */
	static FOsdsCarWeather Of(double RoadWetness);

	/** The material's Weather parameter, in steps of 1/32, so a car's materials change seldom. */
	FLinearColor Parameter() const;
	static bool IsOn();
	static void Set(UMaterialInstanceDynamic* Material, const FLinearColor& Parameter);
};

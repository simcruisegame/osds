// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsSpeedUnits.h"

/**
 * The arithmetic of the physics view (FOsdsPhysicsView): how much of a tyre's limit is used, which colour
 * says so, how long an arrow is, and what a label says. No drawing here, so the tests can read it.
 */
namespace OsdsPhysicsViewRules
{
	/** A tyre is at its limit from this share on: the warning red starts here and nowhere lower. */
	inline constexpr double AtLimit = 0.97;
	/** Drag and downforce are left out below these (N): no arrows that mean nothing at town speed (estimate by eye). */
	inline constexpr double MinAirN = 150.0;
	/** A wake is named when it takes this share of the drag away. */
	inline constexpr double WakeShare = 0.03;

	/**
	 * The most a tyre gives in the direction of (Along, Across): the tyre model's own rule, an ellipse in the
	 * direction cosines (OsdsDynamics::TmeasyCombined, as Chrono's ChTMeasyTire blends its peaks).
	 */
	OSDS_API double LimitToward(double Along, double Across, double LimitForwardN, double LimitSideN);

	/**
	 * Share of the tyre's limit in use, 0..1. Below the slip peak it is the force over the limit in the force's
	 * direction. Past the peak the tyre slides: its force falls, but no more is to be had, so it reads 1.
	 */
	OSDS_API double LimitShare(double ForwardN, double SideN, double LimitForwardN, double LimitSideN,
		double SlipRatio, double PeakSlipRatio, double SlipAngleDeg, double PeakSlipAngleDeg);

	/** Sky blue with grip to spare, lane amber when most is used, warning red only from AtLimit. */
	OSDS_API FLinearColor ShareColor(double Share);
	OSDS_API FLinearColor LaneAmber();
	OSDS_API FLinearColor EdgeLine();
	OSDS_API FLinearColor SkyBlue();
	OSDS_API FLinearColor LimitRed();

	/** The load (N) drawn at the reference size: a quarter of the weight, and of half the downforce at 70 m/s. */
	OSDS_API double ReferenceLoadN(double MassKg, double DownforceAreaM2);

	/** One step of a first-order follow of Target. Dt 0 (a paused game) holds the value. */
	OSDS_API double Follow(double Now, double Target, double Dt, double TimeConstantS);

	/** "640 lb" or "290 kg", to the nearest 10. */
	OSDS_API FString ForceText(double ForceN, EOsdsSpeedUnits Units);
	/** "185°F" or "85°C", to the nearest 5 or 2. */
	OSDS_API FString TempText(double Celsius, EOsdsSpeedUnits Units);
	/** "SLIP 12°"; empty under 2 degrees, and 90 at the most (a tyre sliding straight sideways). */
	OSDS_API FString SlipText(double SlipAngleDeg);
	/** "FORCE 0.9 g". */
	OSDS_API FString TotalText(double ForceN, double MassKg);
	/** "SLIPSTREAM 28% LESS DRAG"; empty in clean air. */
	OSDS_API FString WakeText(double DragShare);
}

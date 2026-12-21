// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * When the drive tells the driver how to get going again: a stalled engine (press the start
 * button) or a car that is stuck, spun or on its side (put it back on the track). Pure, so the
 * rules are tested without a world; the player controller feeds it each frame.
 */
struct FOsdsDriveHints
{
	enum class EHint : uint8 { None, Stalled, Stuck };

	/** A stalled engine shows its hint after this long (s), then again every RepeatS while it stays stalled. */
	static constexpr double StallDelayS = 0.6;
	static constexpr double RepeatS = 4.0;
	/** Stuck: under StuckSpeedMps with the throttle down for StuckDelayS, or tipped past 60 degrees for TippedDelayS. */
	static constexpr double StuckSpeedMps = 1.5;
	static constexpr double StuckDelayS = 4.0;
	static constexpr double TippedDelayS = 2.0;

	/**
	 * One frame. bQuiet: a menu, a race countdown or a replay; nothing counts. UpZ: the car's up
	 * axis, Z part (1 upright, 0 on its side). Returns the hint to show now, or None.
	 */
	EHint Step(double DeltaS, bool bQuiet, bool bStalled, double SpeedMps, double Throttle, double UpZ)
	{
		if (bQuiet)
		{
			Reset();
			return EHint::None;
		}
		if (bStalled)
		{
			StuckS = 0.0;
			TippedS = 0.0;
			StalledS += DeltaS;
			if (StalledS >= NextStallS)
			{
				NextStallS = StalledS + RepeatS;
				return EHint::Stalled;
			}
			return EHint::None;
		}
		StalledS = 0.0;
		NextStallS = StallDelayS;
		StuckS = SpeedMps < StuckSpeedMps && Throttle > 0.3 ? StuckS + DeltaS : 0.0;
		TippedS = UpZ < 0.5 ? TippedS + DeltaS : 0.0;
		const bool bStuck = StuckS >= StuckDelayS || TippedS >= TippedDelayS;
		if (!bStuck)
		{
			NextStuckS = 0.0;
			return EHint::None;
		}
		const double Held = FMath::Max(StuckS, TippedS);
		if (Held >= NextStuckS)
		{
			NextStuckS = Held + RepeatS;
			return EHint::Stuck;
		}
		return EHint::None;
	}

	void Reset()
	{
		StalledS = 0.0;
		NextStallS = StallDelayS;
		StuckS = 0.0;
		TippedS = 0.0;
		NextStuckS = 0.0;
	}

private:
	double StalledS = 0.0;
	double NextStallS = StallDelayS;
	double StuckS = 0.0;
	double TippedS = 0.0;
	double NextStuckS = 0.0;
};

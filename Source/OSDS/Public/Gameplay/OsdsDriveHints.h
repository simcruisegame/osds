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
	 * One frame. bQuiet: a menu or a replay; nothing counts. bOnGrid: waiting for a race's lights, where standing
	 * still is right (no stuck hint) and a stalled engine still is not. UpZ: the car's up
	 * axis, Z part (1 upright, 0 on its side). Returns the hint to show now, or None.
	 */
	EHint Step(double DeltaS, bool bQuiet, bool bStalled, double SpeedMps, double Throttle, double UpZ, bool bOnGrid = false)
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
		if (bOnGrid)
		{
			StuckS = TippedS = NextStuckS = 0.0;
			return EHint::None;
		}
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

/** What the driver drives with now: the hints name its buttons. */
enum class EOsdsDriveDevice : uint8 { Keyboard, Pad, Wheel };

/**
 * The hints' words for each device. A wheel is read for its rim, pedals and paddles only (FOsdsWheelReading has no other
 * button), so its hints name the pedals and the key on the keyboard.
 */
namespace OsdsDriveHintText
{
	/** bHoldClutch: the driver's own clutch, in gear: the start needs it down. */
	inline FString Stalled(EOsdsDriveDevice Device, bool bHoldClutch)
	{
		switch (Device)
		{
		case EOsdsDriveDevice::Pad: return bHoldClutch ? TEXT("Engine stalled: hold A and press D-pad left to start") : TEXT("Engine stalled: press D-pad left to start");
		case EOsdsDriveDevice::Wheel: return bHoldClutch ? TEXT("Engine stalled: clutch down, then I on the keyboard to start") : TEXT("Engine stalled: press I on the keyboard to start");
		default: return bHoldClutch ? TEXT("Engine stalled: hold Shift and press I to start") : TEXT("Engine stalled: press I to start");
		}
	}
	inline FString Stuck(EOsdsDriveDevice Device, bool bRace)
	{
		return FString::Printf(TEXT("Stuck? Press %s to get back on the %s"), Device == EOsdsDriveDevice::Pad ? TEXT("View") : Device == EOsdsDriveDevice::Wheel ? TEXT("R on the keyboard") : TEXT("R"),
			bRace ? TEXT("track") : TEXT("road"));
	}
	/** Where the menus are, once a session. */
	inline FString Menus(EOsdsDriveDevice Device)
	{
		switch (Device)
		{
		case EOsdsDriveDevice::Pad: return TEXT("Menu: map and settings  ·  D-pad right: tune the car");
		case EOsdsDriveDevice::Wheel: return TEXT("On the keyboard: Tab for the map and settings, F4 to tune the car");
		default: return TEXT("Tab: map and settings  ·  F4: tune the car");
		}
	}
	/** Under a new place's name: how to go, and how to go elsewhere. */
	inline FString DriveOff(EOsdsDriveDevice Device)
	{
		switch (Device)
		{
		case EOsdsDriveDevice::Pad: return TEXT("RT to accelerate  ·  Menu to go somewhere else");
		case EOsdsDriveDevice::Wheel: return TEXT("Throttle pedal to go  ·  / on the keyboard to go somewhere else");
		default: return TEXT("W to accelerate  ·  / to go somewhere else");
		}
	}
	inline FString Manual(EOsdsDriveDevice Device, bool bAutoClutch)
	{
		switch (Device)
		{
		case EOsdsDriveDevice::Pad: return bAutoClutch ? TEXT("Manual · RB and LB to shift, the clutch is automatic") : TEXT("Manual · hold A for the clutch, RB for first gear");
		case EOsdsDriveDevice::Wheel: return bAutoClutch ? TEXT("Manual · paddles to shift, the clutch is automatic") : TEXT("Manual · clutch down, right paddle for first gear");
		default: return bAutoClutch ? TEXT("Manual · E and Q to shift, the clutch is automatic") : TEXT("Manual · hold Shift for the clutch, E for first gear");
		}
	}
}

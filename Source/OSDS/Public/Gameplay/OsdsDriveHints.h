// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsControls.h"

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
 * button), so its hints name the pedals and the key on the keyboard. The keys are the player's own (OsdsControls).
 */
namespace OsdsDriveHintText
{
	/** bHoldClutch: the driver's own clutch, in gear: the start needs it down. */
	inline FString Stalled(EOsdsDriveDevice Device, bool bHoldClutch)
	{
		using OsdsControls::Fill;
		switch (Device)
		{
		case EOsdsDriveDevice::Pad: return Fill(bHoldClutch ? TEXT("Engine stalled: hold {pad:Clutch} and press {pad:StartEngine} to start") : TEXT("Engine stalled: press {pad:StartEngine} to start"));
		case EOsdsDriveDevice::Wheel: return Fill(bHoldClutch ? TEXT("Engine stalled: clutch down, then {key:StartEngine} on the keyboard to start") : TEXT("Engine stalled: press {key:StartEngine} on the keyboard to start"));
		default: return Fill(bHoldClutch ? TEXT("Engine stalled: hold {key:Clutch} and press {key:StartEngine} to start") : TEXT("Engine stalled: press {key:StartEngine} to start"));
		}
	}
	inline FString Stuck(EOsdsDriveDevice Device, bool bRace)
	{
		return FString::Printf(TEXT("Stuck? Press %s to get back on the %s"), *OsdsControls::Fill(Device == EOsdsDriveDevice::Pad ? TEXT("{pad:Recover}")
			: Device == EOsdsDriveDevice::Wheel ? TEXT("{key:Recover} on the keyboard") : TEXT("{key:Recover}")), bRace ? TEXT("track") : TEXT("road"));
	}
	/** Where the menus are, once a session. */
	inline FString Menus(EOsdsDriveDevice Device)
	{
		switch (Device)
		{
		case EOsdsDriveDevice::Pad: return OsdsControls::Fill(TEXT("{pad:ToggleAtlas}: map and settings  ·  {pad:Tuning}: tune the car"));
		case EOsdsDriveDevice::Wheel: return OsdsControls::Fill(TEXT("On the keyboard: {key:ToggleAtlas} for the map and settings, {key:Tuning} to tune the car"));
		default: return OsdsControls::Fill(TEXT("{key:ToggleAtlas}: map and settings  ·  {key:Tuning}: tune the car"));
		}
	}
	/** Under a new place's name: how to go, and how to go elsewhere. */
	inline FString DriveOff(EOsdsDriveDevice Device)
	{
		switch (Device)
		{
		case EOsdsDriveDevice::Pad: return OsdsControls::Fill(TEXT("{pad:ThrottlePad} to accelerate  ·  {pad:ToggleAtlas} to go somewhere else"));
		case EOsdsDriveDevice::Wheel: return OsdsControls::Fill(TEXT("Throttle pedal to go  ·  {key:FindPlace} on the keyboard to go somewhere else"));
		default: return OsdsControls::Fill(TEXT("{key:ThrottleKey} to accelerate  ·  {key:FindPlace} to go somewhere else"));
		}
	}
	inline FString Manual(EOsdsDriveDevice Device, bool bAutoClutch)
	{
		switch (Device)
		{
		case EOsdsDriveDevice::Pad: return OsdsControls::Fill(bAutoClutch ? TEXT("Manual · {pad:ShiftUp} and {pad:ShiftDown} to shift, the clutch is automatic") : TEXT("Manual · hold {pad:Clutch} for the clutch, {pad:ShiftUp} for first gear"));
		case EOsdsDriveDevice::Wheel: return bAutoClutch ? TEXT("Manual · paddles to shift, the clutch is automatic") : TEXT("Manual · clutch down, right paddle for first gear");
		default: return OsdsControls::Fill(bAutoClutch ? TEXT("Manual · {key:ShiftUp} and {key:ShiftDown} to shift, the clutch is automatic") : TEXT("Manual · hold {key:Clutch} for the clutch, {key:ShiftUp} for first gear"));
		}
	}
}

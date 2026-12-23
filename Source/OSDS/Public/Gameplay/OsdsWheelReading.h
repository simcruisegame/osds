// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/** One frame of a USB racing wheel (steering wheel, pedals, paddles, shifter). */
struct FOsdsWheelReading
{
	/** Wheel rim position, -1 (full lock left) to 1 (full lock right). */
	double Wheel = 0.0;
	/** The wheel's rotation from centre to either lock, degrees (450 for a 900-degree wheel). */
	double HalfRotationDeg = 450.0;
	double Throttle = 0.0;
	double Brake = 0.0;
	double Clutch = 0.0;
	double Handbrake = 0.0;
	/** Paddles or sequential shifter: true on the frame a press starts. */
	bool bNextGear = false;
	bool bPreviousGear = false;
	/** H-pattern shifter gear (-1 reverse, 0 neutral, 1..), when the wheel has one. */
	bool bHasPatternShifter = false;
	int32 PatternShifterGear = 0;
	bool bHasClutch = false;
};

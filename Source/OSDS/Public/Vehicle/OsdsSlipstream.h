// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The air behind a race car: what a car gets from driving in another's wake, and what the car ahead gets
 * from being followed. Shape: scale-model stock cars in a wind tunnel gave the car behind its largest gain at about one
 * car length, still some at four, and the car ahead a gain up to about 1.5 lengths (reviewed in Fluids 2021, 6, 404,
 * https://mdpi.com/2311-5521/6/11/404); the car behind loses front downforce and the car ahead rear downforce
 * (Wikipedia, "Drafting (aerodynamics)"). The sizes below are estimates: no source read gives them for a full-size car.
 */
struct FOsdsAeroShare
{
	/** Shares of the car's own drag and of its front and rear downforce: 1 in clean air. */
	double Drag = 1.0;
	double Front = 1.0;
	double Rear = 1.0;
};

namespace OsdsSlipstream
{
	constexpr double TowDrag = 0.30;      // drag off in the best place (estimate)
	constexpr double TowFront = 0.22;     // front downforce off there (estimate)
	constexpr double TowRear = 0.08;      // rear downforce off there (estimate)
	constexpr double PushDrag = 0.05;     // drag off the car ahead with a car on its bumper (estimate)
	constexpr double PushRear = 0.05;     // rear downforce off it (estimate)
	constexpr double FadeLengths = 2.6;   // the tow falls to 1/e this many lengths past the best place (estimate)
	constexpr double HalfWidthM = 2.2;    // across: no tow this far to the side (about a car's width; estimate)

	/** 0..1: how much of the wake a car feels GapM behind another (nose to tail), AcrossM to its side. */
	inline double Wake(double GapM, double AcrossM, double CarLengthM)
	{
		if (GapM < 0.0 || CarLengthM <= 0.0) return 0.0;
		const double Side = 1.0 - FMath::SmoothStep(0.25 * HalfWidthM, HalfWidthM, FMath::Abs(AcrossM));
		const double Along = FMath::Exp(-FMath::Max(GapM / CarLengthM - 1.0, 0.0) / FadeLengths);
		return Side * (Along < 0.03 ? 0.0 : Along);
	}

	/** 0..1: how much a car GapM behind helps the car ahead. */
	inline double Push(double GapM, double AcrossM, double CarLengthM)
	{
		if (GapM < 0.0 || CarLengthM <= 0.0) return 0.0;
		const double Side = 1.0 - FMath::SmoothStep(0.25 * HalfWidthM, HalfWidthM, FMath::Abs(AcrossM));
		return Side * FMath::Clamp(1.0 - GapM / (1.5 * CarLengthM), 0.0, 1.0);
	}

	/** The car's air from the strongest wake ahead and the strongest push behind (they do not add up car by car). */
	inline FOsdsAeroShare Share(double WakeAhead, double PushBehind)
	{
		FOsdsAeroShare A;
		A.Drag = (1.0 - TowDrag * WakeAhead) * (1.0 - PushDrag * PushBehind);
		A.Front = 1.0 - TowFront * WakeAhead;
		A.Rear = (1.0 - TowRear * WakeAhead) * (1.0 - PushRear * PushBehind);
		return A;
	}
}

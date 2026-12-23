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
	/** A car alongside pulls this one toward it: side force per unit of dynamic pressure, m2, positive to this car's right. */
	double SideM2 = 0.0;
};

namespace OsdsSlipstream
{
	constexpr double TowDrag = 0.30;      // drag off in the best place (estimate)
	constexpr double TowFront = 0.22;     // front downforce off there (estimate)
	constexpr double TowRear = 0.08;      // rear downforce off there (estimate)
	constexpr double PushDrag = 0.05;     // drag off the car ahead with a car on its bumper (estimate)
	constexpr double PushRear = 0.05;     // rear downforce off it (estimate)
	constexpr double FadeLengths = 2.6;   // the tow falls to 1/e this many lengths past the best place (estimate)
	constexpr double SideDrag = 0.10;     // side draft: drag on the car whose rear quarter has another's nose beside it (estimate)
	constexpr double SidePullM2 = 0.15;   // and the pull toward that car, about 600 N at 180 mph (estimate)
	constexpr double SideNearM = 2.6;     // side draft: full with the cars' centres this far apart, about half a metre of air between them (estimate)
	constexpr double SideFarM = 3.6;      // and gone at this (estimate)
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

	/**
	 * Side draft, -1..1: a car beside this one with its nose at this one's rear quarter slows it (stock car drivers do it
	 * on purpose to pass). AheadM: the other car's centre ahead of this one's (negative behind), AcrossM: to this car's left.
	 * Full with the other car 0.6 of a length back, none level or a whole length back. The sign is the side it is on, + left.
	 */
	inline double SideDraft(double AheadM, double AcrossM, double CarLengthM)
	{
		if (CarLengthM <= 0.0 || FMath::Abs(AcrossM) < 1.2) return 0.0;
		const double Along = FMath::Clamp(1.0 - FMath::Abs(AheadM / CarLengthM + 0.6) / 0.5, 0.0, 1.0);
		const double Across = 1.0 - FMath::SmoothStep(SideNearM, SideFarM, FMath::Abs(AcrossM));
		return FMath::Sign(AcrossM) * Along * Across;
	}

	/** Adds a car's side draft to its air. */
	inline void AddSideDraft(FOsdsAeroShare& Air, double Draft)
	{
		Air.Drag *= 1.0 + SideDrag * FMath::Abs(Draft);
		Air.SideM2 = -SidePullM2 * Draft;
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

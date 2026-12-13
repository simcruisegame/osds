// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsJetControls
{
	double Throttle = 0.0;
	double Pitch = 0.0;
	double Roll = 0.0;
	double Yaw = 0.0;
	bool bBrake = false;
	/** 1 gear down (more drag), 0 up. */
	double GearDown = 1.0;
};

struct FOsdsJetStep
{
	double AirspeedMps = 0.0;
	double LiftN = 0.0;
	double DragN = 0.0;
	/** Angle of attack and sideslip, radians. */
	double AlphaRad = 0.0;
	double BetaRad = 0.0;
	/** 0 attached flow, 1 full stall. */
	double Stall = 0.0;
	double Mach = 0.0;
	double ThrustN = 0.0;
};

/** One light sport jet, in SI units. World +Z is up and local +X is forward. */
struct OSDS_API FOsdsSportJet
{
	FVector VelocityMps = FVector::ZeroVector;
	FQuat Attitude = FQuat::Identity;
	/** Set from the standard atmosphere at the jet's height before each step. */
	double SpeedOfSoundMps = 340.29;

	FOsdsJetStep Step(const FOsdsJetControls& Controls, bool bOnRunway, double AirDensityKgM3, const FVector& WindMps, double Dt);
	double WeightN() const;
	/** The engine's spooled thrust fraction, 0-1 (it lags the throttle). */
	double EngineSpool() const { return Engine; }

private:
	double Engine = 0.0;
};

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
};

struct FOsdsJetStep
{
	double AirspeedMps = 0.0;
	double LiftN = 0.0;
	double DragN = 0.0;
};

/** One light sport jet, in SI units. World +Z is up and local +X is forward. */
struct OSDS_API FOsdsSportJet
{
	FVector VelocityMps = FVector::ZeroVector;
	FQuat Attitude = FQuat::Identity;

	FOsdsJetStep Step(const FOsdsJetControls& Controls, bool bOnRunway, double AirDensityKgM3, const FVector& WindMps, double Dt);
	double WeightN() const;

private:
	double Engine = 0.0;
};

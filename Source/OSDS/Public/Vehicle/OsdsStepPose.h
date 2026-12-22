// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/** The car on one physics step: which step, how long a step is, and where the body was (world metres). */
struct OSDS_API FOsdsStepPose
{
	/** The count of physics steps this car has made. */
	int64 Step = 0;
	/** The fixed physics step (s): 1/360 in the game (AsyncFixedTimeStepSize). */
	double StepS = 0.0;
	FVector3d PositionM = FVector3d::ZeroVector;
	/** Speed along the car's nose (m/s). */
	double ForwardSpeedMps = 0.0;
	/** The game put the car here (ResetVehicle), however near: it did not drive from the pose before. */
	bool bReset = false;
};

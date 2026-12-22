// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

#include <atomic>

class UWorld;

/**
 * How long the whole physics step of a world takes (#284): the cars' own models, contacts, moving every body and
 * handing the results back, on the physics thread, from the start of each step to its end. The game's own changes
 * that a step takes in first (a moved or new body) come before the start and are not in it.
 */
class OSDS_API FOsdsPhysicsClock
{
public:
	/** Counts from the next whole step on, for as long as someone keeps the clock. Null without a physics scene. Game thread. */
	static TSharedPtr<FOsdsPhysicsClock> Start(UWorld& World);

	/** Time spent so far (s). Any thread. */
	double TotalS() const { return Total.load(std::memory_order_relaxed); }

private:
	void OnStepStart(double StepS);
	void OnStepEnd(double StepS);

	/** Physics thread only. */
	double StartedAtS = 0.0;
	std::atomic<double> Total{ 0.0 };
};

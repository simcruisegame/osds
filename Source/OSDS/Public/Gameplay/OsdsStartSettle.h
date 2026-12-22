// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The loading screen's last moment: the car is on the road, and the first frames of the new view (its
 * shadows, traffic, signals and sound) are long. The screen stays until CalmFrames frames in a row took less
 * than CalmMs, at most CapS. Pure: the clock comes from the caller (real seconds, one Step a frame).
 */
struct FOsdsStartSettle
{
	static constexpr double CalmMs = 50.0;
	static constexpr int32 CalmFrames = 2;
	/** From the end of the frame that placed the car (estimate: the frames after it took 0.2 to 0.3 s on 2026-12-22). */
	static constexpr double CapS = 1.5;

	/** The car was placed in this frame, or the start screen closed in it. */
	void Begin()
	{
		*this = FOsdsStartSettle();
		bOn = true;
	}
	void Cancel() { bOn = false; }
	bool IsOn() const { return bOn; }

	/** Once at the start of each frame after Begin's. True in the frame the loading screen goes. */
	bool Step(double NowS)
	{
		if (!bOn) return false;
		if (!bStepped)
		{
			// The frame that ended here is the one that placed the car: its length counts neither as calm nor against the cap.
			bStepped = true;
			FirstS = LastS = NowS;
			return false;
		}
		const double Ms = (NowS - LastS) * 1000.0;
		LastS = NowS;
		++Frames;
		LongestMs = FMath::Max(LongestMs, Ms);
		Calm = Ms < CalmMs ? Calm + 1 : 0;
		if (Calm < CalmFrames && NowS - FirstS < CapS) return false;
		bOn = false;
		return true;
	}

	/** For the log: the frames waited, the longest of them, and the whole wait. */
	int32 Frames = 0;
	double LongestMs = 0.0;
	double WaitedS() const { return LastS - FirstS; }
	bool IsCalm() const { return Calm >= CalmFrames; }

private:
	bool bOn = false;
	bool bStepped = false;
	int32 Calm = 0;
	double FirstS = 0.0;
	double LastS = 0.0;
};

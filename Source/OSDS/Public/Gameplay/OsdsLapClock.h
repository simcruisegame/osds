// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsLapTimer.h"
#include "Vehicle/OsdsStepPose.h"

/**
 * The lap timer's clock: the count of physics steps times the fixed step, with the car's place taken on
 * each physics step. It never reads the game's time or its time dilation, so a long frame (a stall) and
 * slow motion give the same lap time: the lap is as long as the physics the car drove through.
 *
 * Pure C++ (no world). The caller hands over the poses the physics made since the last frame, in order;
 * the clock turns each into one FOsdsLapSample.
 *
 * The world's floating origin: when the world moves (AOsdsWorldStreamer::Rebase) the game tells the clock
 * the offset. Poses the physics made before it took the move are shifted by it; the jump in the poses
 * that matches the offset is the move arriving, not a reset.
 */
class OSDS_API FOsdsLapClock
{
public:
	/** A car does not move this far in one step: further is the game moving it (rule 5), as the old frame rule (20 m + 120 m/s). */
	static constexpr double JumpM = 20.0;
	static constexpr double JumpSpeedMps = 120.0;

	/** A new car or a new sim: the next pose starts fresh (and is a reset for the lap). */
	void Reset()
	{
		bHavePrev = false;
		PendingShiftM = FVector3d::ZeroVector;
	}
	/** The world moved by this much (m): a point at P is now at P + Offset. */
	void NoteWorldShift(const FVector3d& OffsetM) { if (bHavePrev) PendingShiftM += OffsetM; }

	/** The lap time of a step (s). */
	static double TimeOf(const FOsdsStepPose& Pose) { return double(Pose.Step) * Pose.StepS; }

	/**
	 * One sample per pose. ToLonLat turns a world position (m, in the world as it is now) into lon, lat.
	 * bOnTrack is the car's surface now (looked up ten times a second), given to every sample.
	 */
	void Feed(TConstArrayView<FOsdsStepPose> Poses, bool bOnTrack,
		TFunctionRef<void(const FVector3d& WorldM, double& OutLon, double& OutLat)> ToLonLat,
		TFunctionRef<void(const FOsdsLapSample&)> Out)
	{
		for (const FOsdsStepPose& Pose : Poses)
		{
			bool bReset = !bHavePrev || Pose.bReset;
			if (bHavePrev)
			{
				const int64 Steps = Pose.Step - Prev.Step;
				if (Steps <= 0)
				{
					// The count went back: another sim. No shift is owed to it.
					bReset = true;
					PendingShiftM = FVector3d::ZeroVector;
				}
				else
				{
					const double Limit = JumpM + JumpSpeedMps * double(Steps) * Pose.StepS;
					const FVector3d Moved = Pose.PositionM - Prev.PositionM;
					if (Moved.Size() > Limit)
					{
						if (!PendingShiftM.IsNearlyZero() && (Moved - PendingShiftM).Size() <= Limit)
						{
							// The world's move reached the physics: from here the poses are in the world as it is now.
							PendingShiftM = FVector3d::ZeroVector;
						}
						else
						{
							bReset = true;
						}
					}
				}
			}
			FOsdsLapSample Sample;
			Sample.TimeS = TimeOf(Pose);
			ToLonLat(Pose.PositionM + PendingShiftM, Sample.Lon, Sample.Lat);
			Sample.ForwardSpeedMps = Pose.ForwardSpeedMps;
			Sample.bOnTrack = bOnTrack;
			Sample.bReset = bReset;
			Prev = Pose;
			bHavePrev = true;
			Out(Sample);
		}
	}

private:
	bool bHavePrev = false;
	FOsdsStepPose Prev;
	/** Owed to the poses still in the world as it was before its last move. */
	FVector3d PendingShiftM = FVector3d::ZeroVector;
};

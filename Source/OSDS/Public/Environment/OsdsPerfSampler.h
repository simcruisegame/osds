// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/** Frame-time statistics over a sampling window. All times in milliseconds. */
struct OSDS_API FOsdsPerfStats
{
	FString Label;
	int32 Frames = 0;
	double Seconds = 0.0;
	double FrameAvg = 0.0;
	double FrameP50 = 0.0;
	double FrameP95 = 0.0;
	double FrameP99 = 0.0;
	/** The longest frame, and the frames longer than HitchMs (a hitch the driver sees). */
	double FrameMax = 0.0;
	int32 Hitches = 0;
	double GpuAvg = 0.0;
	double GpuP95 = 0.0;
	double GameAvg = 0.0;
	double RenderAvg = 0.0;
	FIntPoint Output = FIntPoint::ZeroValue;
	float ScreenPercentage = 0.0f;
	/** What upscaled the 3D picture (OsdsUpscaler::Describe). */
	FString Upscaler;

	double Fps() const { return FrameAvg > 0.0 ? 1000.0 / FrameAvg : 0.0; }
	FString ToLogLine() const;

	/** Percentile (0..100) of a set of samples, nearest-rank. */
	static double Percentile(TArray<double> Samples, double Percent);

	/** Frames at or over this are hitches: three frames at 60 fps, a jump the eye catches (estimate). */
	static constexpr double HitchMs = 50.0;
	/** Samples strictly over Ms. */
	static int32 CountOver(const TArray<double>& Samples, double Ms);
};

/**
 * Samples frame, GPU, game- and render-thread times each frame for a fixed window
 * and logs one "OsdsPerf:" line (also appended to Saved/Profiling/OsdsPerf.csv).
 * GPU time is the RHI's timestamp-query frame time (what "stat unit" shows as GPU).
 */
class OSDS_API FOsdsPerfSampler
{
public:
	/** Starts a window; OnDone is called on the game thread with the result. */
	static void Start(const FString& Label, float Seconds, TFunction<void(const FOsdsPerfStats&)> OnDone = nullptr);
	static bool IsRunning();
};

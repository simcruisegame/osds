// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

/**
 * Hitch attribution: what ran on the game thread in a frame, by name, so that a frame longer than
 * OsdsHitch::LimitMs (50 ms) gets one log line that says where the time went:
 *
 *   HITCH frame 312.4 ms: tile install: collision cook 241.0 ms; tiles evicted x2 38.2 ms; not named 33.2 ms
 *
 * It only measures and logs. Work off the game thread is not counted (it does not stall the frame).
 * A scope inside another counts once: the outer one keeps only its own time.
 */
namespace OsdsHitch
{
	/** A frame longer than this is a Hitch (ms): three missed frames at 60 fps (estimate of what a driver notices as a stall). */
	inline constexpr double LimitMs = 50.0;

	/** Add time to a name for this frame (game thread only; ignored elsewhere). Count: how many things, for "x3". */
	OSDS_API void Note(const TCHAR* What, double Ms, int32 Count = 1);
	/** The line for a frame of this length from this frame's notes, or empty when the frame is not a Hitch. */
	OSDS_API FString Line(double FrameMs);
	/** Forget this frame's notes (the frame's end does it). */
	OSDS_API void Reset();
	/** Hitch lines logged since the start (the watchdog test reads it). */
	OSDS_API int32 Count();

	/** Times a block under a name; What must be a string literal (it is kept by pointer). */
	struct OSDS_API FScope
	{
		explicit FScope(const TCHAR* InWhat, int32 InCount = 1);
		~FScope();
		FScope(const FScope&) = delete;
		FScope& operator=(const FScope&) = delete;
	private:
		const TCHAR* What;
		int32 Num;
		double Start;
		double ChildMs = 0.0;
		FScope* Parent = nullptr;
		bool bActive = false;
	};
}

/** Name the rest of this block for the Hitch line and for Unreal Insights (a string literal). */
#define OSDS_HITCH_SCOPE(Name) \
	TRACE_CPUPROFILER_EVENT_SCOPE_STR(Name); \
	const OsdsHitch::FScope PREPROCESSOR_JOIN(OsdsHitchScope, __LINE__)(TEXT(Name))

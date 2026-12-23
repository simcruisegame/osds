// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * Where the time of one map helper job goes, in milliseconds after the game began to start it. Below zero: not known.
 *
 * The helper prints its answer once, at the end of its work, so its first byte says nothing about how long the program
 * took to start. For that it writes "HELPER-UP <ms since 1970>" to its error pipe when it is loaded (helper/atlas.mjs),
 * but only when the game asks for it with OSDS_HELPER_UP=1.
 */
struct FOsdsHelperTimes
{
	double Up = -1.0;    // the helper is loaded and starts on the question
	double First = -1.0; // the first byte of the answer was seen (the game looks every 5 ms)
	double Last = -1.0;  // the last byte of the answer was read
	double End = 0.0;    // the program has ended and both pipes are empty
	int32 Bytes = 0;     // size of the answer
	int32 Reads = 0;     // pieces that it came in
};

namespace OsdsHelperLog
{
	/** Take the HELPER-UP line out of what the helper wrote to its error pipe. False, and nothing changed, without one. */
	bool TakeUp(FString& Stderr, double& OutUnixMs);

	/** The helper's own clock time as a moment of this job. -1 when it cannot be true (the PC's clock was set meanwhile). */
	double UpAfterStart(double UpUnixMs, double StartUnixMs, const FOsdsHelperTimes& Times);

	/**
	 * "HELPER cmd=tile start_ms= answer_ms= read_ms= exit_ms= total_ms= bytes= reads= pool=0 end=none".
	 * end= says how the program ended, not whether its answer could be read. Never the question's arguments: they hold the
	 * player's place.
	 */
	FString Line(const FString& Command, const FOsdsHelperTimes& Times, const TCHAR* EndedAs);
}

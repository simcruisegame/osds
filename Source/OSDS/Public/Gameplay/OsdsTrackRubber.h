// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsRacingLine;

/**
 * The rubber on a race track, computed from the racing line, not painted (docs/research/track-look.md,
 * hypothesis 2). Rubber goes down where tyres work: in proportion to the share of the tyres' grip a car
 * at the planned speed uses (cornering, braking and driving: the friction circle), spread along the
 * track by the field's spread of braking points and across it by the field's spread around the line.
 * Marbles (rubber crumbs) collect off the line on the outside of a corner's exit.
 */
namespace OsdsTrackRubber
{
	/** The field's spread along the track: a braking point varies by a few car lengths (m, estimate). */
	constexpr double AlongSpreadM = 12.0;
	/** The groove's half width across the track: two tyre tracks 1.5 m apart, the field within about a car's
	 *  width of the line (m, one standard deviation; estimate). */
	constexpr double AcrossSigmaM = 1.2;
	/** Marbles lie this far outside the line at a corner's exit (m, estimate: just past where the groove ends). */
	constexpr double MarbleOffsetM = 3.5;

	/**
	 * The rubber laid at each point of the line (0 to 1, 1 where the most is): the grip share used at the
	 * planned speed Plan (m/s, one per line point) by a car of GripG, smoothed along the track.
	 */
	OSDS_API void Along(const FOsdsRacingLine& Line, const TArray<double>& Plan, double GripG, TArray<double>& OutRubber);

	/** How much of the line's rubber lies OffsetM (m) across the track from the line: 1 on it, falling off as a bell. */
	OSDS_API double Across(double OffsetM);

	/**
	 * Marbles at line point I (0 to 1) at OffsetM across from the line (+ left): only outside the curve, where
	 * the line leaves a corner (the curve easing off), centred MarbleOffsetM out.
	 */
	OSDS_API double Marbles(const FOsdsRacingLine& Line, const TArray<double>& Rubber, int32 I, double OffsetM);
}

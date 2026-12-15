// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsCarDefinition;
struct FOsdsTrack;

enum class EOsdsMedal : uint8 { None, Bronze, Silver, Gold };

/**
 * Medals at a race track: a lap against the time the racing line plans for that track and the stock
 * car (FOsdsRacingLine::LapTimeS). Never stored: worked out from the best lap each time, so a better
 * line or car model moves the targets and no save file goes stale.
 */
namespace OsdsMedals
{
	// The medal times, as multiples of the planned lap (estimates: a planned lap is a faultless one).
	inline constexpr double GoldFactor = 1.08;
	inline constexpr double SilverFactor = 1.18;
	inline constexpr double BronzeFactor = 1.35;

	/** The medal a lap earns, None when the lap or the planned time is unknown (0 or less). */
	OSDS_API EOsdsMedal Of(double LapS, double LineS);
	/** The slowest lap that earns the medal (s), 0 for None or with no planned time. */
	OSDS_API double TargetS(EOsdsMedal Medal, double LineS);
	/** "Gold", "Silver", "Bronze", or empty. */
	OSDS_API FString Name(EOsdsMedal Medal);
	/** "Gold 1:32.000 · Silver 1:40.000 · Bronze 1:55.000", or empty with no planned time. */
	OSDS_API FString TargetsText(double LineS);

	/** The planned lap (s) of a car at a track, 0 when the track has no course to plan on. A few milliseconds. */
	OSDS_API double PlanLineTimeS(const FOsdsTrack& Track, const FOsdsCarDefinition& StockCar);
	/** The same, kept for the session by track and car id (game thread). StockCar may be null (0). */
	OSDS_API double LineTimeS(const FString& TrackId, const FOsdsCarDefinition* StockCar);
}

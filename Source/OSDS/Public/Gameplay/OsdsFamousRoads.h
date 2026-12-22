// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsLapTimer.h"
#include "Gameplay/OsdsPlaces.h"
#include "Gameplay/OsdsRoute.h"

/**
 * Famous drives: a place to start and the stops of the route that follows
 * the road. Each end was checked with the helper's router on the OpenStreetMap
 * roads (© OpenStreetMap contributors, ODbL).
 */
struct OSDS_API FOsdsFamousRoad
{
	/** Its key in the lap book ("road:tail-of-the-dragon"). */
	FString Id;
	FString Title;
	/** One line: where it goes and what it is like. */
	FString Note;
	FOsdsPlace Start;
	TArray<FOsdsRouteStop> Stops;
	double LengthMi = 0.0;
};

namespace OsdsFamousRoads
{
	OSDS_API const TArray<FOsdsFamousRoad>& All();
	/** The road of a lap book key, null for a race track's. */
	OSDS_API const FOsdsFamousRoad* Find(const FString& Id);
	/** The famous road this route is (its stops, the start first), null for any other route. */
	OSDS_API const FOsdsFamousRoad* OfRoute(const TArray<FOsdsRouteStop>& Stops);
	/**
	 * The road as a timed run, from the route the map helper gave (lon, lat from the car on). The first time the start
	 * line goes LineAheadM past the road's start and the finish line LineBeforeM before the route's end. Lines: the two
	 * lines kept from an earlier run, so each run is timed between the same two. False when the route is no such road,
	 * or when the kept lines are not on it any more (the map changed).
	 */
	OSDS_API bool MakeGate(const FOsdsFamousRoad& Road, const TArray<FVector2D>& RouteLonLat, const TArray<FOsdsLapSplit>& Lines, FOsdsLapGate& Out);
	constexpr double LineAheadM = 40.0;   // estimate: a few car lengths to pull away in
	constexpr double LineBeforeM = 40.0;  // estimate: clear of the GPS's own arrival (25 m)
}

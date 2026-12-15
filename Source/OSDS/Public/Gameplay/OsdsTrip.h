// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsRoute.h"
#include "Math/RandomStream.h"

/**
 * The rules of a road trip: drive from here to one place by road. The route and the turn signs are the
 * GPS's own (UOsdsRouteSubsystem); this only times the trip and knows when it is over. Pure.
 */
class OSDS_API FOsdsTrip
{
public:
	/** The trip is over this near to the stop, in a straight line (the GPS itself arrives at 25 m). */
	static constexpr double FinishM = 60.0;
	/** A surprise trip's length by road. */
	static constexpr double MinSurpriseM = 15000.0;
	static constexpr double MaxSurpriseM = 60000.0;

	static double DistanceM(double LonA, double LatA, double LonB, double LatB);
	static bool IsSurpriseLength(double RoadM) { return RoadM >= MinSurpriseM && RoadM <= MaxSurpriseM; }
	/** The helper's `towns` answer: [{"title","lon","lat"}, ...]; anything else gives none. */
	static TArray<FOsdsRouteStop> ParseTowns(const FString& Json);
	/** Up to Count towns in random order that the router can reach and that are likely far enough by road. */
	static TArray<FOsdsRouteStop> Shortlist(const TArray<FOsdsRouteStop>& Towns, double Lon, double Lat, FRandomStream& Rng, int32 Count = 6);

	void Begin(const FOsdsRouteStop& From, const FOsdsRouteStop& To);
	void Cancel() { bOn = false; }
	bool IsOn() const { return bOn; }
	/**
	 * The car's place now, what it has driven since the last call, and the game time that passed (not while
	 * paused). True once, when the trip is finished.
	 */
	bool Update(double Lon, double Lat, double DrivenM, double DeltaS);

	const FOsdsRouteStop& GetFrom() const { return From; }
	const FOsdsRouteStop& GetTo() const { return To; }
	double GetDistanceM() const { return Distance; }
	double GetTimeS() const { return Time; }
	double GetAverageMps() const { return Time > 0.0 ? Distance / Time : 0.0; }

private:
	FOsdsRouteStop From;
	FOsdsRouteStop To;
	double Distance = 0.0;
	double Time = 0.0;
	bool bOn = false;
};

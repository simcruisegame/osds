// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * Navigation for the sport jet: compass headings, bearings, the route and the
 * approach to the runway. World +X is east and +Y is south (slippy-map tiles),
 * so a compass heading is the world yaw plus 90 degrees.
 */
namespace OsdsJetNav
{
	constexpr double MetresPerNm = 1852.0;
	constexpr double FeetPerMetre = 3.280839895;
	/** The usual glide path to a runway (ICAO): 3 degrees. */
	constexpr double GlidePathDeg = 3.0;

	/** A heading in [0, 360). */
	OSDS_API double Wrap360(double Deg);
	/** An angle in (-180, 180]. */
	OSDS_API double Wrap180(double Deg);
	/** The compass heading of a world direction: 0 north, 90 east. */
	OSDS_API double CompassDeg(const FVector& WorldDirection);
	/** The compass bearing from one world point to another. */
	OSDS_API double BearingDeg(const FVector& FromCm, const FVector& ToCm);
	/** The distance over the ground in metres. */
	OSDS_API double GroundDistanceM(const FVector& FromCm, const FVector& ToCm);

	/** Where the jet is against a runway's approach path. */
	struct FApproach
	{
		/** Over the ground to the touchdown point. */
		double DistanceM = 0.0;
		/** Left of the centreline is negative, in degrees seen from the touchdown point. */
		double CourseErrorDeg = 0.0;
		/** Above the glide path is positive, in degrees. */
		double GlideErrorDeg = 0.0;
		/** The jet is in front of the runway, on the side it lands from. */
		bool bOnApproachSide = false;
	};

	/** The approach to a touchdown point for a runway that lands on RunwayHeadingDeg. */
	OSDS_API FApproach Approach(const FVector& TouchdownCm, double RunwayHeadingDeg, const FVector& JetCm, double GlideDeg = GlidePathDeg);

	/** The ICAO standard atmosphere at a height above sea level (troposphere to 11 km, then the isothermal layer). */
	struct FAtmosphere
	{
		double TempK = 288.15;
		double PressurePa = 101325.0;
		double DensityKgM3 = 1.225;
		double SpeedOfSoundMps = 340.29;
	};
	OSDS_API FAtmosphere StandardAtmosphere(double AltitudeM);

	/** Indicated airspeed from true airspeed and air density. */
	OSDS_API double IndicatedFromTrue(double TrueMps, double DensityKgM3);
}

struct FOsdsJetWaypoint
{
	FString Name;
	double Longitude = 0.0;
	double Latitude = 0.0;
	/** The height to fly at this point, feet above sea level. */
	double AltitudeFt = 0.0;
	/** The last point: the runway's touchdown point. The approach guidance starts on its leg. */
	bool bRunway = false;
};

/** The route the jet flies: one active point, which moves on when the jet passes it. */
struct OSDS_API FOsdsJetRoute
{
	/** A point counts as passed inside this distance (1 nm). */
	static constexpr double CaptureM = 1852.0;

	/** What the route is called on the destination sign's change (the circuit or the place). */
	FString Name;
	TArray<FOsdsJetWaypoint> Points;
	int32 Active = 0;

	/** Salina, runway 17: a loop to the south, west and north, then the approach from the north. */
	static FOsdsJetRoute SalinaCircuit();

	/** Places to fly over near Salina (OpenStreetMap positions). */
	static TConstArrayView<FOsdsJetWaypoint> Places();
	/** Fly over a place (Places()), then come back to the final fix and runway 17. Index -1: the circuit. */
	static FOsdsJetRoute ToPlace(int32 PlaceIndex);

	const FOsdsJetWaypoint* ActivePoint() const { return Points.IsValidIndex(Active) ? &Points[Active] : nullptr; }
	bool IsOnFinal() const { const FOsdsJetWaypoint* P = ActivePoint(); return P && P->bRunway; }
	/** With the distance to the active point: true when the route moved on to the next point. */
	bool Update(double DistanceToActiveM);
};

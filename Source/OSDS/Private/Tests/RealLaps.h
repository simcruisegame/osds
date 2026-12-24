// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsRacingLine.h"
#include "Vehicle/CarDefinition.h"
#include "World/OsdsTracks.h"

/** A published lap to hold the game's cars against: same kind of car, same course. Never tune a tyre to reach one. */
struct FOsdsRealLap
{
	const TCHAR* Track;
	const TCHAR* Car;
	double RealS;
	/** How far the plan and the driven lap may be from it (a share): the goal of issue #282, 0.10 for every car. */
	double Within;
	const TCHAR* Source;
	/** A goal not met yet, and known: the plan's miss is a warning up to this share, an error past it. 0: none. */
	double KnownMiss = 0.0;
};

inline const TArray<FOsdsRealLap>& OsdsRealLaps()
{
	static const TArray<FOsdsRealLap> Laps =
	{
		{ TEXT("monterey"), TEXT("meridian_z"), 97.83, 0.10, TEXT("1:37.83, Motor Trend 2020, before the 2023 resurfacing (reported by corvetteblogger.com, secondary)") },
		{ TEXT("monterey"), TEXT("porsche992"), 98.4, 0.10, TEXT("1:38.4, LapMeta (secondary)") },
		{ TEXT("monterey"), TEXT("prototype"), 77.227, 0.10, TEXT("1:17.227, 2021 fastest LMP2 in qualifying (endurance-info.com)") },
		{ TEXT("bristol"), TEXT("nextgenstock"), 14.912, 0.10, TEXT("14.912 s, April 2025 pole (nascar.com)") },
		{ TEXT("bristol"), TEXT("stockcar"), 14.9, 0.10, TEXT("128.709 mph, 2003 pole (nascar.com), before the track was rebuilt") },
		{ TEXT("austin"), TEXT("nextgenstock"), 130.76, 0.10, TEXT("2:10.76, 2023 qualifying (oversteer48.com, secondary)") },
		{ TEXT("austin"), TEXT("ovalcar"), 105.45, 0.10, TEXT("1:45.45, 2019 qualifying (oversteer48.com, secondary); the real car had road-course wings") },
		// The goal is NOT met here (the plan about 12 % over), and #282 stays open for it: the mapped course is 13 m wide
		// everywhere and its hairpins bend at 20 m, the real car opens its rear wing on the straights, and ours has no such wing.
		{ TEXT("austin"), TEXT("formulacar"), 92.330, 0.10, TEXT("1:32.330, 2024 pole (formula1.com)"), 0.15 },
		{ TEXT("watkinsglen"), TEXT("prototype"), 95.878, 0.10, TEXT("1:35.878, 2025 LMP2 pole (nbcsports.com)") },
		{ TEXT("elkhartlake"), TEXT("prototype"), 113.621, 0.10, TEXT("1:53.621, 2023 LMP2 pole (imsa.com)") },
	};
	return Laps;
}

/** A car as it qualifies: fuel for a few laps (15 kg, estimate) where the car file has a race's fuel. */
inline void OsdsQualifyingFuel(FOsdsCarDefinition& Car)
{
	if (Car.FuelStartKg > 15.0) Car.FuelStartKg = 15.0;
}

/** The track's course in local metres (+X east, +Y north of the start line) and the way it runs there. False: no course. */
inline bool OsdsCourseM(const FOsdsTrack& Track, TArray<FVector2d>& OutLoop, FVector2d& OutDir)
{
	if (Track.CourseLonLat.Num() < 8 || !Track.bHasBearing) return false;
	const double Kx = 111320.0 * FMath::Cos(FMath::DegreesToRadians(Track.StartLat)), Ky = 110574.0;
	OutLoop.Reset();
	for (const FVector2d& LL : Track.CourseLonLat) OutLoop.Add(FVector2d((LL.X - Track.StartLon) * Kx, (LL.Y - Track.StartLat) * Ky));
	const double Bearing = FMath::DegreesToRadians(Track.BearingDeg);
	OutDir = FVector2d(FMath::Sin(Bearing), FMath::Cos(Bearing));
	return true;
}

#endif

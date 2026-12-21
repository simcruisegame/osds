// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * A race track's card (data/tracks/cards/<id>.json, scripts/tracks/card.py): what OpenStreetMap maps
 * at the venue beyond its road surface: grandstands, garages, walls, fences, gravel, parking, camping.
 * Read once per track, off the game thread, and then shared read-only by every tile build.
 */
struct FOsdsCardFeature
{
	enum class EShape : uint8 { Area, Line, Point };

	FString Id;
	EShape Shape = EShape::Area;
	TArray<FVector2d> LonLat;   // an area's ring is not closed here (the repeated last point is dropped)
	FString Use, Barrier, Building, Surface;
	double HeightM = 0.0;       // 0: not mapped
	int32 Levels = 0;           // 0: not mapped
	FBox2d Box = FBox2d(ForceInit);
};

struct FOsdsTrackCard
{
	FString Id;
	TArray<FVector2d> CourseLonLat;
	TMap<FString, TArray<FOsdsCardFeature>> Features;
	/** The share of the course with a mapped wall, rail or fence beside it (0..1), or -1 when the card does not know. */
	double BarriersBeside = -1.0;

	/** The features of a kind ("grandstands", "gravel", ...); empty when the card has none. */
	OSDS_API const TArray<FOsdsCardFeature>& Of(const TCHAR* Kind) const;
};

namespace OsdsTrackCards
{
	OSDS_API FString Path(const FString& TrackId);
	OSDS_API TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> Parse(const FString& Json);
	/** The card of a track, read once (thread-safe); null without one or with osds.Track.Card 0. */
	OSDS_API TSharedPtr<const FOsdsTrackCard, ESPMode::ThreadSafe> Find(const FString& TrackId);
}

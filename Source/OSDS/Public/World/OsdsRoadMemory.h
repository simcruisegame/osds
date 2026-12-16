// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * Road Memory: the real history of the road under the wheels.
 *
 * Every year the states report their roads to the US Federal Highway Administration (the Highway Performance
 * Monitoring System, HPMS, a work of the US government): how many cars and trucks a day, how much of the surface
 * is cracked, how rough it is and when it was last repaved, in pieces about 0.1 mile long. The game reads the
 * pieces that cross a tile and draws them into a small map the road and paint shaders read: the pavement's age,
 * its cracks, its traffic. A road nobody has measured keeps the shader's own guess.
 *
 * One request a tile, kept on disk for good, made while the tile builds; without an answer in time the tile
 * builds without it and the answer is kept for the next visit.
 */
namespace OsdsRoadMemory
{
	/** Cells along a side of the tile's map: about 2.3 m a cell. */
	inline constexpr int32 Size = 256;
	/** How far from a surveyed centre line its record still holds, metres (a six-lane road is 11 m a side; estimate). */
	inline constexpr double ReachM = 22.0;

	struct FRecord
	{
		/** The surveyed line in tile units (0..1 inside the tile, north-west origin). */
		TArray<FVector2d> Line;
		int32 FunctionalClass = 0; // 1 interstate .. 7 local
		double Aadt = -1.0;        // vehicles a day; < 0 not reported (as the rest)
		double Trucks = -1.0;      // of them lorries and buses
		double Cracking = -1.0;    // per cent of the surface
		double Iri = -1.0;         // roughness, inches a mile
		int32 Surfaced = 0;        // the year it was last repaved, else built; 0 not reported
	};

	/** What the shaders read, each 0..1. */
	struct FWear
	{
		float Age = 0.f;     // 0 just laid, 1 grey and oxidised
		float Cracks = 0.f;  // 0 whole, 1 a fifth of the surface cracked (FHWA's "poor" for asphalt)
		float Traffic = 0.f; // 0: 100 cars a day, 1: 100 000 (a log scale), lorries counted by their weight on the road
	};

	OSDS_API FString Url(const FIntPoint& Tile);
	OSDS_API bool Parse(const FString& Body, const FIntPoint& Tile, TArray<FRecord>& Out, FString& OutError);
	OSDS_API FWear WearOf(const FRecord& Record, int32 ThisYear);
	/** The tile's map: R age, G cracks, B traffic, A 255 where a record reaches. False when none does. */
	OSDS_API bool Draw(const TArray<FRecord>& Records, double TileSizeM, int32 ThisYear, TArray<FColor>& Out);

	struct FJob;
	/** Start reading a tile's records (game thread): from CacheDir, else from the service. Null when off or outside the US. */
	OSDS_API TSharedPtr<FJob, ESPMode::ThreadSafe> Begin(const FIntPoint& Tile, const FString& CacheDir);
	/** The job's records (any other thread), waiting at most Seconds. False: none (yet). */
	OSDS_API bool Finish(FJob& Job, double Seconds, TArray<FRecord>& Out);
}

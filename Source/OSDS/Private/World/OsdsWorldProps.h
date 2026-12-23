// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

namespace OsdsTileDetail { struct FContext; }

/**
 * Cows in pastures (4.4). The rest of data/knowledge/assets/world-props.json is stood by the builders that already know its
 * place: benches and boulders by OsdsAssetDressing, dogs and fire pits by World Sense (OsdsLots), garden things by
 * OsdsYardObjects, tools and work lights by OsdsTrackVenue. osds.World.WorldProps 0 turns all of them off.
 */
namespace OsdsWorldProps
{
	/** Most herds and cows of one tile (about 460 m wide). */
	constexpr int32 MaxHerds = 2, MinHerd = 3, MaxHerd = 7;
	constexpr int32 MaxCowsPerTile = MaxHerds * MaxHerd;
	/** A cow stands this far from any road's edge and from any building, m (estimates: behind the fence, not at the farm's door). */
	constexpr double RoadClearM = 12.0, WallClearM = 15.0;
	/** The steepest ground a cow stands on, rise over run (estimate). */
	constexpr double MaxGrade = 0.25;
	/** The smallest pasture, m2 (1.5 ha, estimate): a lawn is none. */
	constexpr double MinPastureM2 = 15000.0;

	/**
	 * Whether a mapped area is grazing land, outside a town. The map's class "grass" is also golf courses, parks, lawns and road
	 * banks (of 1,234 big ones in a test PC's map cache 128 are meadows, 505 parks, 94 golf courses), so Kind, its subclass, decides:
	 * a meadow is; natural grassland and farmland are only with a mapped fence by the road, since few US crop fields have one
	 * (estimate); an orchard, a vineyard and a nursery never. No Kind (tiles of 4.3 and before): grass is none.
	 */
	bool IsPasture(const FString& Layer, const FString& Class, const FString& Kind, double AreaM2, bool bTown, bool bFenced);
	/** More buildings than this on a tile: a place where people live, not a farm (estimate). */
	constexpr int32 MaxBuildings = 60;
	/** A named place whose grass is no pasture (a golf course, an airfield, a school ...). */
	bool IsKeptGrass(const FString& PlaceKind);

	/** Stands the herds of a tile; returns the cows. A worker's job, after everything else that needs room. */
	int32 Build(const OsdsTileDetail::FContext& X);
}

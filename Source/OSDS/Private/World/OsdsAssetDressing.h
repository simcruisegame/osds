// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

namespace OsdsTileDetail { struct FContext; }
struct FOsdsCarlaEntry;
struct FOsdsCellContext;
struct FOsdsFactSet;
struct FOsdsRibbon;

/**
 * Dresses a tile with the CARLA models the asset knowledge map places by rule (data/knowledge/assets/carla.json,
 * docs/asset-map.md): things on the sidewalk (litter bins, planters, newspapers and bags by the kerb), on rural
 * verges and further out (boulders, hay bales, blank billboards on highways), fences along mapped barriers and
 * pasture edges, road-work zones on major roads, and the clutter of a race venue's paddock. Each row says where it
 * stands, at which place types, how many per 100 m, its spacing, setback and facing; the place's facts (region,
 * climate, season) multiply the density. Nothing stands in a carriageway, a building, water or on another piece.
 *
 * Runs on the tile's worker after the street furniture (it keeps clear of it). Adds FOsdsPropInstance rows; the
 * tile draws them as instanced meshes with the entry's own materials. osds.World.AssetDressing 0 turns it off.
 */
namespace OsdsAssetDressing
{
	struct FCounts
	{
		int32 Pieces = 0;
		int32 Groups = 0;
		int32 Entries = 0;          // distinct models placed on the tile
		int32 WorkZones = 0;
		int32 FenceSegments = 0;
		TMap<FString, int32> ByWhere;
		TMap<FString, int32> ByKind;
		/** Pieces a driver sees standing by the street: on the sidewalk or against the buildings, without litter, bags and drain grates. */
		int32 Upright = 0;
		/** Sidewalk spots given up, by reason: narrow, no wall, crossing, near a mapped one, near its own kind, door, blocked. */
		TMap<FString, int32> Refused;
		/** The open ground from the kerb face to the wall or the end of the paving, m, at each kerbed cell side (sorted). */
		TArray<double> WalkWidths;
		/** Worker time the sidewalks took, ms. */
		double WalksMs = 0.0;
	};

	/**
	 * The place type of one side of a road cell: race_venue, highway, downtown, main_street, strip, suburb,
	 * park, rural. Cell may be null (then the ribbon's own class and edge decide). WalkM (the sidewalk width) and
	 * bDenseCore (the tile's district:dense_core fact) lift a curbed "suburb" side to downtown or main_street.
	 */
	OSDS_API FString PlaceType(const FOsdsRibbon& Ribbon, const FOsdsCellContext* Cell, int32 Side, bool bKerb, float WalkM = 0.f, bool bDenseCore = false);

	/** PlaceType from the cell's land use alone (no sidewalk width or district fact). */
	OSDS_API FString PlaceTypeOf(const FOsdsRibbon& Ribbon, const FOsdsCellContext* Cell, int32 Side, bool bKerb);

	/** How the place's facts change an entry's density: the product of its fact factors, each scaled by the fact's confidence (at most 4). */
	OSDS_API double FactFactor(const FOsdsCarlaEntry& Entry, const FOsdsFactSet& Facts);

	/** Whether an entry shows in a season ("season:winter" or "winter"; empty: any). */
	OSDS_API bool InSeason(const FOsdsCarlaEntry& Entry, const FString& Season);

	/**
	 * Stand one model of a kind at P (tile m, ground height Z) with its front toward Front, if the catalogue has one in
	 * this build; false otherwise (the caller keeps its code-built version). For builders that already know the spot
	 * (OsdsScenery's back-of-building clutter).
	 */
	OSDS_API bool PlaceKind(const OsdsTileDetail::FContext& X, const FString& Kind, const FVector2d& P, const FVector2d& Front, double Z, uint32 Hash);

	OSDS_API FCounts Build(const OsdsTileDetail::FContext& X);

	/**
	 * Rows of street trees behind the kerbs of wide town sidewalks (FOsdsTileBuild::StreetTrees; osds.World.StreetTrees). After
	 * the lamps, signs and furniture, which they stand clear of. AOsdsTrees plants them where the canopy map has no crown.
	 */
	OSDS_API void StreetTrees(const OsdsTileDetail::FContext& X);

	/**
	 * Places for people on the walks of busy streets (FOsdsTileBuild::PeopleSpots): behind the kerb, on the ground, clear of walls,
	 * furniture, trees and crossing roads. The venue's own places (OsdsTrackVenue) that something stands on are taken out.
	 */
	OSDS_API void People(const OsdsTileDetail::FContext& X);
}

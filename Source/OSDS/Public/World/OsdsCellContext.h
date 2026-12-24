// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Knowledge/OsdsPlaceGraph.h"

struct FOsdsTileData;
class FOsdsRoadNetwork;
struct FOsdsRoadside;

/**
 * One context record per ~32 m of road (docs/team/research/realtime-context.md, items
 * 1-3 and 10): what the roadside is, built once on the tile build's worker thread
 * before any detail generator runs. The generators (palms, street furniture, the grass
 * field, later signs, lamps and the detail layer) read it; none of them guesses on its
 * own any more.
 *
 * Cells are cut at world-anchored 32 m marks along each ribbon (as the street lights'
 * rhythm), so a cell's ends do not move when the tile is rebuilt. A cell's seed comes
 * from the OpenStreetMap way it lies on and its 32 m station along that way (stable
 * when the tile is refetched or its rows reorder); a road with no matched way seeds
 * from its quantised world position.
 *
 * Sources, in order: OSM road-edge tags (OsdsRoadsideData), the tile's ribbons
 * (curb, sidewalk), the tile's land cover and buildings, the Köppen-Geiger class
 * (OsdsClimate), the place graph's region facts. Each field says whether it was
 * mapped or inferred.
 */

/** One side of a cell, 0 left (-R) and 1 right (+R) of the ribbon's station direction. */
struct OSDS_API FOsdsCellSide
{
	uint8 Edge = 0;              // EOsdsRoadEdge: 0 rural shoulder, 1 town edge, 2 curb
	FName Kerb;                  // raised / lowered / flush / none
	bool bKerbMapped = false;
	FName Sidewalk;              // yes / no / separate
	bool bSidewalkMapped = false;
	float SidewalkM = 0.0f;
	FName Shoulder;              // yes / no
	FName Barrier;               // guard_rail / wall / retaining_wall / fence, NAME_None when none within 12 m
	float BarrierOffsetM = 0.0f; // from the paved edge
	FName LandUse;               // water / beach / green / commercial / residential / built / open
};

struct OSDS_API FOsdsCellContext
{
	int32 Ribbon = INDEX_NONE;
	double S0 = 0.0;             // stations along the ribbon (m)
	double S1 = 0.0;
	FVector2d CentreM = FVector2d::ZeroVector; // tile metres
	FVector2d Tangent = FVector2d(1.0, 0.0);
	FVector2d Right = FVector2d(0.0, 1.0);
	double HalfW = 0.0;

	int64 WayId = 0;             // the OSM way the cell lies on (0 when none matched)
	int32 WayStation = 0;        // the 32 m station along that way
	FString StreetName;
	FName RoadClass;
	FName Surface;               // asphalt / concrete / paving_stones / gravel / unpaved ...
	bool bSurfaceMapped = false;
	FName Smoothness;            // excellent / good / intermediate / bad ..., NAME_None when unmapped
	FName Lit;                   // yes / no
	bool bLitMapped = false;
	int32 MaxSpeedKph = 0;
	/** The tile lies in a town or a city (OsdsTileData::InUrbanArea): a side without a kerb is no country here. */
	bool bUrbanArea = false;
	FOsdsCellSide Sides[2];

	uint32 Seed = 0;
};

/** A mapped point snapped to the road: (road, station, side). */
struct OSDS_API FOsdsPlacedPoint
{
	FName Kind;                  // street_lamp, traffic_signals, stop, give_way, power_pole, utility_pole, business ...
	int32 Point = INDEX_NONE;    // index into the tile's FOsdsRoadside::Points
	int32 Ribbon = INDEX_NONE;   // INDEX_NONE: farther than 30 m from any road (a business on its building)
	int32 Cell = INDEX_NONE;
	double S = 0.0;              // station on the ribbon
	int32 Side = 0;              // 0 left, 1 right
	double OffsetM = 0.0;        // from the paved edge (negative: on the carriageway)
	FVector2d PositionM = FVector2d::ZeroVector; // tile metres
};

struct OSDS_API FOsdsTileContext
{
	FIntPoint Tile = FIntPoint::ZeroValue;
	int32 RulesVersion = 0;
	uint32 DataHash = 0;
	int32 Month = 0;

	uint8 Koppen = 0;            // Beck class number (OsdsClimate), 0 when unknown
	FName Climate;               // climate:tropical ...
	FName Season;                // season:winter ... / season:wet, season:dry
	float GrassDry = 0.0f;       // 0 green ... 1 straw, for the grass field material
	float Dormant = 0.0f;        // cold-winter straw share (OsdsClimate::DormantShare)
	/** Tree and palm species with their weight at this place (0-1). */
	TArray<TPair<FName, float>> Species;
	/** Region, climate and season facts with the rules run (the local look: hydrant colours ...). */
	FOsdsFactSet TileFacts;
	uint32 TileSeed = 0;

	TArray<FOsdsCellContext> Cells;
	/** Per ribbon: X its first cell, Y how many (cells of a ribbon run in station order). */
	TArray<FIntPoint> RibbonCells;
	TArray<FOsdsPlacedPoint> Points;
	/** OSM data the record was built from (shared with the item-2 generators). */
	int32 MappedWays = 0;
	int32 MatchedCells = 0;
	double BakeMs = 0.0;

	float SpeciesWeight(FName Species) const;
	/** The cell nearest to a point (tile metres) within MaxM of its centre line, or null. */
	const FOsdsCellContext* Nearest(const FVector2d& P, double MaxM = 40.0) const;
	/** The cell of a ribbon at a station, or null. */
	const FOsdsCellContext* At(int32 Ribbon, double S) const;
	FString Describe(int32 MaxCells = 6) const;
};

/**
 * The season the world shows (Settings, "Season"; preference season): the grass, the leaves and the height of
 * the sun at the start of a drive. Today, the default since 4.4, follows
 * the PC's calendar; scripts, films and tests start in Summer (OsdsTimeOfDay::IsFixedStart), and osds.Time.MyClock 0 makes that everyone's default. It counts from the next place that loads.
 */
namespace OsdsSeason
{
	enum : int32 { Summer, Autumn, Winter, Spring, Today, Count };
	OSDS_API int32 Get();
	/** The season before the player chooses one. */
	OSDS_API int32 First(bool bFixedStart);
	OSDS_API void Set(int32 Season);
	OSDS_API const TCHAR* Name(int32 Season);
	/** Northern month 1..12 (the middle of the season), or 0 for today's. */
	OSDS_API int32 MonthOf(int32 Season);
}

namespace OsdsCellContext
{
	/** Bumped when the rules of the bake change (part of the cache key). */
	inline constexpr int32 RulesVersion = 1;
	inline constexpr double CellM = 32.0;

	/** A name as a number for dice and data hashes: by its text, any case. GetTypeHash(FName) is its place in this run's list of names, another one at the next start. */
	inline uint32 NameHash(FName Name) { return GetTypeHash(Name.ToString()); }

	struct FInputs
	{
		const FOsdsTileData& Data;
		const FOsdsRoadNetwork& Roads;
		double Side = 0.0;
		double LatDeg = 0.0;
		double LonDeg = 0.0;
		int32 Month = 1;
		const FOsdsRoadside* Roadside = nullptr;
		/** Land cover at a point (tile metres); unset means none. */
		TFunction<bool(const FVector2d&)> IsVegetation;
		TFunction<bool(const FVector2d&)> IsWater;
		TFunction<bool(const FVector2d&)> IsSand;
	};

	/** The record's cache key part from the data: ribbons, land, buildings, roadside, climate, month. */
	OSDS_API uint32 DataHash(const FInputs& In);

	/** Bakes the record (pure; worker thread safe). */
	/** KnownHash: DataHash(In) when the caller has it already. */
	OSDS_API void Bake(const FInputs& In, FOsdsTileContext& Out, const uint32* KnownHash = nullptr);

	/** The record from the cache by (tile, rules version, data hash), baked and stored when missing. */
	OSDS_API TSharedRef<const FOsdsTileContext, ESPMode::ThreadSafe> ForBuild(const FInputs& In, bool* bOutCacheHit = nullptr);
	OSDS_API void ClearCache();

	/** The stable seed of a cell: its OSM way and 32 m station, else its quantised global position. */
	OSDS_API uint32 StableSeed(int64 WayId, int32 WayStation, const FVector2d& GlobalM, FName RoadClass);

	/** Web Mercator metres of a z16 tile (equatorial tile size): global and the same in every session. */
	inline constexpr double MercatorTileM = 40075016.685578488 / 65536.0;
	/** The cell length in Mercator metres at a latitude: 32 m on the ground, by 5 degree bands. */
	OSDS_API double CellMercatorM(double LatDeg);

	/** Species weights for a climate class at a place (data/knowledge has no tree rules yet: estimates here). */
	OSDS_API void SpeciesFor(uint8 Koppen, FName Climate, double LatDeg, double LonDeg, TArray<TPair<FName, float>>& Out);

	/** The month for builds: -OsdsMonth=1..12, else the player's season (OsdsSeason), else today's (local time). */
	OSDS_API int32 CurrentMonth();
	/** The same, but 0 for today's. */
	OSDS_API int32 ChosenMonth();
}

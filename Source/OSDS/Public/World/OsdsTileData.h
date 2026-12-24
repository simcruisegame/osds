// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * Typed form of one zoom-16 tile document from the atlas helper
 * (helper/atlas.mjs `tile`, or a bundled data/tiles/<x>_<y>.json).
 * Coordinates are tile units (0..1, north-west origin, y south) exactly as the
 * helper writes them; heights are metres.
 */

/** helper `roads` row: [class, oneway, name, points, width m, surface?, "bridge"?, route number?] (index 7: "I-95", "US 1"). */
struct FOsdsRoadRow
{
	FString Class;
	int32 OneWay = 0;          // 1: drawn direction only, -1: against it (OpenMapTiles)
	FString Name;
	FString Ref;               // route number as map text ("I-95"), empty when the road has none
	TArray<FVector2d> Points;  // tile units, clipped to the tile
	double WidthM = 8.0;       // paved width (helper/road-widths.mjs)
	FString Surface;           // "paved", "unpaved" or empty
	bool bBridge = false;
	int32 Level = 0;           // helper `road_levels`: the map's layer (a bridge without one 1), 0 on the ground or an older helper
	bool bFreeway = false;     // helper `road_levels`: a motorway's main lanes, not a ramp: nothing crosses it at grade
	int32 Lanes = 0;           // the map's lanes tag over most of the row (helper `road_lanes`), 0 not known
};

/** helper `road_surface` station: [x, y, z m, e, tx, ty, w m] (road-grade.mjs roadSurface). */
struct FOsdsSurfaceStation
{
	FVector2d P = FVector2d::ZeroVector;
	double Z = 0.0;
	double E = 0.0;
	FVector2d T = FVector2d(1.0, 0.0);
	double WidthM = 0.0;
};

struct FOsdsSurfaceChain
{
	FString Class;
	double WidthM = 0.0;
	TArray<FOsdsSurfaceStation> Stations;
};

/** helper `bridges` row: [class, name, points, width m, deck height per point, layer, oneway]. */
struct FOsdsBridgeDeck
{
	FString Class;
	FString Name;
	TArray<FVector2d> Points;  // tile units, clipped to the tile
	double WidthM = 0.0;
	TArray<double> HeightsM;   // deck profile produced from the full bridge chain
	int32 Layer = 0;
	int32 OneWay = 0;
};

/** helper `pedestrian` row: [kind, width m, points]. */
struct FOsdsPathRow
{
	FString Kind;
	double WidthM = 2.0;
	TArray<FVector2d> Points;
};

/** helper `land` row: [layer, class, rings] (landcover, park, water, and landuse "retail"). */
struct FOsdsLandPolygon
{
	FString Layer;
	FString Class;
	TArray<TArray<FVector2d>> Rings;
	/** The source's tags the game decides from, comma separated (water: "intermittent", "tunnel"; landcover: "meadow", "golf_course", "orchard" ...). */
	FString Tags;
};

/** helper `buildings` row: [rings, parts, height m, min height m, cx, cy, use, subtype] (overture-buildings.mjs). */
struct FOsdsBuildingRow
{
	TArray<FVector2d> Ring;    // outer ring, tile units
	double HeightM = 0.0;      // roof height above the ground
	double MinHeightM = 0.0;   // > 0 for a part that floats (a canopy, an overhang)
	FString Use;
	/** The helper row's centre (tile units): the key the building-facts reply matches on. */
	FVector2d Centre = FVector2d(-1.0, -1.0);
	/** From the helper's `buildings` reply (OsdsTileData::ApplyBuildingFacts): the height is a
	 *  measured one (Overture: lidar or a mapped height, checked against the OSM way), the storeys above
	 *  ground (USACE National Structure Inventory, 0 unknown), and the mapped finishes (OSM via Overture:
	 *  roof shape "flat" or "gabled", roof height, wall and roof material, "#rrggbb" colours). */
	bool bHeightMeasured = false;
	int32 Stories = 0;
	FString RoofShape;
	double RoofHeightM = 0.0;
	bool bRidgeAcross = false;
	FString WallMaterial;
	FString RoofMaterial;
	FString WallColour;
	FString RoofColour;
	/** Added by the helper's `buildings` reply where OpenStreetMap has no building: a Microsoft ML
	 *  outline (via Overture, ODbL) or a lidar-surveyed one. Its height is the source model's estimate. */
	bool bAddedOutline = false;
	/** USACE NSI construction class of the structure inside (wood, masonry, steel, manufactured, concrete)
	 *  and its census block's median year built (0 unknown): modeled by the inventory, used as odds. */
	FString Construction;
	int32 YearBuilt = 0;
};

/** What ApplyBuildingFacts took from a `buildings` reply. */
struct FOsdsBuildingFactsCount
{
	int32 Heights = 0;
	int32 Uses = 0;
	int32 Finishes = 0;
	int32 Additions = 0;
	int32 Parking = 0; // mapped parking lots, added to Land (layer "parking")
};

/** helper `pois` row: [[x, y], name, kind] — a named place (OpenStreetMap / Overture), e.g. "lodging", "restaurant". */
struct FOsdsPoi
{
	FVector2d Unit = FVector2d::ZeroVector; // tile units
	FString Name;
	FString Kind;
};

/** helper `street_items` row: [[x, y], kind] (helper/street-items.mjs): a mapped piece of street furniture, or what a small outline is. */
struct FOsdsStreetItem
{
	FVector2d Unit = FVector2d::ZeroVector; // tile units
	FName Kind;                             // bus_stop, bicycle_parking, waste_basket, post_box, bollard, shelter, subway_entrance
};

/** helper `places` row: [[x, y], name, class, rank] — a town, village or neighbourhood (OpenMapTiles `place`). */
struct FOsdsMapPlace
{
	FVector2d Unit = FVector2d::ZeroVector; // tile units
	FString Name;
	FString Class;                          // city, town, village, suburb, neighbourhood ...
	int32 Rank = 8;                         // lower is bigger
};

/** helper `around` (helper/around.mjs): how built-up the tile and its neighbours are, per km2. All 0 from an older helper. */
struct FOsdsSurroundings
{
	double Buildings = 0.0;  // outlines
	double BuiltShare = 0.0; // of the ground, under them
	double PathsKm = 0.0;    // foot and cycle ways, mapped sidewalks among them
	double StreetsKm = 0.0;  // public streets, no service roads and no motorways
};

struct FOsdsTileData
{
	FIntPoint Id = FIntPoint::ZeroValue;
	int32 Grid = 0;                    // cells per side; Heights holds (Grid+1)^2 values, row-major from the north-west
	TArray<float> Heights;
	int32 RoadGradeVersion = 0;
	FString HeightSource;              // e.g. "USGS 3DEP 1/3 arc-second"
	bool bTriangleHeights = false;     // measured grids interpolate on their NE-SW triangles (WorldTile.base_height)
	TArray<FOsdsRoadRow> Roads;
	TArray<FOsdsBridgeDeck> Bridges;
	TArray<FOsdsSurfaceChain> RoadSurface;
	TArray<FOsdsPathRow> Pedestrian;
	TArray<FOsdsLandPolygon> Land;
	TArray<FVector2d> BuildingCentres; // first vertex of each footprint (the built-up rule)
	TArray<TArray<FVector2d>> BuildingFootprints;
	TArray<FOsdsBuildingRow> Buildings;
	TArray<FOsdsPoi> Pois;
	/** Every mapped fuel station in tile units, named or not (a place without a name is not in Pois). */
	TArray<FVector2d> FuelStations;
	/** Mapped street furniture out of the tile's own map data; empty from a helper older than 4.3. */
	TArray<FOsdsStreetItem> StreetItems;
	TArray<FOsdsMapPlace> Places;
	FOsdsSurroundings Around;
	/** helper `ramp_mouths`: where a service road goes underground, tile units (some just outside); empty from an older helper. */
	TArray<FVector2d> RampMouths;
	FString AerialKey;                 // a-<x>-<y>.jpg of the zoom-14 photograph, may be empty
	bool bPartial = false;             // a provider did not answer (coarse ground instead of the measured one, no building facts): worth asking again soon
	int32 Requests = 0;
	FString SourcePath;

	bool IsValid() const { return Grid > 0 && Heights.Num() == (Grid + 1) * (Grid + 1); }

	/** Natural ground height (m) at a point in tile units, clamped to the tile. */
	double HeightAtUnit(const FVector2d& Unit) const;

	/** Height of one grid node. */
	double Node(int32 I, int32 J) const { return Heights[J * (Grid + 1) + I]; }
};

namespace OsdsTileData
{
	/** Parse a helper tile document. Returns false with a path-specific error for malformed data. */
	OSDS_API bool Parse(const FString& JsonText, FOsdsTileData& Out, FString& OutError);
	OSDS_API bool ParseObject(const TSharedPtr<class FJsonObject>& Root, FOsdsTileData& Out, FString& OutError);

	/**
	 * Whether ground like this lies in a town or a city, a park or a lakefront in it among them. A road there without a kerb
	 * is no country road: no hay, field stones, wind pumps or 55 mph signs beside it.
	 */
	OSDS_API bool IsUrban(const FOsdsSurroundings& Around);
	/** IsUrban of the tile's surroundings, behind osds.World.UrbanArea. */
	OSDS_API bool InUrbanArea(const FOsdsTileData& Data);

	/**
	 * Levels the dip the elevation model has at an underground garage's ramp between the two halves of a street
	 * (osds.World.RampMouths): the game builds no tunnel, so the ramp led down into an open pit. Ground within reach of a
	 * mouth that lies between two public streets takes the height from one to the other. It is only ever raised, and less and
	 * less towards the tile's edge, whose heights the neighbour shares. A mouth beside something deeper than a garage's blurred
	 * dip, a motorway or water between the streets (a sunken road, a river walk) is left alone. Parse calls it. Returns the
	 * grid nodes raised.
	 */
	OSDS_API int32 LevelRampMouths(FOsdsTileData& Data, double SideM);

	/** Merge the helper's `buildings <x> <y>` reply into the tile's building rows: measured heights,
	 *  building use and storeys, mapped finishes. Each record names its row by index and centre (as the
	 *  Godot client's BuildingStream.gd did); a record whose centre or base height does not match is
	 *  skipped, so a reply for other rows can never move a building. */
	OSDS_API FOsdsBuildingFactsCount ApplyBuildingFacts(FOsdsTileData& Data, const TSharedPtr<class FJsonObject>& Reply);

	/** Read and parse a tile file. */
	OSDS_API bool LoadFile(const FString& Path, FOsdsTileData& Out, FString& OutError);

	/** Repository paths (the Godot client's data stays the canonical bundle while it is the reference). */
	OSDS_API FString RepositoryRoot();
	OSDS_API FString BundledTilePath(const FIntPoint& Tile);
	OSDS_API bool HasBundledTile(const FIntPoint& Tile);
	/** Bundled zoom-14 aerial photograph (data/tiles/aerial/a-<x>-<y>.jpg), or empty. */
	OSDS_API FString BundledAerialPath(const FString& AerialKey);
}

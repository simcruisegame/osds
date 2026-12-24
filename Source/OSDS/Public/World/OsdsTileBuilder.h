// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "World/OsdsBeingBrain.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileData.h"
#include "World/OsdsScan.h"
#include "World/OsdsTileTimes.h"

struct FOsdsTileData;
class FStaticMeshRenderData;

/** Mesh layers of a tile; each becomes one section of the tile's mesh component. */
enum class EOsdsTileLayer : uint8
{
	Terrain = 0,
	Asphalt,
	Concrete,
	Paint,
	Water,
	Building,
	Props,      // street furniture and palm trunks (opaque, the building material's kinds)
	Foliage,    // palm fronds (masked, two-sided)
	Signs,      // lettering on the facades: no mesh, the material of the tile's text components
	Scenery,    // seen, never touched: wires, grandstands and crowds (the building material's kinds, no collision)
	Crowd,      // a grandstand's raked seating with its people painted on (its own material, no collision, no shadow, out of ray tracing)
	Count
};

/**
 * Surface kinds the building, props and foliage materials branch on (UV1.x).
 * UV0 carries (metres along the face, metres above the building's ground).
 */
namespace OsdsSurfaceKind
{
	inline constexpr float Wall = 0.f;        // stucco with windows on the storey grid
	inline constexpr float Trim = 1.f;        // plain stucco: eyebrows, bands, fins, soffits
	inline constexpr float Roof = 2.f;
	inline constexpr float Neon = 3.f;        // glowing tube, colour in the vertex colour
	inline constexpr float Storefront = 4.f;  // ground-floor glass behind a porch
	inline constexpr float Terrazzo = 5.f;    // porch floor and steps
	inline constexpr float Metal = 6.f;       // painted or galvanised poles
	inline constexpr float Bark = 7.f;        // palm trunk
	inline constexpr float LampGlass = 8.f;   // luminaire lens, lit at night
	inline constexpr float Railing = 9.f;     // balcony glass
	inline constexpr float Frond = 10.f;      // palm leaf card
	inline constexpr float WallFront = 11.f;  // a street facade: shopfront glass in the ground storey
	inline constexpr float DecoFront = 12.f;  // an Art Deco hotel's street facade with shops, washed in coloured light at night
	inline constexpr float DecoUpper = 13.f;  // an Art Deco street facade above a porch, washed in coloured light at night
}

/**
 * A wall's windows by its role (side, back, garage): the fraction added to a window-grid kind in
 * UV1.x (the shaders round the kind). The share of the wall's bays that have a window, in ninths,
 * and whether a house's windows come in pairs. No fraction: every bay.
 */
namespace OsdsWindowRole
{
	inline float Encode(double Share, bool bPairs)
	{
		const int32 Q = FMath::Clamp(FMath::RoundToInt(Share * 9.0), 0, 9);
		return (static_cast<float>((bPairs ? 10 : 0) + Q) + 0.5f) / 48.f;
	}
	/**
	 * Has this bay a window? The building shader works out the same thing in whole numbers (OsdsWorldResources),
	 * so the real frames stand round the drawn panes. Q: the share in ninths.
	 */
	inline bool HasWindow(int32 Bay, int32 SeedBin, int32 Q, bool bPairs)
	{
		if (Q >= 9) return true;
		const int32 Key = bPairs ? FMath::FloorToInt(Bay * 0.5) : Bay;
		const uint32 A = static_cast<uint32>(Key + 28900) % 289u;
		const uint32 C = (A * A * 34u + A + static_cast<uint32>(SeedBin)) % 289u;
		const uint32 D = (C * C * 34u + C) % 289u;
		return (D + 0.5) / 289.0 <= Q / 9.0;
	}
}

/**
 * What a building's walls are built of: the integer part of UV1.y on the building mesh (the
 * fraction is the building's seed). The building shader draws its coursing on the wall kinds.
 */
namespace OsdsWallMaterial
{
	inline constexpr int32 Render = 0;    // painted render or stucco: the plain wall
	inline constexpr int32 Brick = 1;     // US modular brick, running bond
	inline constexpr int32 Siding = 2;    // lap siding (wood, vinyl, fibre cement)
	inline constexpr int32 Block = 3;     // concrete block (CMU), painted or bare
	inline constexpr int32 Stone = 4;     // ashlar stone
	inline constexpr int32 Concrete = 5;  // cast or precast concrete panels
	inline constexpr int32 Metal = 6;     // ribbed metal panels

	/** The UV1.y a building writes: its material plus its 0-1 seed, put mid-bin of the shader's 4096 seed bins. */
	inline float Pack(int32 Material, float Seed01)
	{
		const float Bin = FMath::Clamp(FMath::FloorToFloat(Seed01 * 4096.f), 0.f, 4095.f);
		return static_cast<float>(Material) + (Bin + 0.5f) / 4096.f;
	}
}

/**
 * A wall's corners: UV2 on the building mesh. x = half the span of the facade a wall quad belongs to
 * (its along coordinate, UV0.x, runs from -x at the facade's start to +x at its end), y = which of the
 * two ends are corners, the sum of the flags below. Every other building vertex carries (0.5, 0): no corner.
 * The building shader rounds and wears the arris near a flagged end (OsdsWorldResources, BuildingCode).
 */
namespace OsdsWallCorner
{
	inline constexpr int32 StartConvex = 1;
	inline constexpr int32 StartConcave = 2;
	inline constexpr int32 EndConvex = 4;
	inline constexpr int32 EndConcave = 8;
	/** +along runs against up x the wall's normal (a footprint wound the other way); set with a corner flag only. */
	inline constexpr int32 Mirrored = 16;
	/** Rounded, worn corners and a plinth at the wall's foot; -OsdsNoBuildingEdges draws the walls as before (an A/B). */
	OSDS_API bool IsOn();
}

/** Plain mesh buffers in tile-local centimetres (x east, y south, z up). */
struct OSDS_API FOsdsMeshData
{
	TArray<FVector> Positions;
	TArray<FVector> Normals;
	TArray<FLinearColor> Colors;
	TArray<int32> Indices;
	/** Optional texture coordinates: empty, or one per position. */
	TArray<FVector2D> UV0;
	TArray<FVector2D> UV1;
	/**
	 * Optional third channel (#159). On a road ribbon's carriageway: x = the across-road coordinate (0 at
	 * the ribbon's -R edge, 1 at its +R edge, 0.5 on the centreline), y = the half width in metres, so a
	 * shader has metres from the centreline as (x * 2 - 1) * y. Elsewhere (0.5, 0).
	 */
	TArray<FVector2D> UV2;
	/** UV2.x where a vertex is not on a carriageway: the centreline value (half width 0 says it is not one). */
	static constexpr double AcrossOffRoad = 0.5;

	bool IsEmpty() const { return Indices.Num() == 0; }
	int32 NumTriangles() const { return Indices.Num() / 3; }
	int32 Add(const FVector& P, const FVector& N, const FLinearColor& C = FLinearColor::White);
	/** A vertex with both texture coordinates (layers that use them use them for every vertex). */
	int32 Add(const FVector& P, const FVector& N, const FLinearColor& C, const FVector2D& InUV0, const FVector2D& InUV1);
	/** Add a triangle whose front face looks along Facing (Unreal's winding). */
	void Tri(int32 A, int32 B, int32 C, const FVector& Facing);
	void Quad(int32 A, int32 B, int32 C, int32 D, const FVector& Facing) { Tri(A, B, C, Facing); Tri(A, C, D, Facing); }
};

/** Land-cover mask channels (tile UV, north-west origin). */
namespace OsdsGroundMask
{
	inline constexpr int32 Size = 1024;   // ~0.54 m per texel on a 550 m tile
	// R vegetation, G sand, B paved paths, A water. G and B both full: a paved lot (OsdsGroundLots), not sand.
}

/** One placed palm: a shared mesh variant, tile-local position (cm), yaw and scale. */
struct FOsdsPalmInstance
{
	FVector LocationCm = FVector::ZeroVector;
	float YawDeg = 0.f;
	float Scale = 1.f;
	uint8 Variant = 0;
};

/** A CARLA model placed by rule (OsdsCarlaCatalog entry), tile cm. */
struct FOsdsPropInstance
{
	int32 Entry = INDEX_NONE;
	FVector LocationCm = FVector::ZeroVector;
	float YawDeg = 0.f;
	float Scale = 1.f;
	/** Drawn to this distance (m); 0: the catalogue entry's cull_m. The close-up ground scatter is 40 m. */
	float CullM = 0.f;
	/** Street furniture: the place's colours (OsdsStreetProps::PackTint: tint 1 + amount, tint 2 + amount). */
	FVector4f Tint1 = FVector4f(0.f, 0.f, 0.f, 0.f);
	FVector4f Tint2 = FVector4f(0.f, 0.f, 0.f, 0.f);
};

/** What a race venue has by the hundred (OsdsVenueMeshes): seats with people, fence panels, parked cars, campers, team trucks. */
enum class EOsdsVenueMesh : uint8
{
	SeatsEmpty, SeatsHalf, SeatsFullA, SeatsFullB, SeatsFullC,
	CatchFence, LowFence, TyreWall,
	CarWhite, CarBlack, CarGrey, CarRed, CarBlue, PickupWhite, PickupDark,
	MotorhomeWhite, MotorhomeTan, TravelTrailer, Canopy,
	HaulerWhite, HaulerBlue, HaulerRed, HaulerDark,
	LowFencePosts, // a low fence's post and rail alone: its mesh is the tile's Thin (OsdsThin)
	Count
};

/** One of them, placed: tile cm. */
struct FOsdsVenueInstance
{
	EOsdsVenueMesh Kind = EOsdsVenueMesh::SeatsEmpty;
	FVector LocationCm = FVector::ZeroVector;
	float YawDeg = 0.f;
	float PitchDeg = 0.f;
	FVector3f Scale = FVector3f(1.f);
};

/** One piece of outside wall, kept for the brush (OsdsBrush) until it has painted: tile metres, the window grid as the shader draws it. */
struct FOsdsBrushWall
{
	FVector2d A = FVector2d::ZeroVector;
	FVector2d C = FVector2d::ZeroVector;
	FVector2d N = FVector2d(1.0, 0.0);      // outward
	double GroundM = 0.0;
	double TopM = 0.0;
	double StoreyM = 3.1;
	double BayM = 2.8;
	double WindowM = 1.4;
	double PlinthM = 0.0;
	/** The door's span along the wall; none when they are equal. */
	double Door0 = 0.0, Door1 = 0.0;
	FLinearColor Colour = FLinearColor::Gray;
	float Age = 0.5f;                       // 0 new .. 1 a century old
	int32 SeedBin = 0;
	int32 Rows = 0;
	uint8 Material = 0;                     // OsdsWallMaterial
	uint8 Share = 9;                        // windows, in ninths (OsdsWindowRole)
	bool bPairs = false;
	bool bShop = false;                     // the ground storey is glass
	bool bPitched = false;                  // a frieze and gutter under the eaves
};

/** A piece of street furniture a tile has stood, whatever drew it (a model or the Props mesh): what comes after keeps clear of it. */
struct FOsdsStreetPiece
{
	FVector2d P = FVector2d::ZeroVector;    // tile metres
	double RadiusM = 0.5;                   // the ground it needs to itself
	FName Kind;                             // FOsdsFurniture's kinds, or "driveway"
	bool bMapped = false;                   // OpenStreetMap has it (else a rule)
	bool bGuessed = false;                  // World Sense stood it, clear of every mapped line: a mapped fence or wall never makes way for it
};

/** A street tree placed by rule (OsdsAssetDressing::StreetTrees): AOsdsTrees plants it where the canopy map has no crown. */
struct FOsdsStreetTree
{
	FVector2d P = FVector2d::ZeroVector;    // tile metres
	double HeightM = 0.0;
	double CrownM = 0.0;                    // fits the room to the wall
};

/** The free ground round a place (tile metres, OsdsBeingRooms) and how the ground slopes there (rise over run along x and y). */
struct FOsdsBeingRoom
{
	OsdsBeings::FRoom Room;
	FVector2f Slope = FVector2f::ZeroVector;
};

/** A cow or a dog among the PropInstances (the same LocationCm): where it may go when a car comes (AOsdsLife). */
struct FOsdsAnimalSpot
{
	int32 Entry = INDEX_NONE;
	FVector LocationCm = FVector::ZeroVector;
	FOsdsBeingRoom Room;
};

/** Where a person may stand (OsdsPeople). */
enum class EOsdsPersonSpot : uint8 { Street, Venue };

/** One place for a person beside the road, planned with the tile (OsdsAssetDressing::People, OsdsTrackVenue); AOsdsPeople fills it. */
struct FOsdsPersonSpot
{
	FVector LocationCm = FVector::ZeroVector; // the feet, tile cm
	float YawDeg = 0.f;
	float Rank = 0.f;                         // 0-1: in use while it is under Share times the hour's and the weather's share
	float Share = 1.f;                        // the place's own
	uint32 Hash = 0;
	EOsdsPersonSpot Kind = EOsdsPersonSpot::Street;
	/** Somebody who walks to and fro: the way, a point a metre, tile cm. Empty: stands. */
	TArray<FVector3f> PathCm;
	/** Where he may go when a car comes; one more for each point of PathCm. */
	FOsdsBeingRoom Room;
	TArray<FOsdsBeingRoom> PathRooms;
	/** Away from the fence he stands behind (a unit vector); zero: no fence. */
	FVector2f Back = FVector2f::ZeroVector;
	/** Among the seats of a stand: he looks and cheers, but stays. */
	bool bOnStand = false;
};

/** A small mapped outline that is no building: a bus shelter or a subway stair (#271). OsdsStreetFurniture draws it. */
struct FOsdsOpenOutline
{
	int32 Building = INDEX_NONE;            // its row in FOsdsTileData::Buildings
	FVector2d C = FVector2d::ZeroVector;    // tile metres
	FVector2d Along = FVector2d(1, 0);      // the way its long side runs
	double LengthM = 0.0, WidthM = 0.0;
	FVector2d Entry = FVector2d::ZeroVector; // a stair: the mapped entrance (its open end)
	FVector2d MovedM = FVector2d::ZeroVector; // how far it was moved out of a road as drawn (in C and Entry already)
	FName Kind;                             // "shelter", "subway_entrance", or none: nothing stands there

	/** Metres from P to the rectangle, 0 inside it. */
	double DistanceM(const FVector2d& P) const
	{
		const FVector2d D = P - C;
		const double A = FMath::Max(FMath::Abs(FVector2d::DotProduct(D, Along)) - 0.5 * LengthM, 0.0);
		const double S = FMath::Max(FMath::Abs(FVector2d::CrossProduct(Along, D)) - 0.5 * WidthM, 0.0);
		return FMath::Sqrt(A * A + S * S);
	}
	/** The corners in order round it. */
	TArray<FVector2d> Corners() const
	{
		const FVector2d A = Along * (0.5 * LengthM), S = FVector2d(-Along.Y, Along.X) * (0.5 * WidthM);
		return { C - A - S, C + A - S, C + A + S, C - A + S };
	}
};

/** A parked car: on the ground at a stall's centre (tile cm), facing the traffic beside it. */
struct FOsdsParkedCar
{
	FVector LocationCm = FVector::ZeroVector;
	float YawDeg = 0.f;
	/** Stable random bytes for this stall: which car, and which colour. */
	uint8 Pick = 0;
	uint8 Colour = 0;
};

/**
 * Lettering on a facade: a named place's sign (FOsdsPoi), drawn on the game thread
 * as a text component in the Signs layer's material.
 */
struct FOsdsSign
{
	FString Text;
	/** Centre of the lettering, tile cm, just proud of the wall. */
	FVector LocationCm = FVector::ZeroVector;
	/** The way the letters face (out of the wall), degrees about z. */
	float YawDeg = 0.f;
	/** Cap height, cm. */
	float LetterCm = 50.f;
	/** The widest (or, stacked, the tallest) the lettering may be, cm. */
	float MaxSpanCm = 1000.f;
	/** Letters one above the other: a vertical blade on a tower. */
	bool bStacked = false;
	/** Neon tubes (lit day and night) or painted letters (lit at night by the facade's lamps). */
	bool bNeon = false;
	FLinearColor Colour = FLinearColor::White;
};

/** Everything one tile needs on the game thread; built off it. */
/** A decoded zoom-14 aerial photograph (sRGB pixels), shared read-only by the tile builds. */
struct OSDS_API FOsdsAerialImage
{
	FString Key;
	int32 Width = 0;
	int32 Height = 0;
	TArray<FColor> Pixels;
};

/**
 * The photographs the tile builds read (roof colours), decoded once on a worker and kept on the
 * CPU for the tiles of the same zoom-14 cell (thread-safe; the 8 most recent).
 */
namespace OsdsAerialCache
{
	OSDS_API TSharedPtr<const FOsdsAerialImage, ESPMode::ThreadSafe> Find(const FString& Key);
	OSDS_API void Put(const FString& Key, int32 Width, int32 Height, const TArray<FColor>& Pixels);
	/** The cached image, else decoded from Path (empty: none) and cached. */
	OSDS_API TSharedPtr<const FOsdsAerialImage, ESPMode::ThreadSafe> Load(const FString& Key, const FString& Path);
}

namespace OsdsRoadCheck { struct FTopSurface; }
namespace OsdsSeamWeb { struct FGround; }

struct OSDS_API FOsdsTileBuild
{
	FIntPoint Tile = FIntPoint::ZeroValue;
	double TileSizeM = 0.0;
	FOsdsMeshData Layers[static_cast<int32>(EOsdsTileLayer::Count)];
	TArray<FColor> Mask;                   // OsdsGroundMask::Size^2, linear
	TArray<TArray<FVector2d>> ParkingRings; // the mapped lots' outlines, tile units (OsdsGroundLots::DrawBays)
	/** Metres of street side paved to the buildings on it (no mapped sidewalk needed). */
	double StreetFrontM = 0.0;
	/** Fuel station canopies built on columns over their pumps (4.2). */
	int32 FuelCanopies = 0;
	TArray<TArray<FColor>> MaskMips;       // its mip chain, built on the worker (drawn runs)
	TArray<TArray<FColor>> RecipeMips;     // the ground recipe (OsdsGroundRecipe) and its mips, built on the worker (drawn runs)
	TArray<TArray<FColor>> RoadMemoryMips; // the road's real age, cracks and traffic (OsdsRoadMemory), one level; empty without records
	TArray<FColor> GrassTone;              // OsdsGrass::MapSize^2: the photograph's colour there (sRGB, A 255), empty without one
	TArray<uint32> GrassSeeds;             // Sparse candidate masks for 8 m cells, in row order.
	TArray<FColor> GrassMap;               // OsdsGrass::MapSize^2: the kind of grass, its cover, carriageway edges (drawn runs)
	TArray<TArray<FColor>> ScanMatMips;    // the material map: the scan's classes as detail-kit slices (-OsdsScanMaterials), one level
	FString AerialKey;
	int32 BuildingCount = 0; // the tile's building footprints (OsdsClimate::WildGrassBuiltFactor)
	FOsdsRoadNetwork Roads;
	/** Town and neighbourhood names for the map (the tile's `places`). */
	TArray<FOsdsMapPlace> MapPlaces;

	// Fine terrain grid (metres), (TerrainN+1)^2, after road conditioning.
	int32 TerrainN = 0;
	TArray<float> TerrainHeights;
	/** Only the cut and regraded terrain triangles, retained after installation for TerrainHeightAt. */
	TSharedPtr<const OsdsSeamWeb::FGround, ESPMode::ThreadSafe> WebGround;
	TArray<float> NaturalHeights;
	/** The level (m) of the drawn water in each of WaterCells x WaterCells squares, far below ground where there is none; empty without water. */
	TArray<float> WaterLevels;
	int32 WaterCells = 0;
	/** What water that is, square by square (for the sounds): 0 none, 1 sea, 2 a narrow river or stream that falls, 3 other fresh water. */
	TArray<uint8> WaterKinds;
	/** 4 x 4 squares of the tile, row by row: bit set where its middle is farm land, grass or meadow (for the sounds). */
	uint16 FieldSquares = 0;

	// Transitions (ADR 0008): bit i = EOsdsTransition i has a ground vertex in this tile; ground vertices a road's
	// blend reaches; of those, vertices whose row has a zero width (the realism lint: must be 0).
	uint32 TransitionsUsed = 0;
	int32 BlendVertices = 0;
	int32 BlendZeroWidth = 0;
	double TransitionMs = 0.0; // the per-vertex Transition pass, for the frame-time report
	double RecipeMs = 0.0;     // the ground recipe (OsdsGroundRecipe), on the worker
	double SeamWebMs = 0.0;    // final pavement and ground reconciliation, on the worker
	int32 SeamWebRegions = 0;  // paved regions the Seam Web resolved into one mesh
	/** Paved regions it could not resolve (their old pieces stay): why, and where (latitude, longitude, road names). */
	TArray<FString> SeamWebFailures;

	// Road ends on this tile's edges (seam contracts for neighbours built later).
	TArray<FOsdsSeamEnd> SeamEnds;

	/** The asphalt layer's index ranges (first, end; in order) that are the graded verge past a paved edge or a shoulder: ground, not road.
	 *  The Seam Web reorders the faces and writes these again for the finished list. */
	TArray<FIntPoint> VergeFaces;

	// Every top-surface vertex of every carriageway, tile cm (collision checks).
	TArray<FVector> CarriagewayPoints;

	/**
	 * What is drawn, ready-made on the worker: the layers as one static mesh's render data
	 * (vertex and index buffers, one section per non-empty layer; RenderSlots maps section
	 * to layer). Null in headless runs.
	 */
	TUniquePtr<FStaticMeshRenderData> RenderData;
	TArray<int32> RenderSlots;

	/** Fence mesh, fence cables and overhead wires that fade when thinner than a pixel (OsdsThin): seen, never touched. Empty with the switch off. */
	FOsdsMeshData Thin;
	TUniquePtr<FStaticMeshRenderData> ThinData; // ready-made on the worker, as RenderData
	/** The water you can see into (OsdsRealWater), a mesh of its own; empty with the switch off: the Water layer is drawn then. */
	FOsdsMeshData RealWater;
	TUniquePtr<FStaticMeshRenderData> RealWaterData; // ready-made on the worker, as RenderData
	/** The fence panels' mesh is in Thin: only their posts are drawn as instances. */
	bool bThinFences = false;

	/**
	 * What a tyre stands on (EOsdsSurfaceType) per face of the asphalt and the concrete layer, in the layers' face
	 * order: the map's surface=* and smoothness=* per 32 m of road, a race track's asphalt or concrete, its kerbs.
	 * Empty: AOsdsWorldTile reads the vertex colours as before.
	 */
	TArray<uint8> AsphaltSurface;
	TArray<uint8> ConcreteSurface;

	/** The context record of every ~32 m of road (OsdsCellContext), baked before the detail. */
	TSharedPtr<const struct FOsdsTileContext, ESPMode::ThreadSafe> Context;

	/** The tile scan (OsdsScan), when -OsdsScan or -OsdsScanView asks for it (no reader uses it yet). */
	TSharedPtr<const struct FOsdsTileScan, ESPMode::ThreadSafe> Scan;

	/**
	 * The road layer's faces, binned (OsdsRoadCheck::FTopSurface), made on the worker. An
	 * installed tile hands its layers' triangles to the collision and empties them
	 * (AOsdsWorldTile::Install), so the start pick reads the road faces here: with the
	 * emptied layer it found no road under any start and the game fell back to the nearest
	 * road (Welch, WV, nose at the bank, v2.0.3 release-4).
	 */
	TSharedPtr<const OsdsRoadCheck::FTopSurface, ESPMode::ThreadSafe> RoadTops;

	/**
	 * TINT by colour match (OsdsScan::MatchTints): the place's own grass, soil, sand and
	 * paving hues from its aerial photograph, x1.0 where there is no photograph or too little of
	 * a class. Always made (cheap); the scan's TINT starts from it and an eye may override it.
	 */
	OsdsScan::FTint Tint[64];

	/** Palms to instance on this tile. */
	TArray<FOsdsPalmInstance> PalmInstances;

	/** CARLA models placed by rule: roadside grass and bushes, props (OsdsCarlaCatalog). */
	TArray<FOsdsPropInstance> PropInstances;

	/** What is known of the race track this tile belongs to (OsdsTrackVenue), null elsewhere; and its repeated things. */
	TSharedPtr<const struct FOsdsVenueTile, ESPMode::ThreadSafe> Venue;
	TArray<FOsdsVenueInstance> VenueInstances;
	/** The outside walls, for the brush; emptied when it has painted. */
	TArray<FOsdsBrushWall> BrushWalls;
	/** What the brush painted (OsdsBrush), null when it is off. */
	TSharedPtr<struct FOsdsBrushPaint, ESPMode::ThreadSafe> Brush;
	/** The footprints built as houses (FOsdsTileData::Buildings rows): the street furniture gives each
	 *  its mailbox and driveway. */
	TArray<int32> HomeBuildings;
	/** The footprints built as a fuel station's canopy: a roof on columns, open ground under it (FOsdsTileData::Buildings rows). */
	TArray<int32> CanopyBuildings;

	/** The street furniture that stands (OsdsStreetFurniture), and the mouths of driveways. */
	TArray<FOsdsStreetPiece> StreetPieces;
	/** World Sense's fences, foot to foot (tile metres): no tree comes up through one. */
	TArray<TPair<FVector2d, FVector2d>> GuessedFences;
	/** Metres of carriageway side with a raised median (OsdsMedians). */
	double MedianSideM = 0.0;
	/** Metres of flush town edge whose verge is paving, not soil (OsdsMedians::PaveVerges). */
	double PavedVergeM = 0.0;
	/** The foot of every utility pole (OsdsScenery), tile metres. */
	TArray<FVector2d> PolesM;
	/** Rows of street trees by rule. */
	TArray<FOsdsStreetTree> StreetTrees;

	/** Places for people on the sidewalks and at a race venue. */
	TArray<FOsdsPersonSpot> PeopleSpots;
	/** The animals among PropInstances. */
	TArray<FOsdsAnimalSpot> Animals;
	/** Small outlines BuildBuildings left without walls (osds.World.StreetBoxes). */
	TArray<FOsdsOpenOutline> OpenOutlines;
	/** The homes' driveways (OsdsStreetFurniture::PlanDrives), from the kerb to the wall. */
	TArray<FOsdsOpenOutline> Drives;
	/** The middle of every door in a building's street wall (OsdsTileDetail::BuildBuildings), tile metres. */
	TArray<FVector2d> DoorsM;

	/** Parked cars in the painted stalls of parking lanes. */
	TArray<FOsdsParkedCar> ParkedCars;

	/** Lettering of the named places on their buildings. */
	TArray<FOsdsSign> Signs;

	/** Street-light sources (tile cm, the lamp head's lens centre) for the night light pool. */
	TArray<FVector> LampPointsCm;
	/** The foot of every street light pole, tile cm. */
	TArray<FVector> LampBasesCm;

	int32 ConditionedVertices = 0;
	int32 MarkingQuads = 0;
	int32 StopSigns = 0;
	/** Road signs by rule (OsdsRoadSigns) and the street-name blade pairs on stop sign posts. */
	int32 SpeedLimitSigns = 0;
	int32 WarningSigns = 0;
	int32 ChevronSigns = 0;
	int32 NameBlades = 0;
	/** The foot of every sign post, tile cm (tests: none stands in a carriageway). */
	TArray<FVector> SignPointsCm;
	int32 Buildings = 0;
	int32 Palms = 0;
	int32 StreetLights = 0;
	double MinHeightM = 0.0;
	double MaxHeightM = 0.0;
	double BuildMs = 0.0;
	/** Its parts, for the tile's log line (OsdsTileTimes.h). */
	FOsdsBuildTimes Parts;

	FOsdsMeshData& Layer(EOsdsTileLayer L) { return Layers[static_cast<int32>(L)]; }
	const FOsdsMeshData& Layer(EOsdsTileLayer L) const { return Layers[static_cast<int32>(L)]; }
	int32 NumTriangles() const;

	/** Up-facing triangles by 4 m cell, to ask for their height at a point. */
	struct OSDS_API FTops
	{
		/** One triangle, tile metres. bRoad: a road's own face, not a walk, a verge or ground. */
		void Add(const FVector& P0, const FVector& P1, const FVector& P2, bool bRoad = false);
		/** The height of every triangle over or under P, m. */
		void ForEachAt(const FVector2d& P, TFunctionRef<void(double, bool)> Visit) const;
		bool IsEmpty() const { return Triangles.IsEmpty(); }
		void Empty() { Triangles.Empty(); Cells.Empty(); }
	private:
		friend struct FOsdsTilePacker; // OsdsSavedTiles
		static constexpr double CellM = 4.0;
		struct FTriangle { FVector3f A, B, C; bool bRoad; };
		TArray<FTriangle> Triangles;
		TMultiMap<FIntPoint, int32> Cells;
	};
	/** Tops that lie off the fine grid: raised medians (OsdsMedians), and road verges the Seam Web moved (OsdsSeamWeb). */
	FTops PlantedTops;

	/** Terrain height (m) at tile metres as drawn: the fine grid (matches the mesh), or a planted median's top over it. */
	double TerrainHeightAt(const FVector2d& P) const;
	/**
	 * The one height a thing may stand on (signs, mailboxes, lamps, hydrants): the top of the ground as drawn at P,
	 * terrain, walk or road, looked for near NearM (so a bridge overhead or a road below is not taken for the ground).
	 * Valid once the terrain, road and walk meshes are built. NearM is what the caller expects from the road's profile.
	 * bOutRoad: whether that top is a road's own face (a carriageway, a junction's corner, a shoulder), not its graded verge.
	 */
	double StandingHeightAt(const FVector2d& P, double NearM, bool* bOutRoad = nullptr) const;
	/** Frees its lookup once everything stands (about 2 MB a tile, estimate). */
	void DropStandingIndex() { StandingTops.Empty(); bStandReady = false; }

	/** Retain the rendered building outline after the mesh has been installed. */
	void AddBuildingFootprint(TArray<FVector2d>&& RingM, double BottomM, double TopM);
	/** Does a vertical plant volume touch a building? XY is in tile metres, Z is absolute metres. */
	bool IntersectsBuilding(const FVector2d& SiteM, double RadiusM, double BaseM, double TopM) const;
	/** Has it any building outline (so a plant on a neighbouring tile may need to make way)? */
	bool HasBuildings() const { return BuildingFootprints.Num() > 0; }
	/** Every retained building outline (tile metres), for the ground recipe (OsdsGroundRecipe). */
	void ForEachBuildingFootprint(TFunctionRef<void(const TArray<FVector2d>& RingM)> Visit) const { for (const FBuildingFootprint& F : BuildingFootprints) Visit(F.RingM); }

private:
	friend struct FOsdsTilePacker; // OsdsSavedTiles: every member is kept, or named there as made again
	struct FBuildingFootprint
	{
		TArray<FVector2d> RingM;
		FBox2d BoundsM;
		double BottomM;
		double TopM;
	};
	TArray<FBuildingFootprint> BuildingFootprints;
	TMultiMap<FIntPoint, int32> BuildingCells;
	/** Up-facing road and walk triangles by 4 m cell, filled on the first StandingHeightAt (the build's own thread). */
	mutable FTops StandingTops;
	mutable bool bStandReady = false;
};

/** Rules for what stands beside a road (MUTCD 2A.14 heights are measured from the edge of the travelled way). */
namespace OsdsStanding
{
	/** Ground this far under or over the road's edge is a ditch or a bank: nothing is planted there (estimates). */
	inline bool CanPlant(double GroundM, double EdgeM) { return GroundM >= EdgeM - 1.0 && GroundM <= EdgeM + 0.8; }
	/** What a sign's mounting height counts from: the road's edge, but never under the ground, nor more than 0.5 m over it (estimate). */
	inline double SignBaseM(double GroundM, double EdgeM) { return FMath::Max(GroundM, FMath::Min(EdgeM, GroundM + 0.5)); }
	/** The road height a mailbox is set to: never over its own ground, nor more than 0.25 m under it (estimate). */
	inline double MailboxRoadM(double GroundM, double EdgeM) { return FMath::Clamp(EdgeM, GroundM - 0.25, GroundM); }
}

/** How the roads of two finished tiles lie against each other on their shared edge (OsdsTileBuilder::CheckBorder), in the first tile's metres. */
struct FOsdsBorderCheck
{
	FOsdsSeamCheck Ends;           // the roads that end on the edge in both tiles
	int32 Alone = 0;               // road ends with no road end across: held against whatever the other tile draws there
	int32 Over = 0;                // road edges (one a station) that hang over the edge, of roads along it
	double WorstLooseM = 0.0;      // the largest height difference of those two
	FVector2d WorstLooseP = FVector2d::ZeroVector;
	double WorstGroundM = 0.0;     // the largest height difference of the two tiles' ground on the edge: a crack
	FVector2d WorstGroundP = FVector2d::ZeroVector;
	double WorstMiddleM = 0.0;     // the farthest apart the middles of two roads that meet lie on the edge, sideways
	double WorstSideM = 0.0;       // the same for their paved edges: a bend or another width opens a gap there too
	FVector2d WorstSideP = FVector2d::ZeroVector;
	/** Heights only. The sideways gap is reported beside it, so counts of edges over 2 cm compare with older logs. */
	double WorstM() const { return FMath::Max(Ends.WorstStepM, WorstLooseM); }
};

namespace OsdsTileBuilder
{
	/** Build terrain, road ribbons, curbs, markings, water and the ground mask. Thread-safe, pure. */
	/** Aerial: the tile's photograph when it is on disk already (roof colours); null builds by the rules. RoofPhoto: the sharp one of this tile alone, if here. */
	OSDS_API TSharedRef<FOsdsTileBuild> Build(const FOsdsTileData& Data, double TileSizeM, const TArray<FOsdsSeamEnd>& NeighbourEnds = TArray<FOsdsSeamEnd>(),
		const FOsdsAerialImage* Aerial = nullptr, const FOsdsAerialImage* RoofPhoto = nullptr);

	/**
	 * The last part of Build that needs nothing but the build itself: the graphics card's buffers and the pictures of the mask
	 * and the ground recipe (with bDraw), and the road faces of the start pick. A tile read from the disk (OsdsSavedTiles)
	 * goes through the same code. Any worker.
	 */
	OSDS_API void MakeDrawn(FOsdsTileBuild& Build, bool bDraw);

	/** Seam contracts of built edge neighbours, moved into the frame of Tile. */
	OSDS_API TArray<FOsdsSeamEnd> NeighbourContracts(const FIntPoint& Tile, double TileSizeM, TFunctionRef<const FOsdsTileBuild*(const FIntPoint&)> Find);

	/**
	 * Two finished edge neighbours against each other, whatever contracts they were built with. Read after both are built: a
	 * tile built to a contract has copied it, so only this can see a step left by two built at once or by a road one tile lacks.
	 */
	OSDS_API FOsdsBorderCheck CheckBorder(const FOsdsTileBuild& A, const FOsdsTileBuild& B);

	/**
	 * A tile beside a banked oval with the oval's shelf laid in its source ground (OsdsTracks::ShelfGroundAt), on the fine
	 * terrain grid. False (Out untouched) where there is none, or with osds.World.OvalShelf 0. Build starts with it.
	 */
	OSDS_API bool ShelveOval(const FOsdsTileData& Source, double TileSizeM, FOsdsTileData& Out);

	/**
	 * Outside a banked oval's top edge: the height the oval's shelf gives at P, or its run-off where that is off. Without
	 * the shelf the drawn ground dips to the source ground at a tile's edge; what is built across it (a grandstand) takes this instead. Only the bundled surface, the Transition row and the shared source ground
	 * are read, so both tiles of a Seam get the same. False elsewhere.
	 */
	OSDS_API bool SeamRunOffAt(const FOsdsTileBuild& B, const FVector2d& P, double& OutZ);
	/** A ground cell (heights at its corners 00, 10, 01, 11) is split along 00-11 when those ends differ least. */
	OSDS_API bool SplitsOnMainDiagonal(double H00, double H10, double H01, double H11);
	/**
	 * Lowered ground's banks rise back at no more than 1:1 (interior vertices of an (N+1)^2 grid). Held vertices
	 * (the ground that carries a road) are never lowered, and a lower road's bank stops at them. Returns vertices changed.
	 */
	OSDS_API int32 LimitBankSlopes(TArray<float>& Heights, const TArray<float>& Natural, int32 N, double Cell, const TBitArray<>* Held = nullptr);
	/**
	 * Collapse points of an offset line that would run backwards on the inside of a
	 * bend tighter than the offset (the drawn edge never folds over itself).
	 */
	OSDS_API void UnfoldLine(TArray<FVector2d>& Line, const TArray<FVector2d>& Tangents);

	/** A static mesh's render data from mesh buffers (any thread; one section per part, 2 UV sets, colours). */
	OSDS_API TUniquePtr<FStaticMeshRenderData> MakeRenderData(const TArray<const FOsdsMeshData*>& Parts, bool bLumenCards = true);

	/**
	 * Lumen mesh cards for a mesh built at runtime (any thread, before it is drawn): the editor's
	 * build makes them, a runtime build does not, and without them hardware Lumen shades every ray
	 * that hits the mesh black (#164). Side cards are cut into SideSlabs slices each and the top
	 * into TopSplit x TopSplit, so a card also sees faces behind the mesh's outer ones.
	 * Lumen takes 32 cards a mesh (UE 5.8 LumenMeshCards.cpp, MaxLookupCards), so keep
	 * 4 * SideSlabs + TopSplit * TopSplit (+ 1 underside) within that.
	 */
	OSDS_API void AddLumenCards(FStaticMeshRenderData& Data, int32 SideSlabs = 1, int32 TopSplit = 1, bool bUnderside = true);

	/** Ear-clip a simple polygon (any winding); false if it could not be clipped. */
	OSDS_API bool Triangulate(const TArray<FVector2d>& Ring, TArray<int32>& OutIndices);

	/** World-anchored texture offset (m) for a tile: (tile * size) mod Period, so detail textures run on across seams. */
	/** The ground materials' anchor period: every pattern period divides it (SeamCode, OsdsWorldResources.cpp). */
	inline constexpr double TextureAnchorPeriodM = 1664.0;
	OSDS_API FVector2d TextureAnchorM(const FIntPoint& Tile, double TileSizeM, double PeriodM = TextureAnchorPeriodM);
}

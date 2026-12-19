// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileData.h"
#include "World/OsdsScan.h"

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
	// R vegetation, G sand, B paved paths, A water.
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
	/** Street furniture: the place's colours (OsdsStreetProps::PackTint: tint 1 + amount, tint 2 + amount). */
	FVector4f Tint1 = FVector4f(0.f, 0.f, 0.f, 0.f);
	FVector4f Tint2 = FVector4f(0.f, 0.f, 0.f, 0.f);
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

/** What a placed object in a mesh layer is (OsdsTileAudit reports by it). */
enum class EOsdsObjectKind : uint8
{
	StreetLight,
	PathLamp,
	Bench,
	StopSign,
	Furniture,
	CafeTable,
	Count
};

/**
 * One object a placer wrote into a mesh layer (a pole, a post, a bench): its vertex and index
 * spans in that layer, and its foot. The tile audit (OsdsTileAudit) checks and moves it as one.
 */
struct FOsdsPlacedObject
{
	EOsdsTileLayer Layer = EOsdsTileLayer::Props;
	EOsdsObjectKind Kind = EOsdsObjectKind::Furniture;
	int32 V0 = 0, V1 = 0;   // vertices [V0, V1)
	int32 I0 = 0, I1 = 0;   // indices [I0, I1)
	FVector2d FootM = FVector2d::ZeroVector; // tile metres
	double FootZM = 0.0;                     // the ground it stands on, m
	int32 Lamp = INDEX_NONE;                 // its LampPointsCm entry, or none
};

/** One building in the Building layer: its vertex span, ground (m) and footprint index. */
struct FOsdsBuildingSpan
{
	int32 V0 = 0, V1 = 0;
	int32 I0 = 0, I1 = 0;
	int32 Footprint = INDEX_NONE;
	double GroundM = 0.0;   // the floor's level: the lowest ground at its corners
	double TopM = 0.0;      // the wall top (eave)
};

/** The tile audit's rules (OsdsTileAudit). */
enum class EOsdsAuditRule : uint8
{
	FloatingBuilding,   // a wall's foot more than 5 cm over the ground
	BuriedBuilding,     // the ground covers more than one storey of a wall
	RoofGap,            // the roof's lowest edge more than 5 cm over the wall top
	ObjectInRoad,       // a pole, post, bench, palm or model with its foot inside a carriageway
	BuildingOnRoad,     // part of a footprint inside a carriageway at its level (check only)
	RoadStep,           // a step in the asphalt over 2 cm (check only: the road blend work owns the fix)
	EdgeStep,           // a step at a road's built edge over 5 cm (check only)
	Count
};

/** What the tile audit found, fixed and left on one tile (kept with the build). */
struct FOsdsTileAuditResult
{
	bool bRan = false;
	int32 Passes = 0;
	int32 Found[static_cast<int32>(EOsdsAuditRule::Count)] = {};
	int32 Fixed[static_cast<int32>(EOsdsAuditRule::Count)] = {};
	int32 Removed[static_cast<int32>(EOsdsAuditRule::Count)] = {};
	int32 Left[static_cast<int32>(EOsdsAuditRule::Count)] = {};
	int32 Checked[static_cast<int32>(EOsdsAuditRule::Count)] = {};
	double Ms = 0.0;
	double CheckMs = 0.0;
	bool bOverBudget = false;
};

struct OSDS_API FOsdsTileBuild
{
	FIntPoint Tile = FIntPoint::ZeroValue;
	double TileSizeM = 0.0;
	FOsdsMeshData Layers[static_cast<int32>(EOsdsTileLayer::Count)];
	TArray<FColor> Mask;                   // OsdsGroundMask::Size^2, linear
	TArray<TArray<FColor>> MaskMips;       // its mip chain, built on the worker (drawn runs)
	TArray<TArray<FColor>> RecipeMips;     // the ground recipe (OsdsGroundRecipe) and its mips, built on the worker (drawn runs)
	TArray<TArray<FColor>> ScanMatMips;    // the material map: the scan's classes as detail-kit slices (-OsdsScanMaterials), one level
	FString AerialKey;
	int32 BuildingCount = 0; // the tile's building footprints (OsdsClimate::WildGrassBuiltFactor)
	FOsdsRoadNetwork Roads;
	/** Town and neighbourhood names for the map (the tile's `places`). */
	TArray<FOsdsMapPlace> MapPlaces;

	// Fine terrain grid (metres), (TerrainN+1)^2, after road conditioning.
	int32 TerrainN = 0;
	TArray<float> TerrainHeights;
	TArray<float> NaturalHeights;

	// Transitions (ADR 0008): bit i = EOsdsTransition i has a ground vertex in this tile; ground vertices a road's
	// blend reaches; of those, vertices whose row has a zero width (the realism lint: must be 0).
	uint32 TransitionsUsed = 0;
	int32 BlendVertices = 0;
	int32 BlendZeroWidth = 0;
	double TransitionMs = 0.0; // the per-vertex Transition pass, for the frame-time report
	double RecipeMs = 0.0;     // the ground recipe (OsdsGroundRecipe), on the worker

	// Road ends on this tile's edges (seam contracts for neighbours built later).
	TArray<FOsdsSeamEnd> SeamEnds;

	// Every top-surface vertex of every carriageway, tile cm (collision checks).
	TArray<FVector> CarriagewayPoints;

	/**
	 * What is drawn, ready-made on the worker: the layers as one static mesh's render data
	 * (vertex and index buffers, one section per non-empty layer; RenderSlots maps section
	 * to layer). Null in headless runs.
	 */
	TUniquePtr<FStaticMeshRenderData> RenderData;
	TArray<int32> RenderSlots;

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
	/** The footprints built as houses (FOsdsTileData::Buildings rows): the street furniture gives each
	 *  its mailbox and driveway. */
	TArray<int32> HomeBuildings;

	/** Parked cars in the painted stalls of parking lanes. */
	TArray<FOsdsParkedCar> ParkedCars;

	/** Lettering of the named places on their buildings. */
	TArray<FOsdsSign> Signs;

	/** Street-light sources (tile cm, the lamp head's lens centre) for the night light pool. */
	TArray<FVector> LampPointsCm;

	/** Objects the placers wrote into the mesh layers, and the buildings' spans (OsdsTileAudit). */
	TArray<FOsdsPlacedObject> PlacedObjects;
	TArray<FOsdsBuildingSpan> BuildingSpans;
	/** The tile audit's counts for this tile (OsdsTileAudit::Run). */
	FOsdsTileAuditResult Audit;

	/** Where the next object starts in a layer: pass it to AddPlacedObject when the object is written. */
	struct FObjectMark { EOsdsTileLayer Layer; int32 V0; int32 I0; int32 Lamps; };
	FObjectMark MarkObject(EOsdsTileLayer L) const
	{
		const FOsdsMeshData& M = Layer(L);
		return { L, M.Positions.Num(), M.Indices.Num(), LampPointsCm.Num() };
	}
	/** Record what was written since Mark as one object standing at FootM on FootZM (nothing written: nothing kept). */
	void AddPlacedObject(const FObjectMark& Mark, EOsdsObjectKind Kind, const FVector2d& FootM, double FootZM)
	{
		const FOsdsMeshData& M = Layer(Mark.Layer);
		if (M.Indices.Num() <= Mark.I0) return;
		FOsdsPlacedObject O;
		O.Layer = Mark.Layer; O.Kind = Kind;
		O.V0 = Mark.V0; O.V1 = M.Positions.Num(); O.I0 = Mark.I0; O.I1 = M.Indices.Num();
		O.FootM = FootM; O.FootZM = FootZM;
		O.Lamp = LampPointsCm.Num() > Mark.Lamps ? Mark.Lamps : INDEX_NONE;
		PlacedObjects.Add(O);
	}

	/** A retained building outline (tile metres) by index, and its vertical extent. */
	int32 NumBuildingFootprints() const { return BuildingFootprints.Num(); }
	const TArray<FVector2d>& BuildingRing(int32 Index) const { return BuildingFootprints[Index].RingM; }
	void SetBuildingExtent(int32 Index, double BottomM, double TopM) { BuildingFootprints[Index].BottomM = BottomM; BuildingFootprints[Index].TopM = TopM; }

	int32 ConditionedVertices = 0;
	int32 MarkingQuads = 0;
	int32 StopSigns = 0;
	int32 Buildings = 0;
	int32 Palms = 0;
	int32 StreetLights = 0;
	double MinHeightM = 0.0;
	double MaxHeightM = 0.0;
	double BuildMs = 0.0;

	FOsdsMeshData& Layer(EOsdsTileLayer L) { return Layers[static_cast<int32>(L)]; }
	const FOsdsMeshData& Layer(EOsdsTileLayer L) const { return Layers[static_cast<int32>(L)]; }
	int32 NumTriangles() const;

	/** Terrain height (m) of the fine grid at tile metres (matches the mesh). */
	double TerrainHeightAt(const FVector2d& P) const;

	/** Retain the rendered building outline after the mesh has been installed. */
	void AddBuildingFootprint(TArray<FVector2d>&& RingM, double BottomM, double TopM);
	/** Does a vertical plant volume touch a building? XY is in tile metres, Z is absolute metres. */
	bool IntersectsBuilding(const FVector2d& SiteM, double RadiusM, double BaseM, double TopM) const;
	/** Has it any building outline (so a plant on a neighbouring tile may need to make way)? */
	bool HasBuildings() const { return BuildingFootprints.Num() > 0; }
	/** Every retained building outline (tile metres), for the ground recipe (OsdsGroundRecipe). */
	void ForEachBuildingFootprint(TFunctionRef<void(const TArray<FVector2d>& RingM)> Visit) const { for (const FBuildingFootprint& F : BuildingFootprints) Visit(F.RingM); }

private:
	struct FBuildingFootprint
	{
		TArray<FVector2d> RingM;
		FBox2d BoundsM;
		double BottomM;
		double TopM;
	};
	TArray<FBuildingFootprint> BuildingFootprints;
	TMultiMap<FIntPoint, int32> BuildingCells;
};

namespace OsdsTileBuilder
{
	/** Build terrain, road ribbons, curbs, markings, water and the ground mask. Thread-safe, pure. */
	/** Aerial: the tile's photograph when it is on disk already (roof colours); null builds by the rules. */
	OSDS_API TSharedRef<FOsdsTileBuild> Build(const FOsdsTileData& Data, double TileSizeM, const TArray<FOsdsSeamEnd>& NeighbourEnds = TArray<FOsdsSeamEnd>(),
		const FOsdsAerialImage* Aerial = nullptr);

	/** Seam contracts of built edge neighbours, moved into the frame of Tile. */
	OSDS_API TArray<FOsdsSeamEnd> NeighbourContracts(const FIntPoint& Tile, double TileSizeM, TFunctionRef<const FOsdsTileBuild*(const FIntPoint&)> Find);

	/**
	 * Collapse points of an offset line that would run backwards on the inside of a
	 * bend tighter than the offset (the drawn edge never folds over itself).
	 */
	OSDS_API void UnfoldLine(TArray<FVector2d>& Line, const TArray<FVector2d>& Tangents);

	/** A static mesh's render data from mesh buffers (any thread; one section per part, 2 UV sets, colours). */
	OSDS_API TUniquePtr<FStaticMeshRenderData> MakeRenderData(const TArray<const FOsdsMeshData*>& Parts);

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

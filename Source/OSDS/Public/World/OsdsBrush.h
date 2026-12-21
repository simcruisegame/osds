// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "StaticMeshResources.h"

struct FOsdsTileBuild;
struct FOsdsMeshData;
struct FOsdsAerialImage;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UStaticMesh;

/**
 * The Brush of God (osds.Brush): a few well-placed marks on what the world builder made, and nothing
 * anywhere else. data/knowledge/brush.json says what each kind of surface gets, how often and where
 * (ADR 0012). Paint() runs once per tile on the build's worker: one die per cell, nearly every cell
 * stays clean, and a mark is put where its cause is (a sill, a kerb, a cliff's foot). The dice are a
 * hash of the place, so a place has the same marks at every visit, and no mark crosses a tile's edge.
 *
 * A mark is drawn as a cut-out of the surface's own triangles, a few millimetres over it, that writes
 * into the decal buffer: it cannot float or run over an edge, and a pixel without a mark costs nothing.
 * Stones and scraps are instances of a few small meshes of our own.
 */
namespace OsdsBrush
{
	enum class EFamily : uint8 { Road, Walls, Roofs, Cliffs, Ground, Debris, Count };

	/** The surfaces the table speaks of (its "on"). */
	enum class EHost : uint8 { Asphalt, ConcreteRoad, GravelRoad, Sidewalk, Shoulder, BridgeEnd, Barrier, Wall, RoofPitched, RoofFlat, Cliff, CliffFoot, Grass, Soil, Sand, Count };

	/** How a mark is drawn: the shader's branch (OsdsBrushDraw.cpp, in this order). */
	enum class EShape : uint8
	{
		Crack, Alligator, Seal, Patch, Pothole, Stain, Spots, Dust, Streak, Spall, Lichen, Skid, Scrape, Gully, Strata,
		Leaves, EdgeBreak, Joint, JointLip, Peel, Splash, Tracks, Weeds, Shingles, Count
	};

	/** The small meshes, or Shrub: a CARLA plant where that art is installed. */
	enum class EThing : uint8 { StoneA, StoneB, OutcropA, OutcropB, TyreScrap, Twig, Count, Shrub = Count, None };

	/** What an odds factor can read. */
	enum class EInput : uint8
	{
		Age, Cracks, Traffic, Freeze, Rain, Sun, Autumn, Stop, Driveway, Tree, Commercial, SpeedKph, SlopeAbove, BuildingAge, SlopeDeg, ReliefM, RoadM, Count
	};

	enum class EAt : uint8 { Free, WheelPath, LaneCentre, LaneEdge, Edge, Kerb, Middle, OuterEdge, Span, Top, BodyHeight, SillEnd, Clear, Low, Foot, WindowCorner };
	enum class ELie : uint8 { Any, Along, Across, Down, Level, Diagonal };

	/** Where a mark may never be. */
	enum ENever : uint8 { NeverJunction = 1, NeverBridge = 2, NeverKerb = 4, NeverLane = 8, NeverWalk = 16, NeverVerge = 32, NeverWindow = 64, NeverDoor = 128 };

	struct FOdds
	{
		EInput If = EInput::Age;
		float X0 = 0.f, Y0 = 1.f, X1 = 1.f, Y1 = 1.f;
		float At(float X) const { return FMath::GetMappedRangeValueClamped(FVector2f(X0, X1), FVector2f(Y0, Y1), X); }
	};

	struct FRule
	{
		FString Id;
		EFamily Family = EFamily::Road;
		EHost On = EHost::Asphalt;
		EShape Shape = EShape::Crack;
		EThing Thing = EThing::None;
		/** Marks per 1000 m2, per 100 m, or per end. */
		double Density = 0.0;
		/** Over 0: a rule per length, for cells within this reach of its line (m). */
		double ReachM = 0.0;
		FVector2d Along = FVector2d(1.0, 1.0);
		FVector2d Across = FVector2d(1.0, 1.0);
		FVector2d DepthMm = FVector2d::ZeroVector;
		FVector2f Strength = FVector2f(1.f, 1.f);
		FLinearColor Colour = FLinearColor::Black;
		TArray<FOdds> Odds;
		/** The most the odds can come to, for the first throw. */
		double MaxOdds = 1.0;
		uint8 Never = 0;
		EAt At = EAt::Free;
		ELie Lie = ELie::Any;
		/** A pavement distress: never on a road surveyed as good. */
		bool bDistress = false;
		/** The colour is the wall's own, a shade off. */
		bool bHostTone = false;
		/** Bit i: OsdsWallMaterial i. */
		uint8 Walls = 0xFF;
		FIntPoint Count = FIntPoint(1, 1);
		double SpreadM = 0.0;
		double DrawM = 0.0;
	};

	struct OSDS_API FTable
	{
		TArray<FRule> Rules;
		TArray<int32> Of[static_cast<int32>(EHost::Count)];
		double ClusterWideM = 90.0, ClusterFineM = 28.0;
		int32 Caps[static_cast<int32>(EFamily::Count)] = {};
		int32 StoneCap = 0;
		const FRule* Find(const TCHAR* Id) const;
	};

	/** The table from its text; false, with why, when a row is not complete. */
	OSDS_API bool Parse(const FString& Text, FTable& Out, FString& OutError);
	/** data/knowledge/brush.json, read once; no rules when it cannot be read. */
	OSDS_API const FTable& Table();

	/** The most an odds product and the cluster field come to. */
	inline constexpr double MaxOdds = 4.0;
	inline constexpr double MaxCluster = 3.0;
	/** Cells along a tile's side, the same everywhere, so cells and clusters run on over a seam: 3-5 m each. */
	inline constexpr int32 Cells = 128;
	/** The cluster field at a cell (world cell numbers): 0 over long stretches, at most MaxCluster. */
	OSDS_API double ClusterAt(double CellX, double CellY, const FTable& Table);
	/** Water freezing in cracks, by Koppen-Geiger class (Beck number) and latitude: 0 never .. 1 every winter (estimate). */
	OSDS_API float FreezeOf(uint8 Koppen, double LatDeg);

	/** The families switched on (bit i: EFamily i), 0 with osds.Brush 0. Any thread. */
	OSDS_API uint32 Families();
	OSDS_API double Density();
	OSDS_API bool BumpsOn();
	/** The old shader layers the brush replaces: bit 0 the road's stamps, seals and skid marks, bit 1 the sill streaks. */
	OSDS_API bool ReplacesRoadLayer();
	OSDS_API bool ReplacesWallLayer();
}

/** One mark: tile metres. */
struct FOsdsBrushMark
{
	FVector3f Centre = FVector3f::ZeroVector;
	FVector3f U = FVector3f(1.f, 0.f, 0.f); // the mark's length
	FVector3f V = FVector3f(0.f, 1.f, 0.f);
	FVector3f N = FVector3f(0.f, 0.f, 1.f);
	FVector2f Half = FVector2f(1.f, 1.f);
	FColor Colour = FColor::Black;          // A: strength
	float Seed = 0.f;
	uint32 Rank = 0;
	int16 Rule = 0;
	OsdsBrush::EShape Shape = OsdsBrush::EShape::Crack;
	OsdsBrush::EFamily Family = OsdsBrush::EFamily::Road;
	OsdsBrush::EHost Host = OsdsBrush::EHost::Asphalt;
};

/** One loose thing: tile metres. */
struct FOsdsBrushThing
{
	FVector3f At = FVector3f::ZeroVector;
	FRotator3f Turn = FRotator3f::ZeroRotator;
	FVector3f Scale = FVector3f(1.f);
	FVector3f Colour = FVector3f(0.2f);
	float DrawM = 100.f;
	uint32 Rank = 0;
	int16 Rule = 0;
	OsdsBrush::EThing Kind = OsdsBrush::EThing::StoneA;
	OsdsBrush::EFamily Family = OsdsBrush::EFamily::Debris;
};

/** A pothole the tyres feel: tile metres, a smooth bowl. */
struct FOsdsBrushBump
{
	FVector2f At = FVector2f::ZeroVector;
	float Radius = 0.f;
	float Depth = 0.f;
};

/** What the brush painted on a tile. */
struct OSDS_API FOsdsBrushPaint
{
	FOsdsBrushPaint() = default;
	FOsdsBrushPaint(const FOsdsBrushPaint&) = delete;
	FOsdsBrushPaint& operator=(const FOsdsBrushPaint&) = delete;
	FOsdsBrushPaint(FOsdsBrushPaint&&) = default;
	FOsdsBrushPaint& operator=(FOsdsBrushPaint&&) = default;

	TArray<FOsdsBrushMark> Marks;
	TArray<FOsdsBrushThing> Things;
	TArray<FOsdsBrushBump> Bumps;

	/** The cut-outs, ready to draw: nine near pieces and one for the cliffs; only those with a mark. */
	struct FPiece
	{
		TUniquePtr<FStaticMeshRenderData> Data;
		int32 Triangles = 0;
		float CullM = 0.f;
	};
	TArray<FPiece> Pieces;

	int32 PerFamily[static_cast<int32>(OsdsBrush::EFamily::Count)] = {};
	int32 Triangles = 0;
	/** The buffers the tile keeps: marks, things, bumps and the cut-outs' vertices. */
	int64 Bytes = 0;
	double Ms = 0.0;
	/** How many cells asked where they lie, of OsdsBrush::Cells squared. */
	int32 Looked = 0;
};

namespace OsdsBrush
{
	struct FPaintOptions
	{
		uint32 Families = 0xFFFFFFFFu;
		double Density = 1.0;
		/** The place's photograph (zoom 14), for the colour of stones and soil; may be null. */
		const FOsdsAerialImage* Photo = nullptr;
		/** Make the cut-outs' render data too (drawn runs). */
		bool bRenderData = false;
		/** The cut-outs as plain meshes (tests). */
		TArray<FOsdsMeshData>* OutMeshes = nullptr;
	};

	/** Paints a built tile (any thread; its mesh layers and road memory must still be there) and sets Build.Brush. */
	OSDS_API void Paint(FOsdsTileBuild& Build, const FPaintOptions& Options);

	/** How far (m) the road is down at a point (tile metres) for a tyre. */
	OSDS_API double DipM(const TArray<FOsdsBrushBump>& Bumps, const FVector2d& P);
	/** How deep a tyre of this radius can sink into a hole this long: R - sqrt(R^2 - (L/2)^2). */
	inline double TyreSinkM(double HoleM, double RadiusM) { return RadiusM - FMath::Sqrt(FMath::Max(0.0, RadiusM * RadiusM - 0.25 * HoleM * HoleM)); }

	// Drawing (OsdsBrushDraw.cpp, game thread).
	OSDS_API FString MarkMaterialPath();
	OSDS_API FString ThingMaterialPath();
	/** The masters: built from code in the editor, else the saved assets. */
	OSDS_API UMaterialInterface* MarkMaster();
	OSDS_API UMaterialInterface* ThingMaster();
	/** The one instance every mark draws with; it carries the switches and the rain. */
	OSDS_API UMaterialInstanceDynamic* MarkMaterial();
	OSDS_API UStaticMesh* ThingMesh(EThing Kind);
	/** Makes or loads both materials and every thing's mesh now, behind the loading screen: the first tile with potholes cost a 637 ms frame (#278). */
	OSDS_API void Warm();
	/** A thing's shape in plain buffers (cm). */
	OSDS_API void BuildThing(EThing Kind, int32 Lod, FOsdsMeshData& Out);
	/** Road water 0..1 (the live weather): holes and cracks fill, dust washes off. */
	OSDS_API void SetWet(float Wet);
	/** The switches again, on the material and on every tile standing. */
	OSDS_API void ApplySwitches();
}

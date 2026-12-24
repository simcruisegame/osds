// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsSavedTiles.h"

#include "OsdsSeamWeb.h"
#include "OsdsThin.h"
#include "Gameplay/OsdsPreferences.h"
#include "Knowledge/OsdsPlaceAI.h"
#include "Knowledge/OsdsPlaceGraph.h"
#include "Knowledge/OsdsPlaceGraphSubsystem.h"
#include "Live/OsdsSavedPlaces.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsRealWater.h"
#include "World/OsdsStreetProps.h"
#include "World/OsdsTileData.h"
#include "World/OsdsGeo.h"
#include "World/OsdsTracks.h"

#include "Async/ParallelFor.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "Hash/xxhash.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Compression.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/CoreDelegates.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "StaticMeshResources.h"
#include "Tasks/Pipe.h"

#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogOsdsSavedTiles, Log, All);

static TAutoConsoleVariable<int32> CVarSaveTiles(TEXT("osds.World.SaveTiles"), 1,
	TEXT("1: a finished tile is kept on the disk and read at the next visit; 0: every visit builds it again. Read when a tile is asked for."));

// ---------------------------------------------------------------------------------------------
// The bytes of a tile. One function a struct, both ways. OSDS_KEEP names every member of a struct in order: the compiler
// refuses it when a member is added and not named here, so nothing new is ever forgotten in the files.

namespace OsdsSavedTiles
{
	struct FStream
	{
		bool bLoading = false;
		bool bFailed = false;
		TArray<uint8> Out;
		const uint8* In = nullptr;
		int64 Size = 0, At = 0;
		TArray<FName> Names;
		TMap<FName, int32> NameIndex;
		TArray<TPair<FString, int32>>* Parts = nullptr;

		bool Has(int64 N) { if (bFailed || N < 0 || N > Size - At) { bFailed = true; return false; } return true; }
		void Raw(void* P, int64 N)
		{
			if (!bLoading) { Out.Append(static_cast<const uint8*>(P), static_cast<int32>(N)); return; }
			if (!Has(N)) { FMemory::Memzero(P, N); return; }
			FMemory::Memcpy(P, In + At, N);
			At += N;
		}
		void Mark(const TCHAR* Name) { if (Parts) Parts->Emplace(Name, Out.Num()); }
	};

	/** Count numbers of Width bytes, Comp to a thing: all first bytes together, then all second ones, one coordinate after the other. Packs far better. */
	static void Planes(FStream& A, void* Data, int64 Count, int32 Comp, int32 Width)
	{
		const int64 Bytes = Count * Width, Rows = Count / Comp;
		if (Bytes == 0) return;
		uint8* D = static_cast<uint8*>(Data);
		if (A.bLoading) { if (!A.Has(Bytes)) return; }
		else A.Out.AddUninitialized(static_cast<int32>(Bytes));
		uint8* To = A.bLoading ? nullptr : A.Out.GetData() + A.Out.Num() - Bytes;
		const uint8* From = A.In + A.At;
		const int64 Stride = static_cast<int64>(Comp) * Width;
		for (int32 C = 0; C < Comp; ++C)
		for (int32 W = 0; W < Width; ++W)
		{
			uint8* P = D + C * Width + W;
			if (A.bLoading) { for (int64 i = 0; i < Rows; ++i, P += Stride) *P = From[i]; From += Rows; }
			else { for (int64 i = 0; i < Rows; ++i, P += Stride) To[i] = *P; To += Rows; }
		}
		if (A.bLoading) A.At += Bytes;
	}

	/** 64-bit numbers: as 32-bit ones where every one of them comes back the same to the last bit. */
	static void Reals(FStream& A, double* Data, int64 Count, int32 Comp)
	{
		uint8 bSmall = 1;
		TArray<float> Small;
		if (!A.bLoading)
		{
			Small.SetNumUninitialized(static_cast<int32>(Count));
			for (int64 i = 0; i < Count; ++i)
			{
				Small[i] = static_cast<float>(Data[i]);
				const double Back = static_cast<double>(Small[i]);
				if (FMemory::Memcmp(&Back, &Data[i], sizeof(double)) != 0) { bSmall = 0; break; }
			}
		}
		A.Raw(&bSmall, 1);
		if (!bSmall) { Planes(A, Data, Count, Comp, 8); return; }
		if (A.bLoading)
		{
			if (!A.Has(Count * 4)) return;
			Small.SetNumUninitialized(static_cast<int32>(Count));
		}
		Planes(A, Small.GetData(), Count, Comp, 4);
		if (A.bLoading) for (int64 i = 0; i < Count; ++i) Data[i] = Small[i];
	}

	template <typename T> requires (std::is_arithmetic_v<T> || std::is_enum_v<T>)
	void S(FStream& A, T& V) { A.Raw(&V, sizeof(T)); }
	static void S(FStream& A, FIntPoint& V) { A.Raw(&V, sizeof(V)); }
	static void S(FStream& A, FVector& V) { A.Raw(&V, sizeof(V)); }
	static void S(FStream& A, FVector2d& V) { A.Raw(&V, sizeof(V)); }
	static void S(FStream& A, FVector3f& V) { A.Raw(&V, sizeof(V)); }
	static void S(FStream& A, FVector2f& V) { A.Raw(&V, sizeof(V)); }
	static void S(FStream& A, FVector4f& V) { A.Raw(&V, sizeof(V)); }
	static void S(FStream& A, FLinearColor& V) { A.Raw(&V, sizeof(V)); }
	static void S(FStream& A, FBox2d& V) { S(A, V.Min); S(A, V.Max); uint8 b = V.bIsValid ? 1 : 0; S(A, b); V.bIsValid = b != 0; }
	static void S(FStream& A, FDateTime& V) { int64 T = V.GetTicks(); S(A, T); if (A.bLoading) V = FDateTime(FMath::Clamp<int64>(T, 0, FDateTime::MaxValue().GetTicks())); }

	static void S(FStream& A, FString& V)
	{
		int32 N = V.Len();
		S(A, N);
		if (!A.bLoading) { A.Raw(const_cast<TCHAR*>(*V), N * sizeof(TCHAR)); return; }
		V.Reset();
		if (N == 0 || !A.Has(static_cast<int64>(N) * sizeof(TCHAR))) return;
		TArray<TCHAR>& Chars = V.GetCharArray();
		Chars.SetNumUninitialized(N + 1);
		A.Raw(Chars.GetData(), N * sizeof(TCHAR));
		Chars[N] = 0;
	}

	/** A name's number differs from one start of the game to the next: its text goes in once, at the end. */
	static void S(FStream& A, FName& V)
	{
		int32 I = 0;
		if (!A.bLoading)
		{
			if (const int32* Known = A.NameIndex.Find(V)) I = *Known;
			else { I = A.Names.Add(V); A.NameIndex.Add(V, I); }
		}
		S(A, I);
		if (!A.bLoading) return;
		if (A.Names.IsValidIndex(I)) V = A.Names[I];
		else { V = NAME_None; A.bFailed = true; }
	}

	template <typename K, typename V> void S(FStream& A, TPair<K, V>& P);
	template <typename K, typename V> void S(FStream& A, TMap<K, V>& M);
	template <typename K, typename V> void S(FStream& A, TMultiMap<K, V>& M);
	template <typename T> void S(FStream& A, TArray<T>& V);
	template <typename T, int32 N> void S(FStream& A, T (&V)[N]) { for (T& E : V) S(A, E); }

	template <typename T> void S(FStream& A, TArray<T>& V)
	{
		int32 N = V.Num();
		S(A, N);
		if (A.bLoading)
		{
			V.Reset();
			if (!A.Has(N)) return; // everything takes a byte at least
		}
		if constexpr (std::is_same_v<T, FVector> || std::is_same_v<T, FVector2d> || std::is_same_v<T, double>)
		{
			constexpr int32 Comp = sizeof(T) / sizeof(double);
			if (A.bLoading) { if (!A.Has(static_cast<int64>(N) * Comp * 4)) return; V.SetNumUninitialized(N); }
			Reals(A, reinterpret_cast<double*>(V.GetData()), static_cast<int64>(N) * Comp, Comp);
		}
		else if constexpr (std::is_same_v<T, FLinearColor> || std::is_same_v<T, FVector3f> || std::is_same_v<T, FVector2f> || std::is_same_v<T, float>)
		{
			if (A.bLoading) { if (!A.Has(static_cast<int64>(N) * sizeof(T))) return; V.SetNumUninitialized(N); }
			Planes(A, V.GetData(), static_cast<int64>(N) * (sizeof(T) / 4), sizeof(T) / 4, 4);
		}
		else if constexpr (std::is_same_v<T, FColor>)
		{
			if (A.bLoading) { if (!A.Has(static_cast<int64>(N) * 4)) return; V.SetNumUninitialized(N); }
			Planes(A, V.GetData(), static_cast<int64>(N) * 4, 4, 1);
		}
		else if constexpr (std::is_same_v<T, int32> || std::is_same_v<T, uint32>)
		{
			// Each number less the one before it: corners of neighbouring triangles are close.
			TArray<uint32> Step;
			if (A.bLoading) { if (!A.Has(static_cast<int64>(N) * 4)) return; V.SetNumUninitialized(N); }
			Step.SetNumUninitialized(N);
			uint32 Last = 0;
			if (!A.bLoading) for (int32 i = 0; i < N; ++i) { Step[i] = static_cast<uint32>(V[i]) - Last; Last = static_cast<uint32>(V[i]); }
			Planes(A, Step.GetData(), N, 1, 4);
			if (A.bLoading) for (int32 i = 0; i < N; ++i) { Last += Step[i]; V[i] = static_cast<T>(Last); }
		}
		else if constexpr (std::is_same_v<T, uint8>)
		{
			if (A.bLoading) V.SetNumUninitialized(N);
			A.Raw(V.GetData(), N);
		}
		else
		{
			if (A.bLoading) V.Reserve(FMath::Min(N, 1 << 20));
			for (int32 i = 0; i < N && !A.bFailed; ++i) S(A, A.bLoading ? V.AddDefaulted_GetRef() : V[i]);
		}
	}

	template <typename K, typename V> void S(FStream& A, TPair<K, V>& P) { S(A, P.Key); S(A, P.Value); }

	/** In the order they lie, so that a look-up that takes the first of several takes the same one. */
	template <typename FK, typename FV, typename M> void Pairs(FStream& A, M& Map)
	{
		int32 N = Map.Num();
		S(A, N);
		if (!A.bLoading) { for (auto& KV : Map) { S(A, const_cast<FK&>(KV.Key)); S(A, KV.Value); } return; }
		Map.Empty();
		if (!A.Has(N)) return;
		Map.Reserve(FMath::Min(N, 1 << 20));
		for (int32 i = 0; i < N && !A.bFailed; ++i) { FK Key{}; FV Value{}; S(A, Key); S(A, Value); Map.Add(MoveTemp(Key), MoveTemp(Value)); }
	}
	template <typename K, typename V> void S(FStream& A, TMap<K, V>& M) { Pairs<K, V>(A, M); }
	template <typename K, typename V> void S(FStream& A, TMultiMap<K, V>& M) { Pairs<K, V>(A, M); }

	template <typename... T> void All(FStream& A, T&... V) { (S(A, V), ...); }

#define OSDS_KEEP(Type, ...) static void S(FStream& A, Type& V) { auto& [__VA_ARGS__] = V; All(A, __VA_ARGS__); }

	OSDS_KEEP(FMade, a, b, c, d, e, f, g)
	OSDS_KEEP(FOsdsSeamEnd, a, b, c, d, e, f, g, h, i, j)
	OSDS_KEEP(FOsdsMeshData, a, b, c, d, e, f, g)
	OSDS_KEEP(FOsdsPalmInstance, a, b, c, d)
	OSDS_KEEP(FOsdsPropInstance, a, b, c, d, e, f, g)
	OSDS_KEEP(FOsdsVenueInstance, a, b, c, d, e)
	OSDS_KEEP(FOsdsBrushWall, a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, q, r, s, t)
	OSDS_KEEP(FOsdsStreetPiece, a, b, c, d, e)
	OSDS_KEEP(FOsdsStreetTree, a, b, c)
	OSDS_KEEP(OsdsBeings::Vec, a, b)
	static void S(FStream& A, OsdsBeings::FRoom& V) { auto& [a, b, c] = V; All(A, a, b); A.Raw(c.data(), c.size()); }
	OSDS_KEEP(FOsdsBeingRoom, a, b)
	OSDS_KEEP(FOsdsAnimalSpot, a, b, c)
	OSDS_KEEP(FOsdsPersonSpot, a, b, c, d, e, f, g, h, i, j, k)
	OSDS_KEEP(FOsdsOpenOutline, a, b, c, d, e, f, g, h)
	OSDS_KEEP(FOsdsParkedCar, a, b, c, d)
	OSDS_KEEP(FOsdsSign, a, b, c, d, e, f, g, h)
	OSDS_KEEP(FOsdsMapPlace, a, b, c, d)
	static void S(FStream& A, OsdsScan::FTint& V) { static_assert(sizeof(V) == 6); A.Raw(&V, sizeof(V)); }

	OSDS_KEEP(FOsdsRibbonStation, a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, q, r)
	OSDS_KEEP(FOsdsRibbonSide, a, b, c, d, e, f, g, h, i)
	OSDS_KEEP(FOsdsRibbon, a, b, c, d, e, f, g, h, i, j, k, l, m, n, o)
	OSDS_KEEP(FOsdsRoadPad, a, b, c, d, e)
	OSDS_KEEP(FOsdsRacingStrip, a, b, c, d)
	OSDS_KEEP(FOsdsCrossing, a, b, c, d, e, f, g, h, i, j, k, l)

	OSDS_KEEP(FOsdsFactSet::FEntry, a, b)
	OSDS_KEEP(FOsdsFactSet, a)
	OSDS_KEEP(FOsdsCellSide, a, b, c, d, e, f, g, h, i, j)
	OSDS_KEEP(FOsdsCellContext, a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, q, r, s, t)
	OSDS_KEEP(FOsdsPlacedPoint, a, b, c, d, e, f, g, h)
	static void S(FStream& A, FOsdsTileContext& V)
	{
		auto& [a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, q, BakeMs] = V;
		All(A, a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p, q); // not how long it took
	}
	OSDS_KEEP(FOsdsBuildingPlan, a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p)
	static void S(FStream& A, FOsdsTilePlan& V)
	{
		auto& [a, b, c, d, e, BakeMs] = V;
		All(A, a, b, c, d, e); // not how long it took
	}

	OSDS_KEEP(OsdsSeamWeb::FGround::FTriangle, a, b, c)
	OSDS_KEEP(OsdsSeamWeb::FGround, a, b)
}

/** The members nobody else may see (friend of the build, its lists of tops and its roads). */
struct FOsdsTilePacker
{
	using FStream = OsdsSavedTiles::FStream;

	static void Tops(FStream& A, FOsdsTileBuild::FTops& V)
	{
		auto& [Triangles, Cells] = V;
		int32 N = Triangles.Num();
		OsdsSavedTiles::S(A, N);
		if (A.bLoading) { Triangles.Reset(); if (!A.Has(N)) return; }
		for (int32 i = 0; i < N && !A.bFailed; ++i)
		{
			auto& [a, b, c, bRoad] = A.bLoading ? Triangles.AddDefaulted_GetRef() : Triangles[i];
			OsdsSavedTiles::All(A, a, b, c, bRoad);
		}
		OsdsSavedTiles::S(A, Cells);
	}

	static void Roads(FStream& A, FOsdsRoadNetwork& V, const FIntPoint& Tile)
	{
		auto& [Ribbons, BridgeChanges, Crossings, Pads, TileSizeM, NumContractedEnds, NumVenueCuts, bOvalRules, bOneGround, RacingNextDoor,
			OpenEndReachM, OvalFrame, OvalSurface, Bins, CrossingsOf] = V;
		OsdsSavedTiles::All(A, Ribbons, BridgeChanges, Crossings, Pads, TileSizeM, NumContractedEnds, NumVenueCuts, bOvalRules, bOneGround, RacingNextDoor, OpenEndReachM, Bins, CrossingsOf);
		// The oval's frame and surface come from the track lists, the same in every tile.
		uint8 bOval = OvalFrame.IsValid() ? 1 : 0;
		OsdsSavedTiles::S(A, bOval);
		if (A.bLoading && !A.bFailed && !V.TakeOval(bOval != 0, Tile)) A.bFailed = true;
	}

	static void Build(FStream& A, FOsdsTileBuild& V)
	{
		using OsdsSavedTiles::S;
		using OsdsSavedTiles::All;
		auto& [Tile, TileSizeM, Layers, Mask, ParkingRings, StreetFrontM, FuelCanopies, MaskMips, RecipeMips, RoadMemoryMips, GrassTone, GrassSeeds, GrassMap,
			ScanMatMips, AerialKey, BuildingCount, RoadNet, MapPlaces, TerrainN, TerrainHeights, WebGround, NaturalHeights, WaterLevels, WaterCells, WaterKinds, FieldSquares,
			TransitionsUsed, BlendVertices, BlendZeroWidth, TransitionMs, RecipeMs, SeamWebMs, SeamWebRegions, SeamWebFailures, SeamEnds, VergeFaces, CarriagewayPoints,
			RenderData, RenderSlots, Thin, ThinData, RealWater, RealWaterData, bThinFences, AsphaltSurface, ConcreteSurface, Context, Scan, RoadTops, Tint,
			PalmInstances, PropInstances, Venue, VenueInstances, BrushWalls, Brush, HomeBuildings, CanopyBuildings, StreetPieces, GuessedFences, MedianSideM, PavedVergeM,
			PolesM, StreetTrees, PeopleSpots, Animals, OpenOutlines, Drives, DoorsM, ParkedCars, Signs, LampPointsCm, LampBasesCm, ConditionedVertices, MarkingQuads, StopSigns,
			SpeedLimitSigns, WarningSigns, ChevronSigns, NameBlades, SignPointsCm, Buildings, Palms, StreetLights, MinHeightM, MaxHeightM, BuildMs, Parts, PlantedTops,
			BuildingFootprints, BuildingCells, StandingTops, bStandReady] = V;
		All(A, Tile, TileSizeM);
		for (int32 i = 0; i < UE_ARRAY_COUNT(V.Layers); ++i) { S(A, V.Layers[i]); A.Mark(*FString::Printf(TEXT("layer %d"), i)); }
		All(A, Mask, ParkingRings, StreetFrontM, FuelCanopies);
		A.Mark(TEXT("mask"));
		// MaskMips, RecipeMips, RenderData, RenderSlots, ThinData, RealWaterData, RoadTops: made again (OsdsTileBuilder::MakeDrawn).
		// RoadMemoryMips and Brush come after a build. Scan and ScanMatMips belong to -OsdsScan, which saves nothing.
		// Venue, StandingTops: the builder's own notes, read by nobody after it. The times of the build are not the read tile's.
		All(A, GrassTone, GrassSeeds, GrassMap, AerialKey, BuildingCount);
		A.Mark(TEXT("grass"));
		Roads(A, RoadNet, Tile);
		A.Mark(TEXT("roads"));
		All(A, MapPlaces, TerrainN, TerrainHeights, NaturalHeights, WaterLevels, WaterCells, WaterKinds, FieldSquares);
		A.Mark(TEXT("ground"));
		Shared(A, WebGround);
		A.Mark(TEXT("web ground"));
		All(A, TransitionsUsed, BlendVertices, BlendZeroWidth, SeamWebRegions, SeamWebFailures, SeamEnds, VergeFaces, CarriagewayPoints);
		A.Mark(TEXT("seams"));
		All(A, Thin, RealWater, bThinFences, AsphaltSurface, ConcreteSurface);
		A.Mark(TEXT("thin and water"));
		Shared(A, Context);
		A.Mark(TEXT("context"));
		S(A, V.Tint);
		All(A, PalmInstances, PropInstances, VenueInstances, BrushWalls);
		A.Mark(TEXT("placed models"));
		All(A, HomeBuildings, CanopyBuildings, StreetPieces, GuessedFences, MedianSideM, PavedVergeM, PolesM, StreetTrees);
		A.Mark(TEXT("street pieces"));
		All(A, PeopleSpots, Animals, OpenOutlines, Drives, DoorsM, ParkedCars, Signs, LampPointsCm, LampBasesCm);
		A.Mark(TEXT("people, cars, signs"));
		All(A, ConditionedVertices, MarkingQuads, StopSigns, SpeedLimitSigns, WarningSigns, ChevronSigns, NameBlades, SignPointsCm, Buildings, Palms, StreetLights, MinHeightM, MaxHeightM);
		Tops(A, PlantedTops);
		A.Mark(TEXT("counts and tops"));
		int32 N = BuildingFootprints.Num();
		S(A, N);
		if (A.bLoading) { BuildingFootprints.Reset(); if (!A.Has(N)) return; }
		for (int32 i = 0; i < N && !A.bFailed; ++i)
		{
			auto& [Ring, Bounds, Bottom, Top] = A.bLoading ? BuildingFootprints.AddDefaulted_GetRef() : BuildingFootprints[i];
			All(A, Ring, Bounds, Bottom, Top);
		}
		S(A, BuildingCells);
		A.Mark(TEXT("footprints"));
	}

	template <typename T> static void Shared(FStream& A, TSharedPtr<const T, ESPMode::ThreadSafe>& P)
	{
		uint8 bThere = P.IsValid() ? 1 : 0;
		OsdsSavedTiles::S(A, bThere);
		if (!bThere) { if (A.bLoading) P.Reset(); return; }
		if (!A.bLoading) { OsdsSavedTiles::S(A, const_cast<T&>(*P)); return; }
		const TSharedRef<T, ESPMode::ThreadSafe> Made = MakeShared<T, ESPMode::ThreadSafe>();
		OsdsSavedTiles::S(A, *Made);
		P = Made;
	}
};

namespace OsdsSavedTiles
{
	namespace
	{
		constexpr uint32 Magic = 0x5444534F; // "OSDT"
		constexpr int32 ChunkBytes = 4 << 20;
		constexpr int64 MostBytes = 1 << 30; // no tile comes near it: a damaged length, not a tile

		struct FHead
		{
			uint32 Magic = 0;
			uint32 Format = 0;
			uint64 Code = 0;
			int64 RawBytes = 0;
			int64 Chunks = 0;
		};
		struct FChunk
		{
			int64 Packed = 0;
			uint64 Hash = 0;
		};
		uint64 HashOf(const void* Data, int64 Bytes) { return FXxHash64::HashBuffer(Data, static_cast<uint64>(Bytes)).Hash; }

		/** One file at a time. Never destroyed: the program ends with it. */
		UE::Tasks::FPipe& Writer() { static UE::Tasks::FPipe* Pipe = new UE::Tasks::FPipe(TEXT("OsdsSavedTiles")); return *Pipe; }
		std::atomic<bool> bClosing{ false };
		std::atomic<int32> Waiting{ 0 };
		std::atomic<int32> NumRead{ 0 }, NumRefused{ 0 }, NumWritten{ 0 };
		/** The part of the look that stays for a whole world: worked out by Start (120 ms the first time), not for every tile. */
		FString FixedLook;
		/** Set on the game thread while no tile is being made. */
		FString TestFolder;
		FString WorkOutFixedLook();
	}

	bool IsOn()
	{
		static const bool bAsked = FParse::Param(FCommandLine::Get(), TEXT("OsdsSavedTiles"));
		if (!TestFolder.IsEmpty()) return true;
		// The scan's switches look at a tile as it is built, and live map data must not outlive its day.
		static const bool bNever = FParse::Param(FCommandLine::Get(), TEXT("OsdsLive")) || FParse::Param(FCommandLine::Get(), TEXT("OsdsScan"))
			|| FParse::Param(FCommandLine::Get(), TEXT("OsdsScanView")) || FParse::Param(FCommandLine::Get(), TEXT("OsdsAerialGround")) || FParse::Param(FCommandLine::Get(), TEXT("OsdsRoadCheck"));
		return CVarSaveTiles.GetValueOnAnyThread() != 0 && !bNever && (bAsked || OsdsPreferences::IsEnabled());
	}

	FString Folder() { return TestFolder.IsEmpty() ? FPaths::ProjectSavedDir() / TEXT("WorldCache") : TestFolder; }

	FCounts Counts() { return { NumRead.load(), NumRefused.load(), NumWritten.load() }; }
	FForTest::FForTest(const FString& InFolder) { check(IsInGameThread() && TestFolder.IsEmpty()); TestFolder = InFolder; }
	FForTest::~FForTest() { WaitForWrites(); TestFolder.Reset(); }
	void FForTest::WaitForWrites() const { Writer().WaitUntilEmpty(); }

	FString Look()
	{
		check(IsInGameThread());
		TArray<FString> Parts;
		for (const TCHAR* Prefix : { TEXT("osds.World."), TEXT("osds.Track."), TEXT("osds.Ground."), TEXT("osds.Lumen.") })
		{
			IConsoleManager::Get().ForEachConsoleObjectThatStartsWith(FConsoleObjectVisitor::CreateLambda([&Parts](const TCHAR* Name, IConsoleObject* Object)
			{
				IConsoleVariable* Var = Object->AsVariable();
				if (Var && Var->GetString() != Var->GetDefaultValue()) Parts.Add(FString(Name) + TEXT("=") + Var->GetString());
			}), Prefix);
		}
		Parts.Sort();
		Parts.Add(FixedLook.IsEmpty() ? WorkOutFixedLook() : FixedLook);
		Parts.Add(FString::Printf(TEXT("month %d, drawn %d, thin %d, water %d"), OsdsCellContext::CurrentMonth(), FApp::CanEverRender() ? 1 : 0, OsdsThin::IsOn() ? 1 : 0, OsdsRealWater::IsOn() ? 1 : 0));
		return FString::Join(Parts, TEXT("; "));
	}

	namespace
	{
	FString WorkOutFixedLook()
	{
		TArray<FString> Parts;
		// Our own switches, all of them: a look that did not need its own files costs only space.
		const TCHAR* Cmd = FCommandLine::Get();
		FString Token;
		while (FParse::Token(Cmd, Token, false))
		{
			if (Token.StartsWith(TEXT("-OsdsNo")) || Token.StartsWith(TEXT("-OsdsOld")) || Token.StartsWith(TEXT("-OsdsFurniture")) || Token.StartsWith(TEXT("-OsdsWorldBuild"))
				|| Token.StartsWith(TEXT("-OsdsPlace")) || Token.StartsWith(TEXT("-OsdsBaked"))) Parts.Add(Token);
		}
		for (const TCHAR* Name : { TEXT("OSDS_NO_STAND_RULE"), TEXT("OSDS_NO_BRIDGE_RULE"), TEXT("OSDS_NO_CONTRACTS"), TEXT("OSDS_OVAL_RULES"), TEXT("OSDS_SEAM_WEB"), TEXT("OSDS_SEAM_GRADE"),
			TEXT("OSDS_ROOF_FILL_GATE"), TEXT("OSDS_TRACK_SURFACE"), TEXT("OSDS_ALL_TRACKS") })
		{
			const FString Value = FPlatformMisc::GetEnvironmentVariable(Name);
			if (!Value.IsEmpty()) Parts.Add(FString(Name) + TEXT("=") + Value);
		}
		Parts.Sort();
		// Which models can stand: a tile built before they were loaded has code-built boxes in their place.
		const TArray<FOsdsCarlaEntry>& Models = OsdsCarlaCatalog::Entries();
		FXxHash64Builder Usable;
		for (int32 i = 0; i < Models.Num(); ++i)
		{
			const uint8 bThere = !Models[i].bFurniture || OsdsStreetProps::Problem(i).IsEmpty() ? 1 : 0;
			Usable.Update(*Models[i].Key, Models[i].Key.Len() * sizeof(TCHAR));
			Usable.Update(&bThere, 1);
		}
		Parts.Add(FString::Printf(TEXT("models %016llx"), Usable.Finalize().Hash));
		return FString::Join(Parts, TEXT("; "));
	}
	}

	uint64 CodeStamp()
	{
		static const uint64 Stamp = []()
		{
			TArray<FString> Lines;
			FString Version;
			GConfig->GetString(TEXT("/Script/EngineSettings.GeneralProjectSettings"), TEXT("ProjectVersion"), Version, GGameIni);
			Lines.Add(FString::Printf(TEXT("%s, format %u"), *Version, FormatVersion));
			auto File = [&Lines](const FString& Path)
			{
				const FFileStatData Stat = IFileManager::Get().GetStatData(*Path);
				if (Stat.bIsValid) Lines.Add(FString::Printf(TEXT("%s %lld %lld"), *FPaths::GetCleanFilename(Path), Stat.FileSize, Stat.ModificationTime.GetTicks()));
			};
#if IS_MONOLITHIC
			File(FPlatformProcess::ExecutablePath());
#else
			File(FModuleManager::Get().GetModuleFilename(TEXT("OSDS")));
#endif
			// The files the builder reads: rules, tracks, models, bundled tiles. Not the cars, sounds and drawings.
			const FString Data = OsdsTileData::RepositoryRoot() / TEXT("data");
			for (const TCHAR* Sub : { TEXT("assets"), TEXT("carla"), TEXT("climate"), TEXT("imagery"), TEXT("knowledge"), TEXT("look"), TEXT("map"), TEXT("observed"), TEXT("tiles"), TEXT("tracks"), TEXT("tuning"), TEXT("ai"), TEXT("art/props") })
			{
				IFileManager::Get().IterateDirectoryStatRecursively(*(Data / Sub), [&Lines, &Data](const TCHAR* Name, const FFileStatData& Stat)
				{
					if (!Stat.bIsDirectory) Lines.Add(FString::Printf(TEXT("%s %lld %lld"), Name + FMath::Min(Data.Len(), FCString::Strlen(Name)), Stat.FileSize, Stat.ModificationTime.GetTicks()));
					return true;
				});
			}
			Lines.Sort();
			const FString All = FString::Join(Lines, TEXT("\n"));
			return HashOf(*All, All.Len() * sizeof(TCHAR));
		}();
		return Stamp;
	}

	FString FileOf(const FIntPoint& Tile, double SideM, const FString& InLook)
	{
		// The tile size as it is, to the last bit: every length in the tile hangs on it.
		FXxHash64Builder Hash;
		Hash.Update(&SideM, sizeof(SideM));
		double Lon = 0.0, Lat = 0.0;
		OsdsGeo::TileToLonLat(FVector2d(Tile.X + 0.5, Tile.Y + 0.5), Lon, Lat);
		const FOsdsTrack* Track = OsdsTracks::Near(Lon, Lat);
		const FString All = InLook + TEXT("; ") + (Track ? Track->Id : FString());
		Hash.Update(*All, All.Len() * sizeof(TCHAR));
		return Folder() / FString::Printf(TEXT("%s-%016llx-%016llx.tile"), *OsdsTileName(Tile), Hash.Finalize().Hash, CodeStamp());
	}

	uint32 AreaStamp(const FIntPoint& Tile)
	{
		FOsdsAreaPrior Prior;
		if (!OsdsPlaceAI::ForArea(OsdsPlaceAI::AreaOf(Tile), Prior)) return 0;
		FOsdsFactSet Facts;
		OsdsPlaceAI::ToFacts(Prior, Facts);
		return GetTypeHash(Facts.Describe()) | 1u;
	}

	void ToBytes(const FOsdsTileBuild& Build, const FMade& Made, const FOsdsTilePlan* Plan, TArray<uint8>& Out, TArray<TPair<FString, int32>>* OutParts)
	{
		FStream A;
		A.Parts = OutParts;
		int64 Guess = 4 << 20;
		for (const FOsdsMeshData& L : Build.Layers) Guess += static_cast<int64>(L.Positions.Num()) * 112 + static_cast<int64>(L.Indices.Num()) * 4;
		A.Out.Reserve(static_cast<int32>(FMath::Min(Guess, MostBytes)));
		int64 NamesAt = 0;
		A.Raw(&NamesAt, sizeof(NamesAt));
		// Writing reads only.
		S(A, const_cast<FMade&>(Made));
		A.Mark(TEXT("made from"));
		FOsdsTilePacker::Build(A, const_cast<FOsdsTileBuild&>(Build));
		uint8 bPlan = Plan ? 1 : 0;
		S(A, bPlan);
		if (Plan) S(A, *const_cast<FOsdsTilePlan*>(Plan));
		A.Mark(TEXT("building plans"));
		NamesAt = A.Out.Num();
		FMemory::Memcpy(A.Out.GetData(), &NamesAt, sizeof(NamesAt));
		TArray<FString> Texts;
		for (const FName& N : A.Names) Texts.Add(N.ToString());
		S(A, Texts);
		A.Mark(TEXT("names"));
		Out = MoveTemp(A.Out);
	}

	bool FromBytes(TConstArrayView<uint8> Bytes, FOsdsTileBuild& Build, FMade& Made, TSharedPtr<FOsdsTilePlan, ESPMode::ThreadSafe>& Plan)
	{
		FStream A;
		A.bLoading = true;
		A.In = Bytes.GetData();
		A.Size = Bytes.Num();
		int64 NamesAt = 0;
		A.Raw(&NamesAt, sizeof(NamesAt));
		if (A.bFailed || NamesAt < A.At || NamesAt > A.Size) return false;
		const int64 BodyAt = A.At;
		A.At = NamesAt;
		TArray<FString> Texts;
		S(A, Texts);
		if (A.bFailed || A.At != A.Size) return false;
		for (const FString& T : Texts) { if (T.Len() >= NAME_SIZE) return false; A.Names.Add(FName(*T)); }
		A.At = BodyAt;
		A.Size = NamesAt;
		S(A, Made);
		FOsdsTilePacker::Build(A, Build);
		uint8 bPlan = 0;
		S(A, bPlan);
		Plan.Reset();
		if (bPlan && !A.bFailed)
		{
			Plan = MakeShared<FOsdsTilePlan, ESPMode::ThreadSafe>();
			S(A, *Plan);
		}
		return !A.bFailed && A.At == A.Size;
	}

	bool Write(const FString& File, TConstArrayView<uint8> Bytes)
	{
		FHead Head;
		Head.Magic = Magic;
		Head.Format = FormatVersion;
		Head.Code = CodeStamp();
		Head.RawBytes = Bytes.Num();
		Head.Chunks = FMath::DivideAndRoundUp<int64>(Bytes.Num(), ChunkBytes);
		TArray<FChunk> Chunks;
		TArray<uint8> Out;
		const int64 Front = sizeof(FHead) + Head.Chunks * sizeof(FChunk) + sizeof(uint64);
		Out.Reserve(static_cast<int32>(Front + Bytes.Num() / 3));
		Out.SetNumZeroed(static_cast<int32>(Front));
		for (int64 c = 0; c < Head.Chunks; ++c)
		{
			const int32 Raw = static_cast<int32>(FMath::Min<int64>(ChunkBytes, Bytes.Num() - c * ChunkBytes));
			int32 Packed = FCompression::CompressMemoryBound(NAME_Oodle, Raw, COMPRESS_BiasSpeed);
			const int32 At = Out.AddUninitialized(Packed);
			if (!FCompression::CompressMemory(NAME_Oodle, Out.GetData() + At, Packed, Bytes.GetData() + c * ChunkBytes, Raw, COMPRESS_BiasSpeed)) return false;
			Out.SetNum(At + Packed, EAllowShrinking::No);
			Chunks.Add({ Packed, HashOf(Out.GetData() + At, Packed) });
		}
		FMemory::Memcpy(Out.GetData(), &Head, sizeof(Head));
		FMemory::Memcpy(Out.GetData() + sizeof(Head), Chunks.GetData(), Chunks.Num() * sizeof(FChunk));
		const uint64 FrontHash = HashOf(Out.GetData(), Front - sizeof(uint64));
		FMemory::Memcpy(Out.GetData() + Front - sizeof(uint64), &FrontHash, sizeof(FrontHash));
		// Beside it first: a game that ends here leaves no half tile under the name.
		const FString Half = File + FString::Printf(TEXT(".%u.half"), FPlatformProcess::GetCurrentProcessId());
		if (FFileHelper::SaveArrayToFile(Out, *Half) && IFileManager::Get().Move(*File, *Half, true, true, false, true)) return true;
		IFileManager::Get().Delete(*Half, false, true, true);
		return false;
	}

	bool Read(const FString& File, TArray<uint8>& Bytes, FString& OutWhy)
	{
		TArray<uint8> In;
		if (!FFileHelper::LoadFileToArray(In, *File, FILEREAD_Silent)) { OutWhy = TEXT("it cannot be read"); return false; }
		FHead Head;
		if (In.Num() < static_cast<int32>(sizeof(Head) + sizeof(uint64))) { OutWhy = TEXT("damaged: too short"); return false; }
		FMemory::Memcpy(&Head, In.GetData(), sizeof(Head));
		if (Head.Magic != Magic) { OutWhy = TEXT("damaged: no tile file"); return false; }
		if (Head.Format != FormatVersion || Head.Code != CodeStamp()) { OutWhy = TEXT("another version of the game made it"); return false; }
		if (Head.RawBytes <= 0 || Head.RawBytes > MostBytes || Head.Chunks != FMath::DivideAndRoundUp<int64>(Head.RawBytes, ChunkBytes)) { OutWhy = TEXT("damaged: its length"); return false; }
		const int64 Front = sizeof(FHead) + Head.Chunks * sizeof(FChunk) + sizeof(uint64);
		uint64 FrontHash = 0;
		if (In.Num() < Front) { OutWhy = TEXT("damaged: too short"); return false; }
		FMemory::Memcpy(&FrontHash, In.GetData() + Front - sizeof(uint64), sizeof(uint64));
		if (FrontHash != HashOf(In.GetData(), Front - sizeof(uint64))) { OutWhy = TEXT("damaged: its list"); return false; }
		TArray<FChunk> Chunks;
		Chunks.SetNumUninitialized(static_cast<int32>(Head.Chunks));
		FMemory::Memcpy(Chunks.GetData(), In.GetData() + sizeof(Head), Chunks.Num() * sizeof(FChunk));
		TArray<int64> Starts;
		int64 At = Front;
		for (const FChunk& C : Chunks)
		{
			Starts.Add(At);
			if (C.Packed <= 0 || C.Packed > In.Num() - At) { OutWhy = TEXT("damaged: too short"); return false; }
			At += C.Packed;
		}
		if (At != In.Num()) { OutWhy = TEXT("damaged: too long"); return false; }
		Bytes.SetNumUninitialized(static_cast<int32>(Head.RawBytes));
		std::atomic<bool> bGood{ true };
		ParallelFor(Chunks.Num(), [&](int32 c)
		{
			const uint8* From = In.GetData() + Starts[c];
			const int64 RawAt = static_cast<int64>(c) * ChunkBytes;
			const int32 Raw = static_cast<int32>(FMath::Min<int64>(ChunkBytes, Head.RawBytes - RawAt));
			if (HashOf(From, Chunks[c].Packed) != Chunks[c].Hash || !FCompression::UncompressMemory(NAME_Oodle, Bytes.GetData() + RawAt, Raw, From, static_cast<int32>(Chunks[c].Packed))) bGood = false;
		});
		if (!bGood) { OutWhy = TEXT("damaged: its contents"); return false; }
		return true;
	}

	bool Fits(const FOsdsTileBuild& Build, const FMade& Made, const TArray<FOsdsSeamEnd>& Contracts, bool bPhotoNow, bool bSharpNow, const FDateTime& NowUtc, FString& OutWhy)
	{
		const FTimespan Age = NowUtc - Made.Utc;
		const int32 Days = Made.bPartial ? PartialDays : FullDays;
		if (Age > FTimespan::FromDays(Days) || Age < FTimespan::FromDays(-1)) { OutWhy = FString::Printf(TEXT("older than %d days"), Days); return false; }
		if (!Made.bPhoto && bPhotoNow) { OutWhy = TEXT("the photograph has come since"); return false; }
		if (Made.SharpPx == 0 && bSharpNow) { OutWhy = TEXT("the sharp photograph has come since"); return false; }
		if (Made.Area != AreaStamp(Build.Tile)) { OutWhy = TEXT("the area was read again"); return false; }
		// The neighbours that stand: the ends it was built to, or ends that meet its own.
		const double Side = Build.TileSizeM;
		auto EdgeOf = [Side](const FVector2d& P) { return FMath::Abs(P.X) < 1e-3 ? 0 : FMath::Abs(P.X - Side) < 1e-3 ? 1 : FMath::Abs(P.Y) < 1e-3 ? 2 : FMath::Abs(P.Y - Side) < 1e-3 ? 3 : -1; };
		for (int32 Edge = 0; Edge < 4; ++Edge)
		{
			auto On = [&](const TArray<FOsdsSeamEnd>& From) { return From.FilterByPredicate([&](const FOsdsSeamEnd& E) { return EdgeOf(E.P) == Edge; }); };
			const TArray<FOsdsSeamEnd> Now = On(Contracts), Then = On(Made.Contracts);
			if (Now.IsEmpty()) continue;
			bool bSame = Now.Num() == Then.Num();
			for (int32 i = 0; i < Now.Num() && bSame; ++i)
			{
				const FOsdsSeamEnd &A = Now[i], &B = Then[i];
				bSame = A.P.Equals(B.P, 1e-6) && A.T.Equals(B.T, 1e-6) && A.bBridge == B.bBridge && A.bTrack == B.bTrack && A.bHasGrade == B.bHasGrade
					&& FMath::Max(FMath::Max(FMath::Abs(A.HL - B.HL), FMath::Abs(A.HC - B.HC)), FMath::Max(FMath::Abs(A.HR - B.HR), FMath::Abs(A.HalfW - B.HalfW))) < 1e-6;
			}
			if (bSame) continue;
			const FOsdsSeamCheck Check = FOsdsRoadNetwork::CheckSeams(On(Build.SeamEnds), Now);
			// 2 cm: the road docs' limit for a step (paved_joins, max_step_m). Ends alone on both sides are roads that miss each other.
			if (Check.WorstStepM > 0.02 || Check.WorstWidthM > 0.02 || (Check.AloneOwn.Num() > 0 && Check.AloneNeighbour.Num() > 0))
			{
				OutWhy = FString::Printf(TEXT("its roads do not meet the tile beside it (step %.1f cm, width %.1f cm, %d and %d roads alone)"),
					Check.WorstStepM * 100.0, Check.WorstWidthM * 100.0, Check.AloneOwn.Num(), Check.AloneNeighbour.Num());
				return false;
			}
		}
		return true;
	}

	TSharedPtr<FOsdsTileBuild> Load(const FString& File, const TArray<FOsdsSeamEnd>& Contracts, TFunctionRef<bool(const FString&)> PhotoHere, bool bSharpNow, FMade& OutMade, FString& OutWhy)
	{
		OutWhy.Reset();
		if (!IFileManager::Get().FileExists(*File)) return nullptr;
		TArray<uint8> Bytes;
		TSharedPtr<FOsdsTilePlan, ESPMode::ThreadSafe> Plan;
		const double Started = FPlatformTime::Seconds();
		if (!Read(File, Bytes, OutWhy)) { IFileManager::Get().Delete(*File, false, true, true); return nullptr; }
		const double Unpacked = FPlatformTime::Seconds();
		TSharedRef<FOsdsTileBuild> Out = MakeShared<FOsdsTileBuild>();
		if (!FromBytes(Bytes, *Out, OutMade, Plan))
		{
			OutWhy = TEXT("damaged: no whole tile");
			IFileManager::Get().Delete(*File, false, true, true);
			return nullptr;
		}
		// It stays: the tile built instead takes its place.
		if (!Fits(*Out, OutMade, Contracts, PhotoHere(OutMade.AerialKey), bSharpNow, FDateTime::UtcNow(), OutWhy)) { ++NumRefused; return nullptr; }
		const double Filled = FPlatformTime::Seconds();
		if (Plan.IsValid()) OsdsPlaceHub::StorePlan(*Plan);
		Out->Parts.Start();
		OsdsTileBuilder::MakeDrawn(*Out, FApp::CanEverRender());
		const double Done = FPlatformTime::Seconds();
		Out->BuildMs = (Done - Started) * 1000.0;
		OsdsSavedPlaces::Touch(File);
		++NumRead;
		UE_LOG(LogOsdsSavedTiles, Display, TEXT("Tile %s read from the disk: %.1f MB, read and unpacked %.0f ms, filled %.0f ms, made ready to draw %.0f ms"),
			*OsdsTileName(Out->Tile), Bytes.Num() / 1048576.0, (Unpacked - Started) * 1000.0, (Filled - Unpacked) * 1000.0, (Done - Filled) * 1000.0);
		return Out;
	}

	void SaveLater(const FString& File, const FOsdsTileBuild& Build, const FMade& Made)
	{
		// A disk that cannot keep up must not fill the memory: about 40 MB each (estimate). The tile is saved at its next build.
		if (Build.Scan.IsValid() || Waiting.load() >= 6) return;
		const double Started = FPlatformTime::Seconds();
		TArray<uint8> Bytes;
		const TSharedPtr<const FOsdsTilePlan, ESPMode::ThreadSafe> Plan = OsdsPlaceHub::FindPlan(Build.Tile);
		ToBytes(Build, Made, Plan.Get(), Bytes);
		const double CopyMs = (FPlatformTime::Seconds() - Started) * 1000.0;
		++Waiting;
		Writer().Launch(TEXT("OsdsSaveTile"), [File, CopyMs, Bytes = MoveTemp(Bytes), Tile = Build.Tile]()
		{
			if (bClosing) { --Waiting; return; }
			const double From = FPlatformTime::Seconds();
			const bool bOk = Write(File, Bytes);
			--Waiting;
			if (bOk)
			{
				++NumWritten;
				UE_LOG(LogOsdsSavedTiles, Display, TEXT("Tile %s saved: %.1f MB as %.1f MB, copied %.0f ms, written %.0f ms behind it"), *OsdsTileName(Tile), Bytes.Num() / 1048576.0,
				IFileManager::Get().FileSize(*File) / 1048576.0, CopyMs, (FPlatformTime::Seconds() - From) * 1000.0);
			}
			else
			{
				UE_LOG(LogOsdsSavedTiles, Warning, TEXT("Tile %s was not saved: the disk is full or the folder cannot be written"), *OsdsTileName(Tile));
			}
			static std::atomic<int32> Written{ 0 };
			// The space holds during a long drive too, not only at the next start.
			if (bOk && Written.fetch_add(1) % 32 == 31) OsdsSavedPlaces::KeepTilesWithinSpace();
		}, UE::Tasks::ETaskPriority::BackgroundLow);
	}

	void Start()
	{
		check(IsInGameThread());
		if (IsOn()) FixedLook = WorkOutFixedLook();
		static bool bStarted = false;
		if (bStarted) return;
		bStarted = true;
		FCoreDelegates::OnEnginePreExit.AddLambda([]() { bClosing = true; Writer().WaitUntilEmpty(); });
	}

	int32 RemoveOld(const FString& InFolder)
	{
		const FString Ours = FString::Printf(TEXT("-%016llx.tile"), CodeStamp());
		TArray<FString> Old;
		IFileManager::Get().IterateDirectory(*InFolder, [&](const TCHAR* Name, bool bFolder)
		{
			const FString File(Name);
			// A half file of a game that runs now is minutes old at most.
			const bool bHalf = File.EndsWith(TEXT(".half")) && FDateTime::UtcNow() - IFileManager::Get().GetTimeStamp(Name) > FTimespan::FromHours(1.0);
			if (!bFolder && (bHalf || (File.EndsWith(TEXT(".tile")) && !File.EndsWith(Ours)))) Old.Add(File);
			return true;
		});
		int32 Removed = 0;
		for (const FString& File : Old) Removed += IFileManager::Get().Delete(*File, false, true, true) ? 1 : 0;
		return Removed;
	}
}

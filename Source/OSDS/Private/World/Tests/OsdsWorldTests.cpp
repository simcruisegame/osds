// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsTransitions.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Async/ParallelFor.h"
#include "Async/TaskGraphInterfaces.h"
#include "CollisionQueryParams.h"
#include "Misc/Crc.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/ScopeExit.h"
#include "Misc/Paths.h"
#include "ProceduralMeshComponent.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRegionalTerrain.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"
#include "World/OsdsTileManager.h"
#include "World/OsdsWater.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldSubsystem.h"
#include "World/OsdsWorldTile.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsWorldTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	double MiamiTileSizeM()
	{
		return FOsdsWorldFrame::ForPlace(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat).TileSizeM;
	}

	/** Every bundled zoom-16 tile (data/tiles/<x>_<y>.json). */
	TArray<FIntPoint> BundledTiles()
	{
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data"), TEXT("tiles"), TEXT("*_*.json")), true, false);
		TArray<FIntPoint> Out;
		for (const FString& File : Files)
		{
			FString X, Y;
			if (FPaths::GetBaseFilename(File).Split(TEXT("_"), &X, &Y) && X.IsNumeric() && Y.IsNumeric())
			{
				Out.Add(FIntPoint(FCString::Atoi(*X), FCString::Atoi(*Y)));
			}
		}
		Out.Sort([](const FIntPoint& A, const FIntPoint& B) { return A.X != B.X ? A.X < B.X : A.Y < B.Y; });
		return Out;
	}

	/**
	 * Build tiles the way the streamer does: one after another, each reading the
	 * seam contracts of the neighbours already built (the start tile first, then
	 * outward), so seams are checked as a drive produces them.
	 */
	TMap<FIntPoint, TSharedPtr<FOsdsTileBuild>> BuildAll(TArray<FIntPoint> Tiles, double TileSizeM, TArray<FString>& Errors)
	{
		const FIntPoint Start(18180, 27908);
		Tiles.Sort([Start](const FIntPoint& A, const FIntPoint& B)
		{
			const int32 DA = FMath::Max(FMath::Abs(A.X - Start.X), FMath::Abs(A.Y - Start.Y));
			const int32 DB = FMath::Max(FMath::Abs(B.X - Start.X), FMath::Abs(B.Y - Start.Y));
			if (DA != DB) return DA < DB;
			return A.X != B.X ? A.X < B.X : A.Y < B.Y;
		});
		TMap<FIntPoint, TSharedPtr<FOsdsTileBuild>> Out;
		for (const FIntPoint& Tile : Tiles)
		{
			FOsdsTileData Data;
			FString Error;
			if (!OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(Tile), Data, Error)) { Errors.Add(Error); continue; }
			const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(Tile, TileSizeM, [&Out](const FIntPoint& T) -> const FOsdsTileBuild*
			{
				const TSharedPtr<FOsdsTileBuild>* Found = Out.Find(T);
				return Found ? Found->Get() : nullptr;
			});
			Out.Add(Tile, OsdsTileBuilder::Build(Data, TileSizeM, Contracts));
		}
		return Out;
	}

	/** A transient game world for spawning tiles and tracing their collision. */
	struct FTestWorld
	{
		UWorld* World = nullptr;
		FTestWorld()
		{
			World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsWorldTest"));
			FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
			Context.SetCurrentWorld(World);
			World->InitializeActorsForPlay(FURL());
			World->GetWorldSettings()->NotifyBeginPlay();
		}
		~FTestWorld()
		{
			GEngine->DestroyWorldContext(World);
			World->DestroyWorld(false);
		}
	};
}

namespace OsdsWorldTest
{
	/**
	 * Tick a streamer the way a frame would: one streaming step, then the game
	 * thread's queued tasks (asynchronous collision cooking finishes there).
	 */
	void Pump(AOsdsWorldStreamer* Streamer)
	{
		Streamer->TickStreaming(0.016f);
		FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
		FPlatformProcess::Sleep(0.005f);
	}
}

using namespace OsdsWorldTest;

#if !UE_BUILD_SHIPPING
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLandscapeRayTracingTest, "OSDS.World.Landscape.RayTracingDiagnostic", OsdsWorldTest::Flags)
bool FOsdsLandscapeRayTracingTest::RunTest(const FString& Parameters)
{
	const FString OriginalCommandLine = FCommandLine::Get();
	ON_SCOPE_EXIT { FCommandLine::Set(*OriginalCommandLine); };
	FTestWorld TestWorld;

	FCommandLine::Set(TEXT("-unattended"));
	const AOsdsRegionalTerrain* Normal = TestWorld.World->SpawnActor<AOsdsRegionalTerrain>();
	const UProceduralMeshComponent* NormalMesh = Normal ? Normal->FindComponentByClass<UProceduralMeshComponent>() : nullptr;
	if (!TestNotNull(TEXT("the normal landscape has a mesh"), NormalMesh)) return false;
	TestTrue(TEXT("the normal landscape participates in ray tracing"), NormalMesh->bVisibleInRayTracing != 0);

	FCommandLine::Append(TEXT(" -OsdsLandscapeNoRayTracing"));
	const AOsdsRegionalTerrain* Diagnostic = TestWorld.World->SpawnActor<AOsdsRegionalTerrain>();
	const UProceduralMeshComponent* DiagnosticMesh = Diagnostic ? Diagnostic->FindComponentByClass<UProceduralMeshComponent>() : nullptr;
	if (!TestNotNull(TEXT("the diagnostic landscape still has a mesh"), DiagnosticMesh)) return false;
	TestTrue(TEXT("the diagnostic landscape still renders in the main pass"), DiagnosticMesh->bRenderInMainPass != 0);
	TestFalse(TEXT("the diagnostic landscape is excluded from ray tracing"), DiagnosticMesh->bVisibleInRayTracing != 0);
	return true;
}
#endif

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLandscapeApertureTest, "OSDS.World.Landscape.GeometryAperture", OsdsWorldTest::Flags)
bool FOsdsLandscapeApertureTest::RunTest(const FString& Parameters)
{
	// No original vertex is in the footprint. A vertex-only or centroid cull cannot keep the exterior intact.
	TArray<FVector> Positions = {{0.0, 0.0, 0.0}, {12.0, 0.0, 12.0}, {0.0, 12.0, 0.0},
		{20.0, 0.0, 20.0}, {22.0, 0.0, 22.0}, {20.0, 2.0, 20.0}};
	TArray<FVector> Normals;
	Normals.Init(FVector::UpVector, Positions.Num());
	TArray<int32> Indices = {0, 1, 2, 3, 4, 5};
	const FBox2d Footprint(FVector2d(2.0, 2.0), FVector2d(5.0, 5.0));
	AOsdsRegionalTerrain::CutTileFootprint(Footprint, Positions, Normals, Indices);

	double Area = 0.0;
	bool bFoundDistantTriangle = false;
	bool bAllOutside = true;
	for (int32 Index = 0; Index < Indices.Num(); Index += 3)
	{
		const FVector& A = Positions[Indices[Index]];
		const FVector& B = Positions[Indices[Index + 1]];
		const FVector& C = Positions[Indices[Index + 2]];
		Area += 0.5 * FVector::CrossProduct(B - A, C - A).Z;
		const FVector Centroid = (A + B + C) / 3.0;
		bAllOutside &= !Footprint.IsInside(FVector2d(Centroid.X, Centroid.Y));
		bFoundDistantTriangle |= Indices[Index] == 3 && Indices[Index + 1] == 4 && Indices[Index + 2] == 5;
	}
	TestTrue(TEXT("only the 9 square centimetre footprint is removed"), FMath::IsNearlyEqual(Area, 65.0));
	TestTrue(TEXT("regional triangles do not remain inside the footprint"), bAllOutside);
	TestTrue(TEXT("distant triangles keep their original indices"), bFoundDistantTriangle);
	TestEqual(TEXT("every new vertex has a normal"), Positions.Num(), Normals.Num());
	for (const FVector& P : Positions) TestTrue(TEXT("clipped vertices stay on the original slope"), FMath::IsNearlyEqual(P.X, P.Z));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLandscapeStreamedFootprintTest, "OSDS.World.Landscape.StreamedFootprint", OsdsWorldTest::Flags)
bool FOsdsLandscapeStreamedFootprintTest::RunTest(const FString& Parameters)
{
	const TArray<FVector> BasePositions = {{0, 0, 0}, {40, 0, 0}, {40, 20, 0}, {0, 20, 0}};
	const TArray<int32> BaseIndices = {0, 1, 2, 0, 2, 3};
	const FIntPoint RegionCentre(100, 100);
	auto CheckFootprint = [&](const TArray<FIntPoint>& Tiles, double ExpectedArea)
	{
		TArray<FVector> Positions = BasePositions;
		TArray<FVector> Normals;
		Normals.Init(FVector::UpVector, Positions.Num());
		TArray<int32> Indices = BaseIndices;
		AOsdsRegionalTerrain::CutVisibleTileFootprints(Tiles, RegionCentre, 10.0, Positions, Normals, Indices);
		double Area = 0.0;
		for (int32 Index = 0; Index < Indices.Num(); Index += 3)
		{
			const FVector A = Positions[Indices[Index]], B = Positions[Indices[Index + 1]], C = Positions[Indices[Index + 2]];
			Area += 0.5 * FVector::CrossProduct(B - A, C - A).Z;
			const FVector Centroid = (A + B + C) / 3.0;
			const FIntPoint Tile = RegionCentre + FIntPoint(FMath::FloorToInt(Centroid.X / 10.0), FMath::FloorToInt(Centroid.Y / 10.0));
			TestFalse(TEXT("a visible driving tile is clear of regional terrain"), Tiles.Contains(Tile));
		}
		TestTrue(TEXT("regional terrain remains over the unloaded tiles"), FMath::IsNearlyEqual(Area, ExpectedArea));
	};
	CheckFootprint({{100, 100}}, 700.0);
	// The streaming route installs two tiles ahead while the gap is still loading.
	CheckFootprint({{100, 100}, {102, 100}, {102, 101}}, 500.0);
	// Build again from the regional input after the first tile is evicted.
	CheckFootprint({{102, 100}, {102, 101}}, 600.0);

	// The hole's whole rim hangs down: a wall of the rim's length times the depth, and none anywhere else.
	for (const TArray<FIntPoint>& Tiles : { TArray<FIntPoint>{{101, 100}}, TArray<FIntPoint>{{101, 100}, {102, 100}} })
	{
		TArray<FVector> Positions = BasePositions, Normals;
		Normals.Init(FVector::UpVector, Positions.Num());
		TArray<int32> Indices = BaseIndices;
		AOsdsRegionalTerrain::CutVisibleTileFootprints(Tiles, RegionCentre, 10.0, Positions, Normals, Indices);
		const int32 Before = Indices.Num();
		AOsdsRegionalTerrain::AddApertureSkirts(Tiles, RegionCentre, 10.0, 5.0, Positions, Normals, Indices);
		double Wall = 0.0;
		for (int32 I = Before; I < Indices.Num(); I += 3)
			Wall += 0.5 * FVector::CrossProduct(Positions[Indices[I + 1]] - Positions[Indices[I]], Positions[Indices[I + 2]] - Positions[Indices[I]]).Size();
		const double Rim = 10.0 * (Tiles.Num() + 2); // the side on the land's own edge has no triangle to hang from
		TestTrue(FString::Printf(TEXT("%d cut tiles: %.1f of wall, rim %.0f x 5"), Tiles.Num(), Wall, Rim), FMath::IsNearlyEqual(Wall, 5.0 * Rim, 0.01));
		TestEqual(TEXT("every wall corner has a normal"), Positions.Num(), Normals.Num());
	}
	return true;
}

// Two built tiles with one missing between them, on far land that lies 40 m too low (Monument Valley, Sedona and the
// Florida Keys, 2026-12-22: a pit, a hill and a green wall across the road). The land in the missing square must
// start at both tiles' edges, meet its neighbours, and be the far land's own again at the far sides.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLandscapeStandInTest, "OSDS.World.Landscape.MeetsBuiltTiles", OsdsWorldTest::Flags)
bool FOsdsLandscapeStandInTest::RunTest(const FString& Parameters)
{
	constexpr double Side = 40000.0; // cm
	constexpr double Half = 6.0 * Side;
	auto LandZ = [](double X, double Y) { return -4000.0 + 0.02 * X - 0.03 * Y; }; // cm
	auto TileZ = [](double X, double Y) { return 0.05 * X + 0.01 * Y; };
	TArray<FVector> Land;
	for (const FVector2d P : { FVector2d(-Half, -Half), FVector2d(Half, -Half), FVector2d(Half, Half), FVector2d(-Half, Half) }) Land.Add(FVector(P.X, P.Y, LandZ(P.X, P.Y)));
	const TArray<int32> LandIndices = { 0, 1, 2, 0, 2, 3 };
	const FIntPoint Centre(100, 100);
	const TArray<FIntPoint> Ready = { Centre + FIntPoint(-1, 0), Centre + FIntPoint(1, 0) };
	FOsdsTileBuild Builds[2];
	for (int32 B = 0; B < 2; ++B)
	{
		Builds[B].TerrainN = 4;
		for (int32 J = 0; J <= 4; ++J)
		for (int32 I = 0; I <= 4; ++I)
		{
			const FVector2d P = (FVector2d(Ready[B] - Centre) + FVector2d(I, J) / 4.0) * Side;
			Builds[B].TerrainHeights.Add(static_cast<float>(TileZ(P.X, P.Y) / 100.0));
		}
	}
	auto Find = [&](const FIntPoint& Tile) -> const FOsdsTileBuild* { return Tile == Ready[0] ? &Builds[0] : Tile == Ready[1] ? &Builds[1] : nullptr; };
	TArray<FIntPoint> Tiles;
	TArray<FVector> Positions, Normals;
	TArray<int32> Indices;
	auto All = [](const FIntPoint&) { return true; };
	AOsdsRegionalTerrain::AddStandIns(AOsdsRegionalTerrain::StandInSquares(Ready, All), Ready, Find, Centre, Side, Land, LandIndices, Tiles, Positions, Normals, Indices);
	TestEqual(TEXT("every missing square round the two tiles is filled"), Tiles.Num(), 13);
	TestTrue(TEXT("the one between them too"), Tiles.Contains(Centre));
	TestFalse(TEXT("a built tile is left alone"), Tiles.Contains(Ready[0]) || Tiles.Contains(Ready[1]));
	TestEqual(TEXT("every point has a normal"), Normals.Num(), Positions.Num());

	double ToTile = 0.0, ToLand = 0.0, Apart = 0.0, Steepest = 0.0;
	int32 AtTiles = 0, AtLand = 0;
	TMap<FIntPoint, double> Seen;
	for (const FVector& P : Positions)
	{
		auto On = [&](const FIntPoint& Tile)
		{
			const FVector2d Min = FVector2d(Tile - Centre) * Side;
			return P.X >= Min.X - 1.0 && P.X <= Min.X + Side + 1.0 && P.Y >= Min.Y - 1.0 && P.Y <= Min.Y + Side + 1.0;
		};
		if (On(Ready[0]) || On(Ready[1])) { ToTile = FMath::Max(ToTile, FMath::Abs(P.Z - TileZ(P.X, P.Y))); ++AtTiles; }
		// The outer rim of the 5 x 3 block: past it lies the far land as it is.
		if (FMath::Abs(P.Y - 2.0 * Side) < 1.0 || FMath::Abs(P.Y + Side) < 1.0 || FMath::Abs(P.X - 3.0 * Side) < 1.0 || FMath::Abs(P.X + 2.0 * Side) < 1.0)
		{
			ToLand = FMath::Max(ToLand, FMath::Abs(P.Z - LandZ(P.X, P.Y)));
			++AtLand;
		}
		const FIntPoint Key(FMath::RoundToInt32(P.X), FMath::RoundToInt32(P.Y));
		if (const double* Z = Seen.Find(Key)) Apart = FMath::Max(Apart, FMath::Abs(*Z - P.Z));
		Seen.Add(Key, P.Z);
	}
	TestTrue(FString::Printf(TEXT("%d points on the built tiles' edges, at most %.3f cm off"), AtTiles, ToTile), AtTiles > 80 && ToTile < 0.5);
	TestTrue(FString::Printf(TEXT("%d points on the outer rim, at most %.3f cm off the far land"), AtLand, ToLand), AtLand > 200 && ToLand < 0.5);
	TestTrue(FString::Printf(TEXT("two squares side by side meet: %.3f cm apart"), Apart), Apart < 0.5);
	double Area = 0.0;
	for (int32 I = 0; I < Indices.Num(); I += 3)
	{
		const FVector N = FVector::CrossProduct(Positions[Indices[I + 1]] - Positions[Indices[I]], Positions[Indices[I + 2]] - Positions[Indices[I]]);
		Area += 0.5 * N.Z; // the far land's own way round
		Steepest = FMath::Max(Steepest, FVector2d(N.X, N.Y).Size() / FMath::Max(FMath::Abs(N.Z), 1.0));
	}
	TestTrue(TEXT("the squares are covered once, facing as the far land does"), FMath::IsNearlyEqual(Area, 13.0 * Side * Side, 1.0e-3 * Side * Side));
	// 40 m spread over a tile's 400 m: no cliff (the wall of 4.3.0 was upright).
	TestTrue(FString::Printf(TEXT("the steepest face rises %.2f per unit"), Steepest), Steepest < 1.0);

	// Water over a low bed: the land meets the water, not the sea floor (the Keys).
	Builds[0].WaterCells = 2;
	Builds[0].WaterLevels.Init(30.f, 4);
	const TArray<FIntPoint> One = { Ready[0] };
	AOsdsRegionalTerrain::AddStandIns(AOsdsRegionalTerrain::StandInSquares(One, All), One, Find, Centre, Side, Land, LandIndices, Tiles, Positions, Normals, Indices);
	bool bAtWater = false;
	for (const FVector& P : Positions) bAtWater |= FMath::Abs(P.X) < 1.0 && FMath::Abs(P.Y - 0.5 * Side) < 1.0 && FMath::Abs(P.Z - 3000.0) < 0.5;
	TestTrue(TEXT("water beside the hole sets the height"), bAtWater);
	return true;
}

// Which missing squares are filled: those near the car's way, a hole and what is beside it; never the plain outer ring.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLandscapeStandInSquaresTest, "OSDS.World.Landscape.FillsOnlyHolesAndTheWay", OsdsWorldTest::Flags)
bool FOsdsLandscapeStandInSquaresTest::RunTest(const FString& Parameters)
{
	auto Block = [](int32 Wide)
	{
		TArray<FIntPoint> Out;
		for (int32 Y = 0; Y < Wide; ++Y) for (int32 X = 0; X < Wide; ++X) Out.Add(FIntPoint(X, Y));
		return Out;
	};
	auto Nowhere = [](const FIntPoint&) { return false; };
	TestEqual(TEXT("a whole 3 x 3 block: nothing"), AOsdsRegionalTerrain::StandInSquares(Block(3), Nowhere).Num(), 0);
	TestEqual(TEXT("a whole 5 x 5 block: nothing"), AOsdsRegionalTerrain::StandInSquares(Block(5), Nowhere).Num(), 0);

	TArray<FIntPoint> Holed = Block(5);
	Holed.Remove(FIntPoint(2, 2));
	const TArray<FIntPoint> Hole = AOsdsRegionalTerrain::StandInSquares(Holed, Nowhere);
	TestTrue(TEXT("a hole in the middle: that square alone"), Hole.Num() == 1 && Hole[0] == FIntPoint(2, 2));
	// Three by three missing: its middle touches no built tile and stays the far land's.
	for (int32 Y = 1; Y <= 3; ++Y) for (int32 X = 1; X <= 3; ++X) Holed.Remove(FIntPoint(X, Y));
	const TArray<FIntPoint> Wide = AOsdsRegionalTerrain::StandInSquares(Holed, Nowhere);
	TestTrue(TEXT("a wide hole: all round its rim"), Wide.Num() == 8 && !Wide.Contains(FIntPoint(2, 2)));
	const TArray<FIntPoint> Pair = { FIntPoint(-1, 0), FIntPoint(1, 0) };
	const TArray<FIntPoint> Between = AOsdsRegionalTerrain::StandInSquares(Pair, Nowhere);
	TestTrue(TEXT("a gap between two tiles, and the three squares on each side of it"), Between.Num() == 7 && Between.Contains(FIntPoint(0, 0)) && !Between.Contains(FIntPoint(2, 0)));

	// The way as the game knows it: standing in the middle of a whole block, then driving east out of it.
	FOsdsTileManager Manager;
	Manager.Reset();
	auto NearWay = [&Manager](const FIntPoint& Tile) { return Manager.IsNearRoute(Tile, AOsdsRegionalTerrain::StandInWayTiles); };
	Manager.SetFocus(FVector2d(1.5, 1.6), FVector2d(1.5, 1.6));
	TestEqual(TEXT("a car that stands: nothing"), AOsdsRegionalTerrain::StandInSquares(Block(3), NearWay).Num(), 0);
	Manager.SetFocus(FVector2d(1.5, 1.6), FVector2d(3.8, 1.6));
	const TArray<FIntPoint> Ahead = AOsdsRegionalTerrain::StandInSquares(Block(3), NearWay);
	TestTrue(FString::Printf(TEXT("driving east: the square ahead and the one close beside it (%d of 16)"), Ahead.Num()),
		Ahead.Num() == 2 && Ahead.Contains(FIntPoint(3, 1)) && Ahead.Contains(FIntPoint(3, 2)));
	return true;
}

// A road cut 8 m into flat ground, its edge at 30 degrees to the ground grid (the Bronx review: a
// saw-tooth of ridges on a steep bank beside an avenue, and along shores). The bank must rise at no more
// than 1:1, its crest must follow the road and not the grid's steps, and the height the game reads must
// lie on the triangles it draws.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBankAlongTest, "OSDS.World.Terrain.BankSmoothAlongRoad", OsdsWorldTest::Flags)
bool FOsdsBankAlongTest::RunTest(const FString& Parameters)
{
	// The Owner's frame at Laguna Seca's start box (2026-12-12): saw-tooth ridges along the bank beside the run-off.
	// The ground beside a road changes smoothly along the road: at a fixed distance from a rural edge, the
	// conditioned change (ground less natural ground) has no metre-scale teeth. Fixture: the map helper's
	// answer for tile 10602,25602 (OpenStreetMap ODbL roads, USGS 3DEP ground), trimmed to ground and roads.
	FOsdsTileData Data;
	FString Error;
	if (!TestTrue(TEXT("fixture loads"), OsdsTileData::LoadFile(FPaths::ProjectDir() / TEXT("lab/fixtures/laguna-start-tile.json"), Data, Error))) { AddError(Error); return false; }
	double Lon, Lat;
	OsdsGeo::TileToLonLat(FVector2d(Data.Id.X + 0.5, Data.Id.Y + 0.5), Lon, Lat);
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, OsdsGeo::TileSizeMetres(Lat));
	const int32 N = B->TerrainN;
	const double Cell = OsdsGeo::TileSizeMetres(Lat) / N;
	auto NaturalAt = [&](const FVector2d& P)
	{
		const double Gx = FMath::Clamp(P.X / Cell, 0.0, N - 1e-6), Gy = FMath::Clamp(P.Y / Cell, 0.0, N - 1e-6);
		const int32 I = static_cast<int32>(Gx), J = static_cast<int32>(Gy);
		const double U = Gx - I, V = Gy - J;
		const TArray<float>& H = B->NaturalHeights;
		return FMath::Lerp(FMath::Lerp((double)H[J * (N + 1) + I], (double)H[J * (N + 1) + I + 1], U), FMath::Lerp((double)H[(J + 1) * (N + 1) + I], (double)H[(J + 1) * (N + 1) + I + 1], U), V);
	};
	double Worst = 0.0;
	FString Where;
	int32 Samples = 0, Teeth = 0;
	TMap<FString, double> WorstByClass;
	for (int32 r = 0; r < B->Roads.Ribbons.Num(); ++r)
	{
		const FOsdsRibbon& R = B->Roads.Ribbons[r];
		if (R.St.Num() < 3) continue;
		for (int32 Side = 0; Side < 2; ++Side)
		for (double Off = 4.0; Off <= 26.0; Off += 2.0)
		{
			TArray<double> Change;
			TArray<FVector2d> At;
			for (int32 i = 0; i + 1 < R.St.Num(); ++i)
			{
				const FOsdsRibbonStation& A = R.St[i];
				const FOsdsRibbonStation& Bs = R.St[i + 1];
				const bool bRural = R.Sides[Side].Edge.IsValidIndex(i) && R.Sides[Side].Edge[i] == EOsdsRoadEdge::Rural && !R.Sides[Side].Cut[i] && !A.bBridge && !Bs.bBridge;
				double Outer, OuterH;
				B->Roads.OuterEdge(r, i, Side, Outer, OuterH);
				const int32 Steps = FMath::Max(1, FMath::CeilToInt((Bs.S - A.S) / 1.0));
				for (int32 k = 0; k < Steps; ++k)
				{
					const double T = static_cast<double>(k) / Steps;
					const FVector2d P = FMath::Lerp(A.C, Bs.C, T) + FMath::Lerp(A.R, Bs.R, T).GetSafeNormal() * ((Side ? 1.0 : -1.0) * (Outer + Off));
					const bool bIn = bRural && P.X > 4.0 && P.Y > 4.0 && P.X < N * Cell - 4.0 && P.Y < N * Cell - 4.0;
					// Only where this road is the nearest: elsewhere another road's shape is meant to win.
					bool bNearest = bIn;
					if (bIn)
					{
						TArray<TPair<int32, int32>> Segs;
						B->Roads.GatherSegments(P, Outer + Off + 2.0, Segs);
						for (const TPair<int32, int32>& Sg : Segs)
						{
							if (Sg.Key == r) continue;
							const FOsdsRoadHit H = B->Roads.Project(Sg.Key, Sg.Value, P);
							if (FMath::Abs(H.Along) < 0.01 && FMath::Abs(H.Lateral) < Outer + Off + 8.0) { bNearest = false; break; }
						}
					}
					Change.Add(bNearest ? B->TerrainHeightAt(P) - NaturalAt(P) : TNumericLimits<double>::Max());
					At.Add(P);
				}
			}
			for (int32 k = 2; k + 2 < Change.Num(); ++k)
			{
				const double C0 = Change[k - 2], C1 = Change[k], C2 = Change[k + 2];
				if (C0 == TNumericLimits<double>::Max() || C1 == TNumericLimits<double>::Max() || C2 == TNumericLimits<double>::Max()) continue;
				++Samples;
				const double Tooth = FMath::Abs(C0 - 2.0 * C1 + C2);
				Teeth += Tooth > 0.3 ? 1 : 0;
				double& ByClass = WorstByClass.FindOrAdd(FString::Printf(TEXT("%s/%.0f"), *R.Class, Off));
				ByClass = FMath::Max(ByClass, Tooth);
				if (Tooth > Worst) { Worst = Tooth; Where = FString::Printf(TEXT("%s %s side %d %.0f m past the edge at (%.1f, %.1f)"), *R.Class, *R.Name, Side, Off, At[k].X, At[k].Y); }
			}
		}
	}
	FString Classes;
	for (const TPair<FString, double>& C : WorstByClass) if (C.Value > 0.3) Classes += FString::Printf(TEXT(" %s:%.2f"), *C.Key, C.Value);
	AddInfo(FString::Printf(TEXT("BANKALONG %d samples, %d teeth over 0.3 m; worst along-road tooth %.2f m: %s; by class/offset:%s"), Samples, Teeth, Worst, *Where, *Classes));
	TestTrue(TEXT("rural banks sampled"), Samples > 1000);
	// The track's run-off banks (the Owner's frame): 1.13 m teeth 16 m out before the fix. Minor roads still show
	// up to about 1.4 m at bends and joins (reported above; an open item, docs/release/bugs.md).
	double Raceway = 0.0;
	for (const TPair<FString, double>& C : WorstByClass) if (C.Key.StartsWith(TEXT("raceway/"))) Raceway = FMath::Max(Raceway, C.Value);
	TestTrue(FString::Printf(TEXT("no tooth over 0.6 m along the track's run-off banks (worst %.2f m)"), Raceway), Raceway <= 0.6);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBankSlopeTest, "OSDS.World.Terrain.BankSlope", OsdsWorldTest::Flags)
bool FOsdsBankSlopeTest::RunTest(const FString& Parameters)
{
	constexpr int32 N = 60;
	constexpr double Cell = 2.2;
	const int32 Stride = N + 1;
	const FVector2d Dir(FMath::Cos(FMath::DegreesToRadians(30.0)), FMath::Sin(FMath::DegreesToRadians(30.0)));
	const FVector2d Nrm(-Dir.Y, Dir.X), Origin(0.5 * N * Cell, 0.5 * N * Cell);
	auto Lateral = [&](const FVector2d& P) { return FVector2d::DotProduct(P - Origin, Nrm); };
	TArray<float> Natural, Heights;
	Natural.Init(10.f, Stride * Stride);
	Heights = Natural;
	for (int32 j = 1; j < N; ++j)
	for (int32 i = 1; i < N; ++i)
	{
		// The carriageway and its edge ramp: ground lowered to 2 m within 6 m of the centre line.
		if (FMath::Abs(Lateral(FVector2d(i * Cell, j * Cell))) <= 6.0) Heights[j * Stride + i] = 2.f;
	}
	const int32 Changed = OsdsTileBuilder::LimitBankSlopes(Heights, Natural, N, Cell);
	TestTrue(TEXT("the bank was eased"), Changed > 0);
	double Steepest = 0.0;
	for (int32 j = 1; j < N - 1; ++j)
	for (int32 i = 1; i < N - 1; ++i)
	{
		const double H = Heights[j * Stride + i];
		Steepest = FMath::Max(Steepest, FMath::Abs(Heights[j * Stride + i + 1] - H) / Cell);
		Steepest = FMath::Max(Steepest, FMath::Abs(Heights[(j + 1) * Stride + i] - H) / Cell);
	}
	TestTrue(FString::Printf(TEXT("no bank steeper than 1:1 between grid neighbours (steepest %.2f)"), Steepest), Steepest <= 1.0 + 1e-3);

	// A second road 9 to 15 m out, on the natural ground 8 m above the first: its ground stays under it.
	{
		TArray<float> Two = Natural;
		TBitArray<> Held(false, Stride * Stride);
		for (int32 j = 1; j < N; ++j)
		for (int32 i = 1; i < N; ++i)
		{
			const int32 K = j * Stride + i;
			const double L = Lateral(FVector2d(i * Cell, j * Cell));
			if (FMath::Abs(L) <= 6.0) { Two[K] = 2.f; Held[K] = true; }
			else if (L >= 9.0 && L <= 15.0) Held[K] = true;
		}
		const TArray<float> Before = Two;
		TestTrue(TEXT("the free bank is still eased"), OsdsTileBuilder::LimitBankSlopes(Two, Natural, N, Cell, &Held) > 0);
		int32 Moved = 0, Past = 0;
		for (int32 j = 1; j < N; ++j)
		for (int32 i = 1; i < N; ++i)
		{
			const int32 K = j * Stride + i;
			Moved += Held[K] && Two[K] != Before[K] ? 1 : 0;
			const double L = Lateral(FVector2d(i * Cell, j * Cell));
			Past += L > 15.0 && Two[K] != Before[K] ? 1 : 0;
		}
		TestEqual(TEXT("no ground under a road moved"), Moved, 0);
		TestEqual(TEXT("no bank behind the upper road"), Past, 0);
	}

	// The drawn ground along lines parallel to the road, 3 to 9 m past its edge: a saw-tooth shows as heights
	// that rise and fall along the line.
	FOsdsTileBuild Build;
	Build.TerrainN = N;
	Build.TileSizeM = N * Cell;
	Build.TerrainHeights = Heights;
	double WorstRipple = 0.0;
	for (const double Off : { 9.0, 12.0, 15.0 })
	{
		double Lo = TNumericLimits<double>::Max(), Hi = TNumericLimits<double>::Lowest();
		for (double S = -25.0; S <= 25.0; S += 0.25)
		{
			const double H = Build.TerrainHeightAt(Origin + Dir * S + Nrm * Off);
			Lo = FMath::Min(Lo, H); Hi = FMath::Max(Hi, H);
		}
		WorstRipple = FMath::Max(WorstRipple, Hi - Lo);
	}
	// A 1:1 bank sampled on a 2.2 m grid can still vary by up to about a cell's rise across a step (estimate).
	TestTrue(FString::Printf(TEXT("the bank's height along the road varies little (worst %.2f m)"), WorstRipple), WorstRipple <= 2.3);

	// The height the game reads follows the split the mesh draws.
	TestTrue(TEXT("ridge along 00-11 splits on that diagonal"), OsdsTileBuilder::SplitsOnMainDiagonal(0.0, 5.0, 0.0, 0.0));
	TestFalse(TEXT("flat ground keeps the old split"), OsdsTileBuilder::SplitsOnMainDiagonal(1.0, 1.0, 1.0, 1.0));
	FOsdsTileBuild One;
	One.TerrainN = 1; One.TileSizeM = Cell;
	One.TerrainHeights = { 0.f, 5.f, 0.f, 0.f }; // 00, 10, 01, 11
	TestEqual(TEXT("cell centre on the 00-11 diagonal"), One.TerrainHeightAt(FVector2d(0.5 * Cell, 0.5 * Cell)), 0.0, 1e-6);
	TestEqual(TEXT("the raised corner's triangle"), One.TerrainHeightAt(FVector2d(0.75 * Cell, 0.25 * Cell)), 2.5, 1e-6);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTileMathTest, "OSDS.World.TileMath", OsdsWorldTest::Flags)
bool FOsdsTileMathTest::RunTest(const FString& Parameters)
{
	struct FPlace { const TCHAR* Name; double Lat; double Lon; };
	const FPlace Places[] = {
		{ TEXT("Ocean Drive, Miami Beach"), 25.78000, -80.13025 },
		{ TEXT("Key West"), 24.5551, -81.7800 },
		{ TEXT("Anchorage"), 61.2181, -149.9003 },
		{ TEXT("Honolulu"), 21.3069, -157.8583 },
		{ TEXT("Bethel, Maine"), 44.4040, -70.7909 },
		{ TEXT("Death Valley"), 36.4614, -116.8656 },
	};
	for (const FPlace& P : Places)
	{
		const FVector2d Tile = OsdsGeo::LonLatToTile(P.Lon, P.Lat);
		double Lon = 0.0, Lat = 0.0;
		OsdsGeo::TileToLonLat(Tile, Lon, Lat);
		TestTrue(FString::Printf(TEXT("%s: lon/lat round trip (%.3g, %.3g deg)"), P.Name, Lon - P.Lon, Lat - P.Lat), FMath::Abs(Lon - P.Lon) < 1e-9 && FMath::Abs(Lat - P.Lat) < 1e-9);

		FOsdsWorldFrame Frame = FOsdsWorldFrame::ForPlace(P.Lon, P.Lat);
		const FVector World = Frame.LonLatToWorldCm(P.Lon, P.Lat, 12.5);
		TestTrue(FString::Printf(TEXT("%s: the start lies in the origin tile"), P.Name), Frame.TileAtWorldCm(World) == Frame.OriginTile);
		double Lon2 = 0.0, Lat2 = 0.0;
		Frame.WorldCmToLonLat(World, Lon2, Lat2);
		const double ErrorM = FMath::Sqrt(FMath::Square((Lon2 - P.Lon) * 111320.0 * FMath::Cos(FMath::DegreesToRadians(P.Lat))) + FMath::Square((Lat2 - P.Lat) * 110540.0));
		TestTrue(FString::Printf(TEXT("%s: world round trip within 1 mm (%.2e m)"), P.Name, ErrorM), ErrorM < 1e-3);
		TestTrue(TEXT("height carried in cm"), FMath::IsNearlyEqual(World.Z, 1250.0));

		// Floating origin: moving the origin by whole tiles keeps every place where it was.
		const FVector2d Before = Frame.WorldCmToTileCoord(FVector2d(World.X, World.Y));
		const FVector Offset = Frame.RebaseTo(Frame.OriginTile + FIntPoint(3, -2));
		const FVector Moved = World + Offset;
		const FVector2d After = Frame.WorldCmToTileCoord(FVector2d(Moved.X, Moved.Y));
		TestTrue(FString::Printf(TEXT("%s: rebasing keeps the tile coordinate (%.2e tiles)"), P.Name, FVector2d::Distance(Before, After)), FVector2d::Distance(Before, After) < 1e-9);
		TestTrue(TEXT("rebase offset is whole tiles"), FMath::IsNearlyEqual(Offset.X, -3.0 * Frame.TileSizeCm(), 1e-6) && FMath::IsNearlyEqual(Offset.Y, 2.0 * Frame.TileSizeCm(), 1e-6));
	}

	// The tile size Drive.gd uses for Miami Beach: 40075016.686 / 65536 * cos(25.78 deg).
	const double Side = MiamiTileSizeM();
	const double Expected = 40075016.686 / 65536.0 * FMath::Cos(FMath::DegreesToRadians(25.78));
	TestTrue(FString::Printf(TEXT("Miami Beach tile is %.3f m as in Drive.gd (%.3f)"), Expected, Side), FMath::Abs(Side - Expected) < 1e-3);
	const FOsdsWorldFrame Miami = FOsdsWorldFrame::ForPlace(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat);
	TestTrue(FString::Printf(TEXT("the bundled start is tile %s"), *OsdsTileName(Miami.OriginTile)), Miami.OriginTile == FIntPoint(18180, 27908));
	TestTrue(TEXT("aerial z14 of a z16 tile"), OsdsGeo::AerialTileOf(FIntPoint(18179, 27907)) == FIntPoint(4544, 6976));
	TestTrue(TEXT("negative floors"), OsdsGeo::AerialTileOf(FIntPoint(-1, -5)) == FIntPoint(-1, -2));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTileParseTest, "OSDS.World.TileParse", OsdsWorldTest::Flags)
bool FOsdsTileParseTest::RunTest(const FString& Parameters)
{
	FOsdsTileData Data;
	FString Error;
	TestTrue(TEXT("bundled Ocean Drive tile parses"), OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(FIntPoint(18180, 27907)), Data, Error));
	TestTrue(TEXT("grid and heights"), Data.IsValid() && Data.Grid == 64);
	TestTrue(TEXT("roads read"), Data.Roads.Num() > 10);
	bool bOcean = false;
	for (const FOsdsRoadRow& R : Data.Roads) bOcean |= R.Name == TEXT("Ocean Drive");
	TestTrue(TEXT("Ocean Drive is on the start tile"), bOcean);
	TestTrue(TEXT("aerial key"), Data.AerialKey == TEXT("a-4545-6976.jpg"));
	TestFalse(TEXT("bundled aerial is found"), OsdsTileData::BundledAerialPath(Data.AerialKey).IsEmpty());

	FOsdsTileData Bad;
	TestFalse(TEXT("not JSON is rejected"), OsdsTileData::Parse(TEXT("{oops"), Bad, Error));
	TestFalse(TEXT("missing heights are rejected"), OsdsTileData::Parse(TEXT("{\"id\":[1,2],\"grid\":2,\"h\":[0,0],\"roads\":[]}"), Bad, Error));
	TestTrue(TEXT("the error names the field"), Error.Contains(TEXT("tile.h")));
	TestFalse(TEXT("a bad road row is rejected"), OsdsTileData::Parse(TEXT("{\"id\":[1,2],\"grid\":1,\"h\":[0,0,0,0],\"roads\":[[\"minor\",0,\"x\",\"no\",8]]}"), Bad, Error));
	TestTrue(TEXT("a minimal tile parses"), OsdsTileData::Parse(TEXT("{\"id\":[1,2],\"grid\":1,\"h\":[0,1,2,3],\"roads\":[]}"), Bad, Error));
	TestTrue(TEXT("bilinear heights"), FMath::IsNearlyEqual(Bad.HeightAtUnit(FVector2d(0.5, 0.5)), 1.5, 1e-6));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsOfflineStartTest, "OSDS.World.OfflineStart", OsdsWorldTest::Flags)
bool FOsdsOfflineStartTest::RunTest(const FString& Parameters)
{
	// The ring around the bundled start is in the repository: the first drive needs no network.
	const FOsdsWorldFrame Frame = FOsdsWorldFrame::ForPlace(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat);
	for (int32 dy = -1; dy <= 1; ++dy)
	for (int32 dx = -1; dx <= 1; ++dx)
	{
		const FIntPoint Tile = Frame.OriginTile + FIntPoint(dx, dy);
		TestTrue(FString::Printf(TEXT("tile %s is bundled"), *OsdsTileName(Tile)), OsdsTileData::HasBundledTile(Tile));
	}

	// Stream it for real in a game world with the helper switched off.
	FTestWorld TestWorld;
	AOsdsWorldStreamer* Streamer = TestWorld.World->SpawnActor<AOsdsWorldStreamer>();
	Streamer->bUseHelper = false;
	Streamer->StartAt(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat, TEXT("test"));
	const FVector Start = Streamer->GetFrame().LonLatToWorldCm(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat);
	const double T0 = FPlatformTime::Seconds();
	int32 MaxTiles = 0, DrawnWithoutCollision = 0;
	while (!Streamer->AreTilesReadyAround(Start, 1) && FPlatformTime::Seconds() - T0 < 120.0)
	{
		Pump(Streamer);
		MaxTiles = FMath::Max(MaxTiles, Streamer->NumTiles());
		DrawnWithoutCollision += Streamer->NumTiles() >= 9 && !Streamer->AreTilesReadyAround(Start, 1) ? 1 : 0;
	}
	AddInfo(FString::Printf(TEXT("frames with all 9 tiles installed but collision still cooking: %d"), DrawnWithoutCollision));
	const double Seconds = FPlatformTime::Seconds() - T0;
	TestTrue(FString::Printf(TEXT("3 x 3 tiles streamed offline (%d in %.1f s)"), Streamer->NumTiles(), Seconds), Streamer->AreTilesReadyAround(Start, 1));
	TestTrue(TEXT("never more resident tiles than the bound"), MaxTiles <= 16);
	// The last tile's collision lands after its streaming step here (Pump) unless its install takes longer than the cook, so its slab is still there: ready must
	// wait for the slab to go, or a car placed now stands on it (36.9 cm over Ocean Drive, seen
	// once: the slab at the mean edge height of the tiles east and west, 202.5 cm by the bundled heights, the hit at 203.1 cm).
	for (int32 dy = -1; dy <= 1; ++dy)
	for (int32 dx = -1; dx <= 1; ++dx)
	{
		const FIntPoint Tile = Streamer->GetFrame().TileAtWorldCm(Start) + FIntPoint(dx, dy);
		TestFalse(FString::Printf(TEXT("no fallback slab under tile %s when the ring reports ready"), *OsdsTileName(Tile)), Streamer->HasFallbackGround(Tile));
	}

	FVector Pose;
	FRotator Rotation;
	TestTrue(TEXT("Ocean Drive found near the start"), Streamer->FindRoadPose(TEXT("Ocean Drive"), Start, 900.0, Pose, Rotation));
	double Z = 0.0;
	TestTrue(TEXT("surface height under the pose"), Streamer->SurfaceHeightAt(Pose, Z) && FMath::Abs(Z - Pose.Z) < 2.0);
	// "Ready" means a car placed now lands on something: the physics scene has the road.
	{
		FHitResult Hit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(OsdsOfflineStart), true);
		const bool bHit = TestWorld.World->LineTraceSingleByChannel(Hit, Pose + FVector(0, 0, 300), Pose - FVector(0, 0, 300), ECC_WorldStatic, Params);
		const FIntPoint PoseTile = Streamer->GetFrame().TileAtWorldCm(Pose);
		const FString What = bHit ? FString::Printf(TEXT("%.1f cm off, on %s of %s"), Hit.ImpactPoint.Z - Pose.Z, *GetNameSafe(Hit.GetComponent()), *GetNameSafe(Hit.GetActor())) : FString(TEXT("nothing hit"));
		TestTrue(FString::Printf(TEXT("the road pose has collision when the ring reports ready (%s; tile %s, fallback slab %s)"), *What, *OsdsTileName(PoseTile),
			Streamer->HasFallbackGround(PoseTile) ? TEXT("still there") : TEXT("gone")), bHit && FMath::Abs(Hit.ImpactPoint.Z - Pose.Z) < 2.0);
	}
	AddInfo(FString::Printf(TEXT("Ocean Drive pose %s yaw %.1f, %d tiles"), *Pose.ToString(), Rotation.Yaw, Streamer->NumTiles()));
	Streamer->Destroy();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBrokenEdgeSeamTest, "OSDS.World.BrokenEdges", OsdsWorldTest::Flags)
bool FOsdsBrokenEdgeSeamTest::RunTest(const FString& Parameters)
{
	// Broken edges (#129) are shading: the shader draws them from world metres and each road-mesh vertex's
	// edge data, so both Tiles of a Seam must carry the same data there, and a rebuild the same again.
	const double Side = OsdsWorldTest::MiamiTileSizeM();
	auto BuildPart = [Side](int32 TileX, double FromX, double ToX)
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(TileX, 100);
		Data.Grid = 4;
		Data.Heights.Init(1.f, 25);
		FOsdsRoadRow Row;
		Row.Class = TEXT("minor");
		Row.WidthM = 8.0;
		Row.Points = { FVector2d(FromX, 0.5), FVector2d(ToX, 0.5) };
		Data.Roads.Add(Row);
		return OsdsTileBuilder::Build(Data, Side);
	};
	const TSharedRef<FOsdsTileBuild> West = BuildPart(100, 0.4, 1.0);
	const TSharedRef<FOsdsTileBuild> Again = BuildPart(100, 0.4, 1.0);
	const TSharedRef<FOsdsTileBuild> East = BuildPart(101, 0.0, 0.6);
	const FOsdsMeshData& A = West->Layer(EOsdsTileLayer::Asphalt);
	const FOsdsMeshData& A2 = Again->Layer(EOsdsTileLayer::Asphalt);
	const FOsdsMeshData& B = East->Layer(EOsdsTileLayer::Asphalt);
	AddInfo(FString::Printf(TEXT("asphalt vertices/uv0/uv1: west %d/%d/%d, east %d/%d/%d"), A.Positions.Num(), A.UV0.Num(), A.UV1.Num(), B.Positions.Num(), B.UV0.Num(), B.UV1.Num()));
	if (!TestTrue(TEXT("every asphalt vertex has edge data"), A.Positions.Num() > 0 && A.UV0.Num() == A.Positions.Num() && A.UV1.Num() == A.Positions.Num()
		&& B.UV0.Num() == B.Positions.Num() && B.UV1.Num() == B.Positions.Num())) return false;
	TestTrue(TEXT("a rebuild gives the same edge data"), A.UV0 == A2.UV0 && A.UV1 == A2.UV1);
	// The skirt under an outer edge (down 0.3 m, out 3 cm) is never broken: it hides the gap under the road.
	// A skirt bottom is a vertex with another one 25 to 35 cm above it and within 5 cm across.
	auto IsAbove = [](const FVector& Top, const FVector& Bottom) { return FVector::Dist2D(Top, Bottom) < 5.0 && Top.Z - Bottom.Z > 25.0 && Top.Z - Bottom.Z < 35.0; };
	TArray<bool> SkirtBottom, SkirtTop;
	SkirtBottom.Init(false, A.Positions.Num());
	SkirtTop.Init(false, A.Positions.Num());
	int32 Skirt = 0, SkirtBroken = 0;
	for (int32 i = 0; i < A.Positions.Num(); ++i)
	{
		for (int32 j = 0; j < A.Positions.Num(); ++j)
		{
			if (!IsAbove(A.Positions[j], A.Positions[i])) continue;
			SkirtBottom[i] = true;
			SkirtTop[j] = true;
		}
		if (!SkirtBottom[i]) continue;
		++Skirt;
		SkirtBroken += A.UV1[i].X > 0.0 ? 1 : 0;
	}
	TestTrue(FString::Printf(TEXT("the road has a skirt (%d vertices)"), Skirt), Skirt > 0);
	TestEqual(TEXT("and none of it is broken away"), SkirtBroken, 0);

	const double Amp = OsdsRoadSection::EdgeBreakM(TEXT("minor"));
	int32 AtSeam = 0, Matched = 0, Broken = 0;
	for (int32 i = 0; i < A.Positions.Num(); ++i)
	{
		const FVector& P = A.Positions[i];
		if (FMath::Abs(P.X - Side * 100.0) > 1.0 || A.UV0[i].X < -10.0 || SkirtBottom[i]) continue;
		++AtSeam;
		Broken += SkirtTop[i] || FMath::IsNearlyEqual(A.UV1[i].X, Amp, 1e-4) ? 1 : 0; // the skirt's own top is whole
		for (int32 j = 0; j < B.Positions.Num(); ++j)
		{
			const FVector Q = B.Positions[j] + FVector(Side * 100.0, 0.0, 0.0);
			if (FVector::Dist(P, Q) < 2.0 && A.UV0[i].Equals(B.UV0[j], 0.01) && A.UV1[i].Equals(B.UV1[j], 0.001)) { ++Matched; break; }
		}
	}
	TestTrue(FString::Printf(TEXT("the road meets the Seam (%d vertices)"), AtSeam), AtSeam >= 5);
	TestEqual(TEXT("both Tiles carry the same edge data at the Seam"), Matched, AtSeam);
	TestEqual(TEXT("and the edge is broken there"), Broken, AtSeam);
	// The noise reads LocalPosition + Anchor, which agrees across the Seam modulo the texture period.
	const double Period = 1664.0;
	const double Gap = OsdsTileBuilder::TextureAnchorM(FIntPoint(100, 100), Side, Period).X + Side
		- OsdsTileBuilder::TextureAnchorM(FIntPoint(101, 100), Side, Period).X;
	TestTrue(TEXT("one noise field on both sides"), FMath::Abs(Gap - Period * FMath::RoundToDouble(Gap / Period)) < 0.001);
	TestTrue(TEXT("a freeway holds a truer edge than a street"), OsdsRoadSection::EdgeBreakM(TEXT("motorway")) < Amp);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsAcrossRoadTest, "OSDS.World.AcrossRoad", OsdsWorldTest::Flags)
bool FOsdsAcrossRoadTest::RunTest(const FString& Parameters)
{
	// The across-road coordinate (#159): every carriageway vertex of a Ribbon carries UV2 = (0..1 from one
	// edge to the other, half width in metres) so a shader can place wheel paths and edge wear exactly.
	const double Side = OsdsWorldTest::MiamiTileSizeM();
	struct FCase { const TCHAR* Class; double WidthM; };
	for (const FCase& Case : { FCase{ TEXT("minor"), 8.0 }, FCase{ TEXT("motorway"), 14.0 } })
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(100, 100);
		Data.Grid = 4;
		Data.Heights.Init(1.f, 25);
		FOsdsRoadRow Row;
		Row.Class = Case.Class;
		Row.WidthM = Case.WidthM;
		Row.Points = { FVector2d(0.2, 0.5), FVector2d(0.8, 0.5) };
		Data.Roads.Add(Row);
		const TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, Side);
		const FOsdsMeshData& A = Build->Layer(EOsdsTileLayer::Asphalt);
		if (!TestTrue(TEXT("the asphalt has the across-road channel for every vertex"), A.Positions.Num() > 0 && A.UV2.Num() == A.Positions.Num())) return false;
		const double CentreY = Side * 0.5 * 100.0;
		double Lo = 1e9, Hi = -1e9, Worst = 0.0;
		double SideAtZero = 0.0, SideAtOne = 0.0, HalfW = 0.0;
		int32 Carriageway = 0, Unset = 0;
		for (int32 i = 0; i < A.Positions.Num(); ++i)
		{
			// UV0.x (#129) is how far a carriageway vertex lies inside its nearer edge: every one of
			// those, not only the ones that carry the attribute, must carry it.
			if (A.UV0[i].X < -0.01 && A.UV0[i].X > -10.0 && A.UV2[i].Y <= 0.0) ++Unset;
			if (A.UV2[i].Y <= 0.0) continue; // not a carriageway vertex (skirts, shoulders, kerbs)
			++Carriageway;
			const double Across = A.UV2[i].X;
			Lo = FMath::Min(Lo, Across);
			Hi = FMath::Max(Hi, Across);
			// Metres from the centreline by position and by the attribute agree.
			const double ByPosition = (A.Positions[i].Y - CentreY) * 0.01;
			const double ByAttribute = FMath::Abs(Across * 2.0 - 1.0) * A.UV2[i].Y;
			Worst = FMath::Max(Worst, FMath::Abs(FMath::Abs(ByPosition) - ByAttribute));
			HalfW = FMath::Max(HalfW, static_cast<double>(A.UV2[i].Y));
			if (Across < 0.01) SideAtZero = FMath::Sign(ByPosition);
			if (Across > 0.99) SideAtOne = FMath::Sign(ByPosition);
		}
		AddInfo(FString::Printf(TEXT("%s: %d carriageway vertices, across %.3f..%.3f, worst disagreement %.3f m"), Case.Class, Carriageway, Lo, Hi, Worst));
		TestTrue(TEXT("the road has carriageway vertices"), Carriageway >= 10);
		TestEqual(TEXT("no carriageway vertex lacks the coordinate"), Unset, 0);
		TestTrue(TEXT("the coordinate starts at 0"), FMath::IsNearlyEqual(Lo, 0.0, 1e-4));
		TestTrue(TEXT("and ends at 1"), FMath::IsNearlyEqual(Hi, 1.0, 1e-4));
		TestTrue(TEXT("0 and 1 are on opposite edges"), SideAtZero * SideAtOne < 0.0);
		TestTrue(FString::Printf(TEXT("the half width (%.2f m) is the road's own"), HalfW), FMath::Abs(HalfW - Case.WidthM * 0.5) < 0.5);
		TestTrue(FString::Printf(TEXT("across-road metres match positions (%.3f m)"), Worst), Worst < 0.05);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPalmsClearBuildingsTest, "OSDS.World.Trees.PalmsClearBuildings", OsdsWorldTest::Flags)
bool FOsdsPalmsClearBuildingsTest::RunTest(const FString& Parameters)
{
	constexpr double SideM = 100.0;
	FOsdsTileData Data;
	Data.Id = FIntPoint(18180, 27907);
	FOsdsTileBuild Build;
	Build.TileSizeM = SideM;
	const OsdsTileDetail::FContext Context = { Data, Build, SideM, 25.78, -80.13,
		[](const FVector2d&) { return true; }, [](const FVector2d&) { return false; }, [](const FVector2d&) { return false; } };
	OsdsTileDetail::BuildPalms(Context);
	if (!TestTrue(TEXT("the lawn has multiple palms"), Build.PalmInstances.Num() > 1)) return false;
	const FVector Original = Build.PalmInstances[0].LocationCm;
	const int32 LawnPalms = Build.PalmInstances.Num();
	const FVector2d SiteM(Original.X * 0.01, Original.Y * 0.01);
	FOsdsBuildingRow& Building = Data.Buildings.AddDefaulted_GetRef();
	Building.HeightM = 20.0;
	for (const FVector2d Offset : { FVector2d(0.5, -2.0), FVector2d(6.0, -2.0), FVector2d(6.0, 2.0), FVector2d(0.5, 2.0) })
	{
		Building.Ring.Add((SiteM + Offset) / SideM);
	}
	Build.PalmInstances.Reset();
	Build.Palms = 0;
	OsdsTileDetail::BuildBuildings(Context);
	OsdsTileDetail::BuildPalms(Context);
	TestEqual(TEXT("the wall is built beside the original trunk"), Build.Buildings, 1);
	TestFalse(TEXT("a trunk just outside a wall cannot put its crown through it"),
		Build.PalmInstances.ContainsByPredicate([&](const FOsdsPalmInstance& Palm) { return Palm.LocationCm.Equals(Original); }));
	TestTrue(TEXT("palms with clear space remain"), Build.PalmInstances.Num() > 0 && Build.PalmInstances.Num() < LawnPalms);
	return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMappedRoofMeshTest, "OSDS.World.Buildings.MappedRoofMesh", OsdsWorldTest::Flags)
bool FOsdsMappedRoofMeshTest::RunTest(const FString& Parameters)
{
	constexpr double SideM = 100.0;
	const FLinearColor Mapped(FColor::FromHex(TEXT("40a0e0")));
	for (const TCHAR* Shape : { TEXT("gabled"), TEXT("flat") })
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(18100, 27907);
		FOsdsBuildingRow& Row = Data.Buildings.AddDefaulted_GetRef();
		Row.Ring = { FVector2d(0.2, 0.2), FVector2d(0.4, 0.2), FVector2d(0.4, 0.3), FVector2d(0.2, 0.3) };
		Row.Centre = FVector2d(0.3, 0.25);
		Row.HeightM = 6.0;
		Row.Use = TEXT("single_family");
		Row.RoofShape = Shape;
		Row.RoofColour = TEXT("#40a0e0");
		FOsdsTileBuild Build;
		Build.TileSizeM = SideM;
		const OsdsTileDetail::FContext Context = { Data, Build, SideM, 40.0, -90.0,
		[](const FVector2d&) { return true; }, [](const FVector2d&) { return false; }, [](const FVector2d&) { return false; } };
		OsdsTileDetail::BuildBuildings(Context);
		const FOsdsMeshData& Mesh = Build.Layer(EOsdsTileLayer::Building);
		if (!TestTrue(TEXT("building buffers align"), Mesh.UV1.Num() == Mesh.Positions.Num() && Mesh.Colors.Num() == Mesh.Positions.Num() && Mesh.Normals.Num() == Mesh.Positions.Num())) continue;
		int32 RoofVertices = 0;
		bool bMapped = true;
		bool bSloped = false;
		for (int32 I = 0; I < Mesh.Positions.Num(); ++I)
		{
			if (Mesh.UV1[I].X != OsdsSurfaceKind::Roof) continue;
			++RoofVertices;
			bMapped &= Mesh.Colors[I].Equals(Mapped, 1.e-4f);
			bSloped |= FMath::Abs(Mesh.Normals[I].Z) < 0.99;

		}
		TestTrue(FString::Printf(TEXT("%s roof has vertices"), Shape), RoofVertices > 0);
		TestTrue(FString::Printf(TEXT("%s roof uses mapped colour"), Shape), bMapped);
		TestEqual(FString::Printf(TEXT("%s roof shape"), Shape), bSloped, FCString::Strcmp(Shape, TEXT("gabled")) == 0);

	}
	return true;

}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTreeBuildingFootprintTest, "OSDS.World.Trees.BuildingFootprint", OsdsWorldTest::Flags)
bool FOsdsTreeBuildingFootprintTest::RunTest(const FString& Parameters)
{
	FOsdsTileBuild Build;
	// A building centred on the neighbouring tile can extend into negative tile coordinates.
	Build.AddBuildingFootprint({ { -5, 18 }, { 15, 18 }, { 15, 23 }, { 0, 23 }, { 0, 38 }, { -5, 38 } }, 4.0, 14.0);
	TestTrue(TEXT("tree trunk inside the wall across a tile boundary"), Build.IntersectsBuilding({ -3, 26 }, 0.2, 0, 10));
	TestTrue(TEXT("a crown outside the wall crosses its face"), Build.IntersectsBuilding({ 6, 24 }, 1.1, 0, 9));
	TestFalse(TEXT("a plant fits beneath an elevated building"), Build.IntersectsBuilding({ -3, 26 }, 1.0, 0, 3.5));
	TestFalse(TEXT("a building's empty courtyard is available"), Build.IntersectsBuilding({ 7, 32 }, 2.0, 0, 10));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPavedJoinsTest, "OSDS.World.PavedJoins", OsdsWorldTest::Flags)
bool FOsdsPavedJoinsTest::RunTest(const FString& Parameters)
{
	// The numbers where two paved pieces meet have one source, paved_joins in transitions.json: the road and track code reads them there.
	FString Text, Error;
	const FString Path = FPaths::Combine(FPaths::ProjectDir(), TEXT("data"), TEXT("knowledge"), TEXT("transitions.json"));
	if (!TestTrue(TEXT("transitions.json reads"), FFileHelper::LoadFileToString(Text, *Path))) return false;
	FOsdsPavedJoins File;
	const bool bRead = OsdsTransitions::ParsePavedJoins(Text, File, Error);
	if (!TestTrue(FString::Printf(TEXT("every paved-join number is in the file (%s)"), *Error), bRead)) return false;
	auto Same = [this](const TCHAR* What, const FOsdsPavedJoins& A, const FOsdsPavedJoins& B)
	{
		TestTrue(What, A.MaxStepM == B.MaxStepM && A.MaxApronStepM == B.MaxApronStepM && A.MaxRolloverPct == B.MaxRolloverPct && A.MaxCreaseDeg == B.MaxCreaseDeg
			&& A.YieldUnderM == B.YieldUnderM && A.ApronRoundM == B.ApronRoundM && A.ApronHoldM == B.ApronHoldM && A.VenueClearM == B.VenueClearM);
	};
	Same(TEXT("the game uses the file's numbers"), OsdsTransitions::PavedJoins(), File);
	Same(TEXT("the built-in numbers, for a file that cannot be read, are the same"), FOsdsPavedJoins(), File);
	FOsdsPavedJoins Other;
	TestTrue(TEXT("another number in the file is read"), OsdsTransitions::ParsePavedJoins(Text.Replace(TEXT("\"apron_round_m\": {"), TEXT("\"apron_round_m\": {\"value\": 7.5}, \"was\": {")), Other, Error) && Other.ApronRoundM == 7.5);
	TestFalse(TEXT("a missing number is an error"), OsdsTransitions::ParsePavedJoins(Text.Replace(TEXT("\"venue_clear_m\""), TEXT("\"gone\"")), Other, Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTransitionsTest, "OSDS.World.Transitions", OsdsWorldTest::Flags)
bool FOsdsTransitionsTest::RunTest(const FString& Parameters)
{
	// Transitions (ADR 0008): the table reads, no row has a zero width (the realism lint), the rows the geometry
	// still hard-codes agree with the table, and the tile build writes a blend distance that is a true distance.
	FString Text, Error;
	const FString Path = FPaths::Combine(FPaths::ProjectDir(), TEXT("data"), TEXT("knowledge"), TEXT("transitions.json"));
	if (!TestTrue(TEXT("transitions.json reads"), FFileHelper::LoadFileToString(Text, *Path))) return false;
	TArray<FOsdsTransition> Rows;
	if (!TestTrue(FString::Printf(TEXT("transitions.json parses (%s)"), *Error), OsdsTransitions::Parse(Text, Rows, Error))) return false;
	TestEqual(TEXT("one row per setting"), Rows.Num(), static_cast<int32>(EOsdsTransition::Count));
	for (const FOsdsTransition& Row : Rows)
	{
		TestFalse(FString::Printf(TEXT("%s has no zero width"), *Row.Id.ToString()), Row.HasZeroWidth());
		double Total = 0.0;
		for (const FOsdsTransitionSpill& Spill : Row.Spill) Total += Spill.Weight;
		TestTrue(FString::Printf(TEXT("%s spill weights sum to 1"), *Row.Id.ToString()), FMath::IsNearlyEqual(Total, 1.0, 1e-6));
	}
	{
		FOsdsTransition Zero = Rows[0];
		Zero.BlendWidthM = 0.0;
		TestTrue(TEXT("the lint catches a zero-width Transition"), Zero.HasZeroWidth());
	}
	using namespace OsdsRoadSection;
	const FOsdsTransition* Kerb = OsdsTransitions::Find(Rows, EOsdsTransition::CityKerbGutter);
	const FOsdsTransition* Town = OsdsTransitions::Find(Rows, EOsdsTransition::SuburbanEdge);
	const FOsdsTransition* Rural = OsdsTransitions::Find(Rows, EOsdsTransition::RuralShoulderDitch);
	TestTrue(TEXT("kerb row = the built gutter and kerb"), FMath::IsNearlyEqual(Kerb->EdgeWidthM, GutterM) && FMath::IsNearlyEqual(Kerb->EdgeDropM, GutterDropM) && FMath::IsNearlyEqual(Kerb->KerbRevealM, CurbFaceM));
	TestTrue(TEXT("town-edge row = the built edge"), FMath::IsNearlyEqual(Town->EdgeWidthM, TownEdgeM) && FMath::IsNearlyEqual(Town->EdgeDropM, TownEdgeDropM));
	TestTrue(TEXT("rural row = the built shoulder"), FMath::IsNearlyEqual(Rural->EdgeWidthM, RuralShoulderM) && FMath::IsNearlyEqual(Rural->EdgeDropM, RuralShoulderDropM));

	const double Side = OsdsWorldTest::MiamiTileSizeM();
	struct FCase { const TCHAR* Class; const TCHAR* Surface; EOsdsTransition Expect; };
	for (const FCase& Case : { FCase{ TEXT("secondary"), TEXT("paved"), EOsdsTransition::RuralShoulderDitch }, FCase{ TEXT("motorway"), TEXT("paved"), EOsdsTransition::HighwayShoulder },
		FCase{ TEXT("tertiary"), TEXT("unpaved"), EOsdsTransition::GravelRoad },
		FCase{ TEXT("minor"), TEXT("unpaved"), EOsdsTransition::GravelRoad }, FCase{ TEXT("raceway"), TEXT("paved"), EOsdsTransition::TrackRunoff } })
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(100, 100);
		Data.Grid = 4;
		Data.Heights.Init(1.f, 25);
		FOsdsRoadRow Row;
		Row.Class = Case.Class;
		Row.Surface = Case.Surface;
		Row.WidthM = 7.0;
		Row.Points = { FVector2d(0.2, 0.5), FVector2d(0.8, 0.5) };
		Data.Roads.Add(Row);
		const TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, Side);
		AddInfo(FString::Printf(TEXT("%s %s: %d ribbons, Transition pass %.1f ms"), Case.Class, Case.Surface, Build->Roads.Ribbons.Num(), Build->TransitionMs));
		TestTrue(FString::Printf(TEXT("%s: a Transition reached the ground"), Case.Class), Build->BlendVertices > 0);
		TestEqual(FString::Printf(TEXT("%s: no ground vertex has a zero-width Transition"), Case.Class), Build->BlendZeroWidth, 0);
		TestTrue(FString::Printf(TEXT("%s: it used the %s row (mask %u)"), Case.Class, OsdsTransitions::IdOf(Case.Expect), Build->TransitionsUsed), (Build->TransitionsUsed & (1u << static_cast<int32>(Case.Expect))) != 0);
		const FOsdsMeshData& T = Build->Layer(EOsdsTileLayer::Terrain);
		if (!TestTrue(TEXT("terrain carries the blend data"), T.UV0.Num() == T.Positions.Num() && T.UV2.Num() == T.Positions.Num())) continue;
		// A distance is a distance: two vertices in one column on one side differ by exactly their spacing.
		const double CentreY = Side * 0.5 * 100.0;
		int32 Pairs = 0, Bad = 0;
		for (int32 i = 0; i < T.Positions.Num(); ++i)
		for (int32 j = i + 1; j < T.Positions.Num() && j < i + 400; ++j)
		{
			if (T.UV2[i].Y < 0.5 || T.UV2[j].Y < 0.5) continue;
			if (FMath::Abs(T.Positions[i].X - T.Positions[j].X) > 1.0 || FMath::Abs(T.Positions[i].X - Side * 50.0) > Side * 25.0) continue;
			if ((T.Positions[i].Y - CentreY) * (T.Positions[j].Y - CentreY) <= 0.0) continue;
			if (FMath::Abs(T.UV0[i].X) > 15.0 || FMath::Abs(T.UV0[j].X) > 15.0) continue;
			++Pairs;
			const double DY = (FMath::Abs(T.Positions[j].Y - CentreY) - FMath::Abs(T.Positions[i].Y - CentreY)) * 0.01;
			if (FMath::Abs((T.UV0[j].X - T.UV0[i].X) - DY) > 0.02) ++Bad;
		}
		AddInfo(FString::Printf(TEXT("%s: %d blend vertices, %d column pairs, %d off"), Case.Class, Build->BlendVertices, Pairs, Bad));
		TestTrue(FString::Printf(TEXT("%s: blend distances are true distances"), Case.Class), Pairs > 10 && Bad == 0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSeamContinuityTest, "OSDS.World.SeamContinuity", OsdsWorldTest::Flags)
bool FOsdsSeamContinuityTest::RunTest(const FString& Parameters)
{
	const double Side = MiamiTileSizeM();
	TArray<FString> Errors;
	const TArray<FIntPoint> Tiles = BundledTiles();
	TestTrue(TEXT("bundled tiles found"), Tiles.Num() >= 9);
	const TMap<FIntPoint, TSharedPtr<FOsdsTileBuild>> Built = BuildAll(Tiles, Side, Errors);
	for (const FString& E : Errors) AddError(E);

	double WorstTerrain = 0.0, WorstRoad = 0.0, WorstEdge = 0.0;
	int32 Pairs = 0, Ends = 0, Matched = 0;
	for (const auto& Pair : Built)
	{
		const FOsdsTileBuild& A = *Pair.Value;
		for (const FIntPoint Step : { FIntPoint(1, 0), FIntPoint(0, 1) })
		{
			const TSharedPtr<FOsdsTileBuild>* Other = Built.Find(Pair.Key + Step);
			if (!Other) continue;
			const FOsdsTileBuild& B = **Other;
			++Pairs;
			const int32 N = A.TerrainN, S = N + 1;
			if (B.TerrainN != N) { AddError(TEXT("terrain grids differ")); continue; }
			for (int32 k = 0; k <= N; ++k)
			{
				const float HA = Step.X ? A.TerrainHeights[k * S + N] : A.TerrainHeights[N * S + k];
				const float HB = Step.X ? B.TerrainHeights[k * S + 0] : B.TerrainHeights[0 * S + k];
				const double D = FMath::Abs(HA - HB);
				if (D > 0.01 && D > WorstTerrain)
				{
					AddInfo(FString::Printf(TEXT("terrain step %.3f m between %s and %s at node %d (%.3f / %.3f, natural %.3f)"), D, *OsdsTileName(Pair.Key), *OsdsTileName(Pair.Key + Step), k, HA, HB,
						Step.X ? A.NaturalHeights[k * S + N] : A.NaturalHeights[N * S + k]));
				}
				WorstTerrain = FMath::Max(WorstTerrain, D);
			}
			// Road ends on the shared edge must meet a road end of the neighbour.
			const FVector2d Shift(Step.X * Side, Step.Y * Side);
			for (const FOsdsRibbon& RA : A.Roads.Ribbons)
			{
				for (int32 EndA = 0; EndA < 2; ++EndA)
				{
					if (!(EndA == 0 ? RA.bStartOnBoundary : RA.bEndOnBoundary)) continue;
					const FOsdsRibbonStation& SA = EndA == 0 ? RA.St[0] : RA.St.Last();
					const bool bOnEdge = Step.X ? SA.C.X >= Side - 1e-3 : SA.C.Y >= Side - 1e-3;
					if (!bOnEdge) continue;
					// Roads that cross the seam (not ones running along it).
					if (FMath::Abs(Step.X ? SA.T.X : SA.T.Y) < 0.5) continue;
					++Ends;
					const FVector2d Across = SA.C - Shift;
					const FOsdsRibbonStation* SB = nullptr;
					const FOsdsRibbon* RBest = nullptr;
					double Nearest = 0.05;
					for (const FOsdsRibbon& RB : B.Roads.Ribbons)
					{
						for (int32 EndB = 0; EndB < 2; ++EndB)
						{
							if (!(EndB == 0 ? RB.bStartOnBoundary : RB.bEndOnBoundary)) continue;
							const FOsdsRibbonStation& Cand = EndB == 0 ? RB.St[0] : RB.St.Last();
							if (FMath::Abs(FVector2d::DotProduct(Cand.T, SA.T)) < 0.7) continue; // another road meeting there
							const double D = FVector2d::Distance(Cand.C, Across);
							if (D < Nearest) { Nearest = D; SB = &Cand; RBest = &RB; }
						}
					}
					if (!SB)
					{
						FString Near;
						for (const FOsdsRibbon& RB : B.Roads.Ribbons)
						{
							for (int32 i = 0; i < RB.St.Num(); ++i)
							{
								const double D = FVector2d::Distance(RB.St[i].C, Across);
								if (D < 3.0) Near += FString::Printf(TEXT(" [%s st %d/%d d=%.2f start=%d end=%d]"), *RB.Name, i, RB.St.Num(), D, RB.bStartOnBoundary, RB.bEndOnBoundary);
							}
						}
						AddInfo(FString::Printf(TEXT("%s: %s ends on the edge at (%.2f, %.2f) without a partner;%s"), *OsdsTileName(Pair.Key), *RA.Name, SA.C.X, SA.C.Y, *Near));
						continue;
					}
					++Matched;
					const double Before = FMath::Max(WorstRoad, WorstEdge);
					WorstRoad = FMath::Max(WorstRoad, FMath::Abs(SA.HC - SB->HC));
					// Edges by position (the neighbour may have chained the road the other way).
					for (const double SignA : { -1.0, 1.0 })
					{
						const FVector2d PA = SA.C + SA.R * (SignA * SA.HalfW) - Shift;
						const double HA = SignA < 0 ? SA.HL : SA.HR;
						const FVector2d PB1 = SB->C - SB->R * SB->HalfW, PB2 = SB->C + SB->R * SB->HalfW;
						const bool bFirst = FVector2d::Distance(PA, PB1) < FVector2d::Distance(PA, PB2);
						const double HB = bFirst ? SB->HL : SB->HR;
						WorstEdge = FMath::Max(WorstEdge, FMath::Min(FVector2d::Distance(PA, PB1), FVector2d::Distance(PA, PB2)));
						WorstRoad = FMath::Max(WorstRoad, FMath::Abs(HA - HB));
					}
					if (FMath::Max(WorstRoad, WorstEdge) > FMath::Max(Before, 0.01))
					{
						AddInfo(FString::Printf(TEXT("seam mismatch %s|%s on %s/%s: centre %.3f/%.3f, half width %.2f/%.2f, T (%.3f,%.3f)/(%.3f,%.3f)"),
							*OsdsTileName(Pair.Key), *OsdsTileName(Pair.Key + Step), *RA.Name, *RBest->Name, SA.HC, SB->HC, SA.HalfW, SB->HalfW, SA.T.X, SA.T.Y, SB->T.X, SB->T.Y));
					}
				}
			}
		}
	}
	AddInfo(FString::Printf(TEXT("%d tile pairs; %d road ends on seams, %d matched; worst terrain %.4f m, road %.4f m, edge offset %.4f m"), Pairs, Ends, Matched, WorstTerrain, WorstRoad, WorstEdge));
	TestTrue(TEXT("tile pairs checked"), Pairs >= 12);
	TestTrue(FString::Printf(TEXT("terrain meets across every seam within 1 cm (%.4f m)"), WorstTerrain), WorstTerrain <= 0.01);
	TestTrue(FString::Printf(TEXT("road surface meets across every seam within 1 cm (%.4f m)"), WorstRoad), WorstRoad <= 0.01);
	TestTrue(FString::Printf(TEXT("road edges meet within 2 cm (%.4f m)"), WorstEdge), WorstEdge <= 0.02);
	TestTrue(FString::Printf(TEXT("road ends find their continuation (%d of %d)"), Matched, Ends), Ends > 20 && Matched >= Ends * 0.9);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCollisionTriangleDiagnostics, "OSDS.World.CollisionTriangleDiagnostics", OsdsWorldTest::Flags)
bool FOsdsCollisionTriangleDiagnostics::RunTest(const FString& Parameters)
{
	// Diagnostic only: match Chaos's pre-clean float-position equality check per collision layer.
	const FIntPoint Tiles[] = { FIntPoint(18180, 27907), FIntPoint(18180, 27908) };
	for (const FIntPoint TileId : Tiles)
	{
		FOsdsTileData Data;
		FString Error;
		if (!TestTrue(TEXT("tile loads"), OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(TileId), Data, Error))) return false;
		TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, MiamiTileSizeM());
		for (int32 LayerIndex = 0; LayerIndex < static_cast<int32>(EOsdsTileLayer::Count); ++LayerIndex)
		{
			const EOsdsTileLayer Kind = static_cast<EOsdsTileLayer>(LayerIndex);
			if (Kind != EOsdsTileLayer::Terrain && Kind != EOsdsTileLayer::Asphalt && Kind != EOsdsTileLayer::Concrete && Kind != EOsdsTileLayer::Building && Kind != EOsdsTileLayer::Props) continue;
			const FOsdsMeshData& Layer = Build->Layers[LayerIndex];
			if (!TestTrue(TEXT("triangle index count"), Layer.Indices.Num() % 3 == 0)) return false;
			int32 DuplicatePositionTris = 0;
			for (int32 I = 0; I < Layer.Indices.Num(); I += 3)
			{
				const int32 A = Layer.Indices[I], B = Layer.Indices[I + 1], C = Layer.Indices[I + 2];
				if (!Layer.Positions.IsValidIndex(A) || !Layer.Positions.IsValidIndex(B) || !Layer.Positions.IsValidIndex(C)) { AddError(TEXT("invalid triangle index")); return false; }
				const FVector3f P0(Layer.Positions[A]), P1(Layer.Positions[B]), P2(Layer.Positions[C]);
				if (P0 == P1 || P0 == P2 || P1 == P2)
				{
					++DuplicatePositionTris;
					if (DuplicatePositionTris <= 12) AddInfo(FString::Printf(TEXT("tile %d,%d layer %d tri %d: %s | %s | %s"), TileId.X, TileId.Y, LayerIndex, I / 3, *Layer.Positions[A].ToString(), *Layer.Positions[B].ToString(), *Layer.Positions[C].ToString()));
				}
			}
			AddInfo(FString::Printf(TEXT("tile %d,%d collision layer %d: %d duplicate-position triangles"), TileId.X, TileId.Y, LayerIndex, DuplicatePositionTris));
		}
	}
	return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadCollisionTest, "OSDS.World.RoadCollision", OsdsWorldTest::Flags)
bool FOsdsRoadCollisionTest::RunTest(const FString& Parameters)
{
	const double Side = MiamiTileSizeM();
	FTestWorld TestWorld;
	int32 Checked = 0, Missed = 0, Off = 0;
	double Worst = 0.0;
	for (const FIntPoint TileId : { FIntPoint(18180, 27907), FIntPoint(18179, 27908) })
	{
		FOsdsTileData Data;
		FString Error;
		if (!TestTrue(TEXT("tile loads"), OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(TileId), Data, Error))) return false;
		TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, Side);
		const TArray<FVector> Points = Build->CarriagewayPoints;
		TestTrue(TEXT("the tile has road surface"), Points.Num() > 500);
		AOsdsWorldTile* Tile = TestWorld.World->SpawnActor<AOsdsWorldTile>(AOsdsWorldTile::StaticClass(), FVector(0, 0, 0), FRotator::ZeroRotator);
		Tile->Install(Build, nullptr, nullptr, false);
		FCollisionQueryParams Params(SCENE_QUERY_STAT(OsdsRoadCollision), true);
		for (const FVector& P : Points)
		{
			++Checked;
			// A vertex on the outer border of the mesh sits exactly on a triangle edge;
			// rays 1.5 cm around it count, as a tyre's contact patch would.
			bool bHit = false;
			double D = TNumericLimits<double>::Max();
			for (const FVector2D Nudge : { FVector2D(0, 0), FVector2D(1.5, 0), FVector2D(-1.5, 0), FVector2D(0, 1.5), FVector2D(0, -1.5) })
			{
				FHitResult Hit;
				const FVector Q = P + FVector(Nudge.X, Nudge.Y, 0.0);
				if (Tile->Mesh->LineTraceComponent(Hit, Q + FVector(0, 0, 200), Q - FVector(0, 0, 200), Params))
				{
					bHit = true;
					D = FMath::Min(D, FMath::Abs(Hit.ImpactPoint.Z - P.Z));
				}
			}
			if (!bHit)
			{
				++Missed;
				if (Missed <= 5) AddInfo(FString::Printf(TEXT("no collision at %s on %s"), *P.ToString(), *OsdsTileName(TileId)));
				continue;
			}
			Worst = FMath::Max(Worst, D);
			if (D > 1.0)
			{
				++Off;
				FOsdsRoadHit RoadHit;
				const bool bOnOther = Build->Roads.FindCarriageway(FVector2d(P.X, P.Y) / 100.0, RoadHit, INDEX_NONE, 0.0);
				if (Off <= 8) AddInfo(FString::Printf(TEXT("surface %.1f cm off at %s (%s); highest carriageway there %.1f cm"), D, *P.ToString(), *OsdsTileName(TileId), bOnOther ? RoadHit.Height * 100.0 - P.Z : 0.0));
			}
		}
		Tile->Destroy();
	}
	AddInfo(FString::Printf(TEXT("%d carriageway vertices traced: %d without collision, %d more than 1 cm off (worst %.2f cm)"), Checked, Missed, Off, Worst));
	TestEqual(TEXT("collision under every carriageway vertex"), Missed, 0);
	TestTrue(FString::Printf(TEXT("collision is the drawn surface (%d of %d off by > 1 cm)"), Off, Checked), Off <= Checked / 200);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadEdgesTest, "OSDS.World.RoadEdges", OsdsWorldTest::Flags)
bool FOsdsRoadEdgesTest::RunTest(const FString& Parameters)
{
	const double Side = MiamiTileSizeM();

	// A straight road mapped with jittered vertices builds dead straight edges.
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(100, 100);
		Data.Grid = 4;
		Data.Heights.Init(1.f, 25);
		FOsdsRoadRow Row;
		Row.Class = TEXT("primary");
		Row.WidthM = 12.0;
		for (int32 k = 0; k <= 10; ++k) Row.Points.Add(FVector2d(0.1 + 0.08 * k, 0.5));
		Data.Roads.Add(Row);
		FOsdsRoadNetwork Net;
		Net.Build(Data, Side);
		TestEqual(TEXT("one ribbon"), Net.Ribbons.Num(), 1);
		double Worst = 0.0;
		for (const FOsdsRibbonStation& St : Net.Ribbons[0].St)
		{
			Worst = FMath::Max(Worst, FMath::Abs((St.C + St.R * St.HalfW).Y - (0.5 * Side + 6.0)));
			Worst = FMath::Max(Worst, FMath::Abs((St.C - St.R * St.HalfW).Y - (0.5 * Side - 6.0)));
		}
		TestTrue(FString::Printf(TEXT("straight road edges are straight (%.5f m)"), Worst), Worst < 0.001);
	}

	// A sharp bend is one smooth arc: no fold, no kink above a few degrees per station.
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(100, 100);
		Data.Grid = 4;
		Data.Heights.Init(1.f, 25);
		FOsdsRoadRow Row;
		Row.Class = TEXT("minor");
		Row.WidthM = 8.0;
		Row.Points = { FVector2d(0.2, 0.2), FVector2d(0.5, 0.2), FVector2d(0.5, 0.5) };
		Data.Roads.Add(Row);
		FOsdsRoadNetwork Net;
		Net.Build(Data, Side);
		double MaxTurn = 0.0;
		const TArray<FOsdsRibbonStation>& St = Net.Ribbons[0].St;
		for (int32 i = 1; i + 1 < St.Num(); ++i)
		{
			const double A = FMath::Atan2(St[i].T.Y, St[i].T.X), B = FMath::Atan2(St[i + 1].T.Y, St[i + 1].T.X);
			MaxTurn = FMath::Max(MaxTurn, FMath::Abs(FMath::RadiansToDegrees(FMath::Atan2(FMath::Sin(B - A), FMath::Cos(B - A)))));
		}
		TestTrue(FString::Printf(TEXT("a 90 degree corner turns smoothly (%.1f deg per station)"), MaxTurn), MaxTurn < 20.0);
	}

	// No zig-zags on any bundled road: an edge never turns one way and straight back.
	TArray<FString> Errors;
	const TMap<FIntPoint, TSharedPtr<FOsdsTileBuild>> Built = BuildAll(BundledTiles(), Side, Errors);
	int32 Zigzags = 0, Visible = 0, Segments = 0;
	double WorstWiggle = 0.0;
	for (const auto& Pair : Built)
	{
		for (const FOsdsRibbon& Ribbon : Pair.Value->Roads.Ribbons)
		{
			TArray<FVector2d> Tangents;
			for (const FOsdsRibbonStation& St : Ribbon.St) Tangents.Add(St.T);
			for (const double Sign : { -1.0, 0.0, 1.0 })
			{
				// The edge as drawn: the mesh's offset line, unfolded on tight insides.
				TArray<FVector2d> Raw;
				for (const FOsdsRibbonStation& St : Ribbon.St) Raw.Add(St.C + St.R * (Sign * St.HalfW));
				if (Sign != 0.0) OsdsTileBuilder::UnfoldLine(Raw, Tangents);
				TArray<FVector2d> Line;
				for (const FVector2d& P : Raw)
				{
					if (Line.Num() == 0 || FVector2d::Distance(Line.Last(), P) > 0.05) Line.Add(P);
				}
				TArray<double> Turn;
				for (int32 i = 1; i + 1 < Line.Num(); ++i)
				{
					const FVector2d A = (Line[i] - Line[i - 1]).GetSafeNormal(), B = (Line[i + 1] - Line[i]).GetSafeNormal();
					Turn.Add(FMath::RadiansToDegrees(FMath::Atan2(A.X * B.Y - A.Y * B.X, FVector2d::DotProduct(A, B))));
					++Segments;
				}
				for (int32 i = 0; i + 1 < Turn.Num(); ++i)
				{
					if (Turn[i] * Turn[i + 1] < 0.0)
					{
						const double Wiggle = FMath::Min(FMath::Abs(Turn[i]), FMath::Abs(Turn[i + 1]));
						WorstWiggle = FMath::Max(WorstWiggle, Wiggle);
						// Counted from 2 degrees (reported); a visible sawtooth (over 8 degrees on
						// public roads, 16 on service ways mapped with tight corners) fails.
						if (Wiggle > (Ribbon.bService ? 16.0 : 8.0)) ++Visible;
						if (Wiggle > (Ribbon.bService ? 10.0 : 2.0))
						{
							++Zigzags;
							if (Zigzags <= 12) AddInfo(FString::Printf(TEXT("zig-zag on %s (%s) at %s near (%.1f, %.1f), edge %+.0f: %.1f / %.1f deg"), *Ribbon.Name, *Ribbon.Class, *OsdsTileName(Pair.Key), Line[i + 1].X, Line[i + 1].Y, Sign, Turn[i], Turn[i + 1]));
						}
					}
				}
			}
		}
	}
	AddInfo(FString::Printf(TEXT("%d edge segments; %d small back-and-forth kinks (over 2 deg, 10 deg on service ways); %d visible; worst %.2f deg"), Segments, Zigzags, Visible, WorstWiggle));
	TestTrue(TEXT("edges measured"), Segments > 10000);
	TestEqual(TEXT("no visible zig-zag on any road edge"), Visible, 0);
	TestTrue(FString::Printf(TEXT("small kinks are rare (%d per 100k segments)"), Zigzags * 100000 / FMath::Max(Segments, 1)), Zigzags * 10000 < Segments);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStaleJobsTest, "OSDS.World.StaleJobs", OsdsWorldTest::Flags)
bool FOsdsStaleJobsTest::RunTest(const FString& Parameters)
{
	FOsdsTileManager M;
	M.RingRadius = 1;
	M.MaxInFlight = 2;
	M.Reset();
	M.SetFocus(FVector2d(100.5, 200.5), FVector2d(100.5, 200.5));
	TArray<FOsdsTileJobTicket> First = M.TakeRequests(0.0);
	TestEqual(TEXT("bounded jobs in flight"), First.Num(), 2);
	TestTrue(TEXT("the car's own tile first"), First.Num() > 0 && First[0].Tile == FIntPoint(100, 200));
	TestEqual(TEXT("no more while busy"), M.TakeRequests(0.0).Num(), 0);

	// A new place: everything older is rejected when it lands.
	M.Reset();
	M.SetFocus(FVector2d(5000.5, 6000.5), FVector2d(5000.5, 6000.5));
	TestFalse(TEXT("a job of the previous place is stale"), M.Complete(First[0], true, 1.0));
	TestFalse(TEXT("so is its sibling"), M.IsCurrent(First[1]));
	TestFalse(TEXT("and it never becomes resident"), M.IsResident(First[0].Tile));

	// Driving away: a tile that left the ring before it finished is rejected.
	TArray<FOsdsTileJobTicket> Here = M.TakeRequests(2.0);
	TestEqual(TEXT("new place requests"), Here.Num(), 2);
	M.SetFocus(FVector2d(5010.5, 6000.5), FVector2d(5010.5, 6000.5));
	TestFalse(TEXT("a tile no longer wanted is rejected"), M.Complete(Here[0], true, 3.0));
	TestFalse(TEXT("and not installed"), M.IsResident(Here[0].Tile));

	// A superseded ticket for the same tile is rejected; the current one lands.
	M.Reset();
	M.SetFocus(FVector2d(10.5, 10.5), FVector2d(10.5, 10.5));
	TArray<FOsdsTileJobTicket> A = M.TakeRequests(0.0);
	FOsdsTileJobTicket Old = A[0];
	Old.Serial += 1000;
	TestFalse(TEXT("unknown serial rejected"), M.Complete(Old, true, 0.0));
	TestTrue(TEXT("current job accepted"), M.Complete(A[0], true, 0.0));
	TestTrue(TEXT("resident"), M.IsResident(A[0].Tile));
	TestFalse(TEXT("a second result for a resident tile is rejected"), M.Complete(A[0], true, 0.0));

	// A failure waits before retrying.
	TestFalse(TEXT("failure is not installed"), M.Complete(A[1], false, 10.0));
	bool bRetriedEarly = false;
	for (const FOsdsTileJobTicket& T : M.TakeRequests(11.0)) bRetriedEarly |= T.Tile == A[1].Tile;
	TestFalse(TEXT("no retry within the delay"), bRetriedEarly);

	// A long random drive never holds more than the bound.
	M.Reset();
	FRandomStream Rng(7);
	FVector2d P(300.5, 300.5);
	int32 MaxResident = 0;
	for (int32 Step = 0; Step < 2000; ++Step)
	{
		P += FVector2d(Rng.FRandRange(-0.2, 0.25), Rng.FRandRange(-0.2, 0.25));
		M.SetFocus(P, P);
		M.TakeEvictions();
		for (const FOsdsTileJobTicket& T : M.TakeRequests(Step)) M.Complete(T, true, Step);
		MaxResident = FMath::Max(MaxResident, M.NumResident());
	}
	TestTrue(FString::Printf(TEXT("resident tiles bounded (%d <= %d)"), MaxResident, M.MaxResident()), MaxResident <= M.MaxResident());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRebaseTest, "OSDS.World.Rebase", OsdsWorldTest::Flags)
bool FOsdsRebaseTest::RunTest(const FString& Parameters)
{
	// The floating origin in a live streamer: a car past the rebase distance moves the
	// origin by whole tiles once, every tile actor and the car move by the same offset,
	// and the ground and collision under the car are where they were.
	FTestWorld TestWorld;
	AOsdsWorldStreamer* Streamer = TestWorld.World->SpawnActor<AOsdsWorldStreamer>();
	Streamer->bUseHelper = false;
	Streamer->StartAt(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat, TEXT("rebase"));
	const FVector Start = Streamer->GetFrame().LonLatToWorldCm(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat);
	const double T0 = FPlatformTime::Seconds();
	while (!Streamer->AreTilesReadyAround(Start, 1) && FPlatformTime::Seconds() - T0 < 120.0) Pump(Streamer);
	if (!TestTrue(TEXT("start ring ready"), Streamer->AreTilesReadyAround(Start, 1))) return false;

	// The car in the western tile of the ring; a short rebase distance puts it past the limit.
	const FIntPoint OriginBefore = Streamer->GetFrame().OriginTile;
	const FIntPoint WestTile = OriginBefore + FIntPoint(-1, 0);
	// The origin is the north-west corner of its tile: 10 % into the western tile is
	// ~570 m out; after the rebase the car is ~280 m from the new origin.
	FVector Car = Streamer->GetFrame().TileOriginCm(WestTile) + FVector(0.1, 0.5, 0.0) * Streamer->GetFrame().TileSizeCm();
	Streamer->RebaseDistanceM = 500.0;
	double GroundBefore = 0.0;
	TestTrue(TEXT("ground under the car before"), Streamer->SurfaceHeightAt(Car, GroundBefore));
	const FVector TileBefore = Streamer->GetTile(OriginBefore) ? Streamer->GetTile(OriginBefore)->GetActorLocation() : FVector::ZeroVector;
	int32 Broadcasts = 0;
	FVector Moved = FVector::ZeroVector;
	Streamer->OnRebased.AddLambda([&](const FVector& Offset) { ++Broadcasts; Moved += Offset; Car += Offset; });
	for (int32 i = 0; i < 5; ++i)
	{
		Streamer->SetFocus(Car, FVector::ZeroVector);
		Pump(Streamer);
	}
	TestEqual(TEXT("one rebase, not one per frame"), Broadcasts, 1);
	TestTrue(FString::Printf(TEXT("the origin moved to the car's tile (%s)"), *OsdsTileName(Streamer->GetFrame().OriginTile)), Streamer->GetFrame().OriginTile == WestTile);
	TestTrue(FString::Printf(TEXT("the offset is one whole tile east (%s)"), *Moved.ToString()), FMath::IsNearlyEqual(Moved.X, Streamer->GetFrame().TileSizeCm(), 1e-3) && FMath::Abs(Moved.Y) < 1e-3 && FMath::Abs(Moved.Z) < 1e-3);
	if (const AOsdsWorldTile* Tile = Streamer->GetTile(OriginBefore))
	{
		TestTrue(TEXT("tile actors move by the same offset"), Tile->GetActorLocation().Equals(TileBefore + Moved, 1e-3));
	}
	double GroundAfter = 0.0;
	TestTrue(TEXT("ground under the car after"), Streamer->SurfaceHeightAt(Car, GroundAfter));
	TestTrue(FString::Printf(TEXT("the car stands on the same ground (%.3f / %.3f cm)"), GroundBefore, GroundAfter), FMath::IsNearlyEqual(GroundBefore, GroundAfter, 0.01));
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(OsdsRebase), true);
	const FVector Above(Car.X, Car.Y, GroundAfter + 500.0), Below(Car.X, Car.Y, GroundAfter - 500.0);
	const bool bHit = TestWorld.World->LineTraceSingleByChannel(Hit, Above, Below, ECC_WorldStatic, Params);
	TestTrue(FString::Printf(TEXT("collision moved with the tiles (%.2f cm off)"), bHit ? Hit.ImpactPoint.Z - GroundAfter : 0.0), bHit && FMath::Abs(Hit.ImpactPoint.Z - GroundAfter) < 2.0);
	Streamer->Destroy();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBuildDeterminismTest, "OSDS.World.BuildDeterminism", OsdsWorldTest::Flags)
bool FOsdsBuildDeterminismTest::RunTest(const FString& Parameters)
{
	// The same tile with the same seam contracts builds bit-identical geometry, on any thread.
	const double Side = MiamiTileSizeM();
	FOsdsTileData Data, North;
	FString Error;
	if (!TestTrue(TEXT("tile loads"), OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(FIntPoint(18180, 27908)), Data, Error))) return false;
	if (!TestTrue(TEXT("neighbour loads"), OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(FIntPoint(18180, 27907)), North, Error))) return false;
	TSharedRef<FOsdsTileBuild> NorthBuild = OsdsTileBuilder::Build(North, Side);
	const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(FIntPoint(18180, 27908), Side, [&NorthBuild](const FIntPoint& T) -> const FOsdsTileBuild*
	{
		return T == FIntPoint(18180, 27907) ? &NorthBuild.Get() : nullptr;
	});
	TestTrue(FString::Printf(TEXT("the neighbour publishes seam contracts (%d)"), Contracts.Num()), Contracts.Num() > 0);
	TSharedPtr<FOsdsTileBuild> Builds[2];
	ParallelFor(2, [&](int32 Index)
	{
		Builds[Index] = OsdsTileBuilder::Build(Data, Side, Contracts);
	});
	auto Hash = [](const FOsdsTileBuild& Build)
	{
		uint32 H = 0;
		for (const FOsdsMeshData& Layer : Build.Layers)
		{
			H = FCrc::MemCrc32(Layer.Positions.GetData(), Layer.Positions.Num() * sizeof(FVector), H);
			H = FCrc::MemCrc32(Layer.Indices.GetData(), Layer.Indices.Num() * sizeof(int32), H);
		}
		return FCrc::MemCrc32(Build.TerrainHeights.GetData(), Build.TerrainHeights.Num() * sizeof(float), H);
	};
	const uint32 HA = Hash(*Builds[0]), HB = Hash(*Builds[1]);
	TestEqual(FString::Printf(TEXT("two concurrent builds hash the same (%08x / %08x)"), HA, HB), HA, HB);
	TestEqual(TEXT("same triangle count"), Builds[0]->NumTriangles(), Builds[1]->NumTriangles());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWaterReasonsTest, "OSDS.World.Water.Reasons", OsdsWorldTest::Flags)
bool FOsdsWaterReasonsTest::RunTest(const FString& Parameters)
{
	// The water layer keeps its source tags; the game draws only water that is there all year
	// (the safe look elsewhere is dry ground), and says why for each polygon.
	const FString Json = TEXT("{\"id\":[100,100],\"grid\":4,\"h\":[1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1],\"roads\":[],\"land\":["
		"[\"water\",\"lake\",[[[0.05,0.05],[0.3,0.05],[0.3,0.3],[0.05,0.3]]]],"
		"[\"water\",\"lake\",[[[0.6,0.05],[0.95,0.05],[0.95,0.3],[0.6,0.3]]],\"intermittent\"],"
		"[\"water\",\"river\",[[[0.05,0.6],[0.3,0.6],[0.3,0.95],[0.05,0.95]]],\"tunnel\"],"
		"[\"water\",\"swimming_pool\",[[[0.6,0.6],[0.65,0.6],[0.65,0.65],[0.6,0.65]]]],"
		"[\"landcover\",\"grass\",[[[0.4,0.4],[0.5,0.4],[0.5,0.5],[0.4,0.5]]]]]}");
	FOsdsTileData Data;
	FString Error;
	if (!TestTrue(FString::Printf(TEXT("tile parses (%s)"), *Error), OsdsTileData::Parse(Json, Data, Error))) return false;
	if (!TestEqual(TEXT("five land polygons"), Data.Land.Num(), 5)) return false;
	TestEqual(TEXT("the intermittent tag is kept"), Data.Land[1].Tags, FString(TEXT("intermittent")));
	TestTrue(TEXT("open lake"), OsdsWater::ReasonFor(Data.Land[0]) == EOsdsWaterReason::Open);
	TestTrue(TEXT("seasonal lake"), OsdsWater::ReasonFor(Data.Land[1]) == EOsdsWaterReason::Intermittent);
	TestTrue(TEXT("culvert"), OsdsWater::ReasonFor(Data.Land[2]) == EOsdsWaterReason::Culvert);
	TestTrue(TEXT("pool"), OsdsWater::ReasonFor(Data.Land[3]) == EOsdsWaterReason::Pool);
	TestTrue(TEXT("grass is not water"), OsdsWater::ReasonFor(Data.Land[4]) == EOsdsWaterReason::NotWater);
	FOsdsLandPolygon Sea;
	Sea.Layer = TEXT("water");
	Sea.Class = TEXT("ocean");
	TestTrue(TEXT("sea"), OsdsWater::ReasonFor(Sea) == EOsdsWaterReason::Sea);
	const FString Line = OsdsWater::Describe(Data);
	AddInfo(FString::Printf(TEXT("WATER %s"), *Line));
	TestEqual(TEXT("the reason line"), Line, FString(TEXT("open 1, pool 1 (not drawn), intermittent 1 (not drawn), culvert 1 (not drawn)")));

	// Built: only the all-year lake (the north-west quarter) becomes a sheet of water.
	const double Side = OsdsWorldTest::MiamiTileSizeM();
	const TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, Side);
	const FOsdsMeshData& W = Build->Layer(EOsdsTileLayer::Water);
	int32 InLake = 0, Elsewhere = 0;
	for (const FVector& P : W.Positions)
	{
		const double U = P.X / (Side * 100.0), V = P.Y / (Side * 100.0);
		// The sheet follows the 4 x 4 height grid: the lake's cells reach to 0.5 of the tile at most.
		const bool bLake = U > -0.01 && U < 0.51 && FMath::Abs(V) < 0.51;
		(bLake ? InLake : Elsewhere) += 1;
		if (!bLake) AddInfo(FString::Printf(TEXT("WATER vertex outside the lake at (%.3f, %.3f) of the tile"), U, V));
	}
	AddInfo(FString::Printf(TEXT("WATER vertices: %d in the lake, %d elsewhere"), InLake, Elsewhere));
	TestTrue(TEXT("the all-year lake is drawn"), InLake > 0);
	TestEqual(TEXT("no sheet of water on the dry basin, the culvert or the pool"), Elsewhere, 0);
	return true;
}

#endif

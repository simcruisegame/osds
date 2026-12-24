// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "World/OsdsBrush.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadMemory.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsWorldSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsBrushTest
{
	using namespace OsdsBrush;
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	const FIntPoint OceanDrive(18180, 27907);

	double Side() { return FOsdsWorldFrame::ForPlace(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat).TileSizeM; }

	TSharedPtr<FOsdsTileBuild> Built(FAutomationTestBase& Test, const FIntPoint& Tile)
	{
		FOsdsTileData Data;
		FString Error;
		if (!Test.TestTrue(FString::Printf(TEXT("tile %d_%d loads"), Tile.X, Tile.Y), OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(Tile), Data, Error))) return nullptr;
		return OsdsTileBuilder::Build(Data, Side());
	}

	FPaintOptions Options(double Density = 1.0, TArray<FOsdsMeshData>* Meshes = nullptr)
	{
		FPaintOptions O;
		O.Families = 0x3Fu;
		O.Density = Density;
		O.OutMeshes = Meshes;
		return O;
	}

	bool IsDistress(EShape S) { return S == EShape::Crack || S == EShape::Alligator || S == EShape::Seal || S == EShape::Patch || S == EShape::Pothole || S == EShape::EdgeBreak; }

	/** A mark's four corners. */
	void Corners(const FOsdsBrushMark& M, FVector3f Out[4])
	{
		for (int32 k = 0; k < 4; ++k) Out[k] = M.Centre + M.U * ((k & 1) ? M.Half.X : -M.Half.X) + M.V * ((k & 2) ? M.Half.Y : -M.Half.Y);
	}

	/**
	 * SYNTHETIC TEST DATA: a cliff 60 m tall over some 45 m of the tile (about 53 degrees), no roads, no buildings, no mask,
	 * at a tile near Bixby Creek (Big Sur), with its terrain mesh, so the brush can be tried where the bundled tiles are flat.
	 */
	TSharedRef<FOsdsTileBuild> Cliff()
	{
		TSharedRef<FOsdsTileBuild> B = MakeShared<FOsdsTileBuild>();
		B->Tile = FIntPoint(10576, 25651);
		B->TileSizeM = Side();
		B->Roads.TileSizeM = B->TileSizeM;
		B->TerrainN = 128;
		const int32 N = B->TerrainN;
		B->TerrainHeights.SetNum((N + 1) * (N + 1));
		auto H = [&](double X, double Y) { return 60.0 * FMath::SmoothStep(240.0, 285.0, X + 12.0 * FMath::Sin(Y / 40.0)); };
		const double Cell = B->TileSizeM / N;
		FOsdsMeshData& T = B->Layer(EOsdsTileLayer::Terrain);
		for (int32 y = 0; y <= N; ++y)
		for (int32 x = 0; x <= N; ++x)
		{
			const double Z = H(x * Cell, y * Cell);
			B->TerrainHeights[y * (N + 1) + x] = static_cast<float>(Z);
			T.Add(FVector(x * Cell, y * Cell, Z) * 100.0, FVector::UpVector);
		}
		for (int32 y = 0; y < N; ++y)
		for (int32 x = 0; x < N; ++x)
		{
			const int32 I = y * (N + 1) + x;
			T.Quad(I, I + 1, I + N + 2, I + N + 1, FVector::UpVector);
		}
		return B;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBrushTableTest, "OSDS.World.Brush.Table", OsdsBrushTest::Flags)
bool FOsdsBrushTableTest::RunTest(const FString& Parameters)
{
	using namespace OsdsBrush;
	// The knowledge table reads whole, every row has its sources, and a row without a source is refused.
	const FTable& T = Table();
	TestTrue(TEXT("the table has rules"), T.Rules.Num() >= 40);
	for (int32 f = 0; f < static_cast<int32>(EFamily::Count); ++f) TestTrue(FString::Printf(TEXT("family %d has a cap"), f), T.Caps[f] > 0);
	TestNotNull(TEXT("potholes"), T.Find(TEXT("pothole")));
	if (const FRule* Hole = T.Find(TEXT("pothole")))
	{
		TestTrue(TEXT("a pothole is a distress"), Hole->bDistress);
		TestTrue(TEXT("no pothole deeper than 50 mm in the table (FHWA DIM moderate)"), Hole->DepthMm.Y <= 50.0);
	}
	for (const FRule& R : T.Rules)
	{
		TestTrue(FString::Printf(TEXT("%s: odds at most %.0f"), *R.Id, MaxOdds), R.MaxOdds <= MaxOdds);
		TestTrue(FString::Printf(TEXT("%s: a size"), *R.Id), R.Along.Y > 0.0 || R.On == EHost::BridgeEnd);
		// Leaves, dust and plants never in a lane: they lie by a kerb or an edge, off the road, or nowhere near one.
		if (R.Family == EFamily::Road && (R.Shape == EShape::Leaves || R.Shape == EShape::Dust || R.Shape == EShape::Weeds) && R.Thing == EThing::None)
		{
			TestTrue(FString::Printf(TEXT("%s lies at a kerb or edge"), *R.Id), R.At == EAt::Kerb || R.At == EAt::Edge || R.On != EHost::Asphalt);
		}
	}
	FString Text;
	TestTrue(TEXT("brush.json reads"), FFileHelper::LoadFileToString(Text, *FPaths::Combine(FPaths::ProjectDir(), TEXT("data/knowledge/brush.json"))));
	FTable Copy;
	FString Error;
	TestTrue(TEXT("it parses"), Parse(Text, Copy, Error));
	const FString Bad = Text.Replace(TEXT("\"source\": \"fhwa-dim\""), TEXT("\"source\": \"\""));
	TestFalse(TEXT("a row whose number has no source is refused"), Bad != Text && Parse(Bad, Copy, Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBrushSameTwiceTest, "OSDS.World.Brush.SameTwice", OsdsBrushTest::Flags)
bool FOsdsBrushSameTwiceTest::RunTest(const FString& Parameters)
{
	using namespace OsdsBrushTest;
	// A place has the same marks at every visit: two builds, two paintings, the same list.
	TSharedPtr<FOsdsTileBuild> A = Built(*this, OceanDrive), B = Built(*this, OceanDrive);
	if (!A || !B) return false;
	OsdsBrush::Paint(*A, Options());
	OsdsBrush::Paint(*B, Options());
	if (!TestTrue(TEXT("both painted"), A->Brush.IsValid() && B->Brush.IsValid())) return false;
	const FOsdsBrushPaint& Pa = *A->Brush;
	const FOsdsBrushPaint& Pb = *B->Brush;
	TestTrue(TEXT("some marks on Ocean Drive"), Pa.Marks.Num() > 0);
	if (!TestEqual(TEXT("as many marks"), Pa.Marks.Num(), Pb.Marks.Num()) || !TestEqual(TEXT("as many things"), Pa.Things.Num(), Pb.Things.Num())) return false;
	bool bSame = true;
	for (int32 i = 0; i < Pa.Marks.Num(); ++i)
	{
		const FOsdsBrushMark& X = Pa.Marks[i];
		const FOsdsBrushMark& Y = Pb.Marks[i];
		bSame &= X.Rule == Y.Rule && X.Rank == Y.Rank && X.Centre.Equals(Y.Centre, 1e-4f) && X.Half.Equals(Y.Half, 1e-5f) && X.Colour == Y.Colour;
	}
	for (int32 i = 0; i < Pa.Things.Num(); ++i) bSame &= Pa.Things[i].At.Equals(Pb.Things[i].At, 1e-4f) && Pa.Things[i].Kind == Pb.Things[i].Kind;
	TestTrue(TEXT("the same marks and things"), bSame);
	TestEqual(TEXT("the same triangles"), Pa.Triangles, Pb.Triangles);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBrushSeamTest, "OSDS.World.Brush.Seams", OsdsBrushTest::Flags)
bool FOsdsBrushSeamTest::RunTest(const FString& Parameters)
{
	using namespace OsdsBrushTest;
	// No mark crosses a tile's edge, its cut-outs stay inside, and the field that gathers the marks runs on across a seam.
	const FIntPoint East(OceanDrive.X + 1, OceanDrive.Y);
	for (const FIntPoint& Tile : { OceanDrive, East })
	{
		TSharedPtr<FOsdsTileBuild> B = Built(*this, Tile);
		if (!B) return false;
		TArray<FOsdsMeshData> Meshes;
		OsdsBrush::Paint(*B, Options(1.0, &Meshes));
		if (!B->Brush.IsValid()) continue;
		const float S = static_cast<float>(B->TileSizeM);
		int32 Out = 0;
		for (const FOsdsBrushMark& M : B->Brush->Marks)
		{
			FVector3f C[4];
			Corners(M, C);
			for (const FVector3f& P : C) Out += P.X < 0.f || P.Y < 0.f || P.X > S || P.Y > S ? 1 : 0;
		}
		TestEqual(FString::Printf(TEXT("tile %d_%d: no mark over its edge"), Tile.X, Tile.Y), Out, 0);
		int32 Verts = 0;
		for (const FOsdsMeshData& M : Meshes) for (const FVector& P : M.Positions) Verts += P.X < -1.0 || P.Y < -1.0 || P.X > S * 100.0 + 1.0 || P.Y > S * 100.0 + 1.0 ? 1 : 0;
		TestEqual(FString::Printf(TEXT("tile %d_%d: no cut-out over its edge"), Tile.X, Tile.Y), Verts, 0);
	}
	// The cluster field is a function of the world's cells: the same at a shared edge seen from either tile.
	const OsdsBrush::FTable& T = OsdsBrush::Table();
	double Worst = 0.0;
	for (int32 j = 0; j <= 128; ++j)
	{
		const double Gx = static_cast<double>(East.X) * OsdsBrush::Cells, Gy = static_cast<double>(OceanDrive.Y) * OsdsBrush::Cells + j;
		const double FromWest = OsdsBrush::ClusterAt(static_cast<double>(OceanDrive.X) * OsdsBrush::Cells + OsdsBrush::Cells, Gy, T);
		Worst = FMath::Max(Worst, FMath::Abs(FromWest - OsdsBrush::ClusterAt(Gx, Gy, T)));
		// Continuous: a step of a cell changes it little.
		Worst = FMath::Max(Worst, 0.25 * FMath::Abs(OsdsBrush::ClusterAt(Gx - 0.5, Gy, T) - OsdsBrush::ClusterAt(Gx + 0.5, Gy, T)));
	}
	TestTrue(FString::Printf(TEXT("the field is continuous over the seam (worst %.3f)"), Worst), Worst < 0.25);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBrushForbiddenTest, "OSDS.World.Brush.Forbidden", OsdsBrushTest::Flags)
bool FOsdsBrushForbiddenTest::RunTest(const FString& Parameters)
{
	using namespace OsdsBrushTest;
	using namespace OsdsBrush;
	// Nothing loose in a lane, no dust or leaves out in the road, nothing on a race track, nothing in a junction that is barred there.
	int32 Tiles = 0;
	for (int32 x = 18178; x <= 18181; ++x)
	for (int32 y = 27906; y <= 27908; ++y)
	{
		FOsdsTileData Data;
		FString Error;
		if (!OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(FIntPoint(x, y)), Data, Error)) continue;
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, Side());
		OsdsBrush::Paint(*B, Options(2.0));
		if (!B->Brush.IsValid()) continue;
		++Tiles;
		const FOsdsRoadNetwork& Roads = B->Roads;
		int32 InLane = 0, Loose = 0, OnTrack = 0;
		for (const FOsdsBrushMark& M : B->Brush->Marks)
		{
			FOsdsRoadHit Hit;
			const FVector2d P(M.Centre.X, M.Centre.Y);
			if (!Roads.FindCarriageway(P, Hit) || !Roads.Ribbons.IsValidIndex(Hit.Ribbon)) continue;
			OnTrack += Roads.Ribbons[Hit.Ribbon].bTrack ? 1 : 0;
			const bool bLoose = M.Shape == EShape::Dust || M.Shape == EShape::Leaves || M.Shape == EShape::Weeds;
			// A carriageway mark of these shapes lies within 1 m of its edge (by a kerb or an edge).
			if (bLoose && M.Family == EFamily::Road && FMath::Abs(Hit.Lateral) < Hit.HalfW - 1.0 - M.Half.Y) ++InLane;
			if (bLoose && M.Family != EFamily::Road && M.Host != EHost::GravelRoad) ++InLane;
		}
		for (const FOsdsBrushThing& T : B->Brush->Things)
		{
			FOsdsRoadHit Hit;
			Loose += Roads.FindCarriageway(FVector2d(T.At.X, T.At.Y), Hit, INDEX_NONE, 0.1) ? 1 : 0;
		}
		for (const FOsdsBrushBump& X : B->Brush->Bumps)
		{
			FOsdsRoadHit Hit;
			if (Roads.FindCarriageway(FVector2d(X.At), Hit) && Roads.Ribbons.IsValidIndex(Hit.Ribbon)) OnTrack += Roads.Ribbons[Hit.Ribbon].bTrack ? 1 : 0;
		}
		TestEqual(FString::Printf(TEXT("tile %d_%d: no dust, leaves or weeds out in a lane"), x, y), InLane, 0);
		TestEqual(FString::Printf(TEXT("tile %d_%d: no stone, twig or scrap on a carriageway"), x, y), Loose, 0);
		TestEqual(FString::Printf(TEXT("tile %d_%d: nothing on a race track"), x, y), OnTrack, 0);
	}
	TestTrue(TEXT("tiles were painted"), Tiles > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBrushDensityTest, "OSDS.World.Brush.Density", OsdsBrushTest::Flags)
bool FOsdsBrushDensityTest::RunTest(const FString& Parameters)
{
	using namespace OsdsBrushTest;
	using namespace OsdsBrush;
	// Most of every surface stays clean: the caps hold, the marks cover a small share of the tile, more density gives
	// more marks and none gives none. The numbers per tile go to the log for the report.
	const FTable& T = Table();
	int32 Tiles = 0, Marks = 0, Things = 0;
	int64 Bytes = 0;
	double Ms = 0.0, WorstMs = 0.0;
	for (int32 x = 18178; x <= 18181; ++x)
	for (int32 y = 27905; y <= 27910; ++y)
	{
		FOsdsTileData Data;
		FString Error;
		if (!OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(FIntPoint(x, y)), Data, Error)) continue;
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, Side());
		OsdsBrush::Paint(*B, Options(1.0));
		if (!B->Brush.IsValid()) continue;
		const FOsdsBrushPaint& P = *B->Brush;
		++Tiles; Marks += P.Marks.Num(); Things += P.Things.Num(); Bytes += P.Bytes; Ms += P.Ms; WorstMs = FMath::Max(WorstMs, P.Ms);
		int32 Per[static_cast<int32>(EFamily::Count)] = {};
		double Area = 0.0;
		for (const FOsdsBrushMark& M : P.Marks) { ++Per[static_cast<int32>(M.Family)]; Area += 4.0 * M.Half.X * M.Half.Y; }
		for (int32 f = 0; f < static_cast<int32>(EFamily::Count); ++f) TestTrue(FString::Printf(TEXT("tile %d_%d family %d under its cap"), x, y, f), Per[f] <= T.Caps[f]);
		const double Share = Area / (B->TileSizeM * B->TileSizeM);
		TestTrue(FString::Printf(TEXT("tile %d_%d: marks cover %.3f %% of it"), x, y, Share * 100.0), Share < 0.01);
		// On a worker, after a build of some seconds; the shared test PC is slow and busy, so the bar is loose (estimate).
		TestTrue(FString::Printf(TEXT("tile %d_%d: under 2 s to paint (%.1f)"), x, y, P.Ms), P.Ms < 2000.0);
		AddInfo(FString::Printf(TEXT("Brush tile %d_%d: %d marks, %d things, %d potholes, %d triangles, %.0f KB, %.1f ms"), x, y, P.Marks.Num(), P.Things.Num(), P.Bumps.Num(), P.Triangles, P.Bytes / 1024.0, P.Ms));
	}
	if (!TestTrue(TEXT("tiles painted"), Tiles > 0)) return false;
	TestTrue(FString::Printf(TEXT("under 500 ms a tile on average (%.1f)"), Ms / Tiles), Ms / Tiles < 500.0);
	AddInfo(FString::Printf(TEXT("Brush per tile over %d tiles: %.1f marks, %.1f things, %.0f KB, %.1f ms (worst %.1f ms)"), Tiles, Marks / double(Tiles), Things / double(Tiles), Bytes / 1024.0 / Tiles, Ms / Tiles, WorstMs));
	// Denser and none.
	TSharedPtr<FOsdsTileBuild> A = Built(*this, OceanDrive), D = Built(*this, OceanDrive), Z = Built(*this, OceanDrive);
	if (!A || !D || !Z) return false;
	OsdsBrush::Paint(*A, Options(1.0));
	OsdsBrush::Paint(*D, Options(3.0));
	OsdsBrush::Paint(*Z, Options(0.0));
	TestTrue(TEXT("density 3 paints more than 1"), A->Brush.IsValid() && D->Brush.IsValid() && D->Brush->Marks.Num() > A->Brush->Marks.Num());
	TestFalse(TEXT("density 0 paints nothing"), Z->Brush.IsValid());
	FPaintOptions Off = Options();
	Off.Families = 0;
	OsdsBrush::Paint(*Z, Off);
	TestFalse(TEXT("no families: nothing"), Z->Brush.IsValid());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBrushSurveyedTest, "OSDS.World.Brush.SurveyedRoad", OsdsBrushTest::Flags)
bool FOsdsBrushSurveyedTest::RunTest(const FString& Parameters)
{
	using namespace OsdsBrushTest;
	using namespace OsdsBrush;
	// A road surveyed as good stays clean: no cracks, seals, patches, holes or broken edges on it; surveyed as cracked it gets them.
	// SYNTHETIC TEST DATA: a road memory map over the whole tile (age, cracks, traffic; known everywhere).
	auto Paint = [&](uint8 Cracks, uint8 Age)
	{
		TSharedPtr<FOsdsTileBuild> B = Built(*this, OceanDrive);
		if (!B) return TSharedPtr<FOsdsTileBuild>();
		TArray<FColor>& Map = B->RoadMemoryMips.AddDefaulted_GetRef();
		Map.Init(FColor(Age, Cracks, 120, 255), OsdsRoadMemory::Size * OsdsRoadMemory::Size);
		OsdsBrush::Paint(*B, Options(2.0));
		return B;
	};
	TSharedPtr<FOsdsTileBuild> Good = Paint(5, 20), Bad = Paint(230, 240);
	if (!Good || !Bad || !TestTrue(TEXT("both painted"), Good->Brush.IsValid() && Bad->Brush.IsValid())) return false;
	auto Distress = [](const FOsdsBrushPaint& P, const FOsdsTileBuild& B)
	{
		int32 N = 0;
		for (const FOsdsBrushMark& M : P.Marks)
		{
			if (M.Host != EHost::Asphalt || !IsDistress(M.Shape)) continue;
			FOsdsRoadHit Hit;
			if (B.Roads.FindCarriageway(FVector2d(M.Centre.X, M.Centre.Y), Hit) && B.Roads.Ribbons.IsValidIndex(Hit.Ribbon) && !B.Roads.Ribbons[Hit.Ribbon].bService) ++N;
		}
		return N;
	};
	const int32 OnGood = Distress(*Good->Brush, *Good), OnBad = Distress(*Bad->Brush, *Bad);
	TestEqual(TEXT("a good surveyed road has no distress"), OnGood, 0);
	TestTrue(FString::Printf(TEXT("a cracked one has some (%d)"), OnBad), OnBad > 0);
	TestEqual(TEXT("no potholes on the good road"), Good->Brush->Bumps.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBrushBumpTest, "OSDS.World.Brush.Bumps", OsdsBrushTest::Flags)
bool FOsdsBrushBumpTest::RunTest(const FString& Parameters)
{
	using namespace OsdsBrushTest;
	using namespace OsdsBrush;
	// A painted pothole is a shallow smooth bowl: at most 38 mm and never deeper than a 0.31 m tyre can sink into it.
	TestTrue(TEXT("a tyre sinks 0 into nothing"), FMath::IsNearlyZero(TyreSinkM(0.0, 0.31)));
	TestTrue(TEXT("a tyre sinks some 25 mm into a 0.25 m hole"), FMath::IsNearlyEqual(TyreSinkM(0.25, 0.31), 0.31 - FMath::Sqrt(0.31 * 0.31 - 0.125 * 0.125), 1e-9));
	TArray<FOsdsBrushBump> One = { { FVector2f(10.f, 10.f), 0.3f, 0.03f } };
	TestTrue(TEXT("the deepest at its middle"), FMath::IsNearlyEqual(DipM(One, FVector2d(10.0, 10.0)), 0.03, 1e-6));
	TestTrue(TEXT("nothing outside it"), DipM(One, FVector2d(10.31, 10.0)) == 0.0);
	TestTrue(TEXT("smooth to its rim"), DipM(One, FVector2d(10.29, 10.0)) < 0.001);
	int32 Holes = 0;
	for (int32 y = 27906; y <= 27909; ++y)
	{
		TSharedPtr<FOsdsTileBuild> B = Built(*this, FIntPoint(OceanDrive.X, y));
		if (!B) continue;
		TArray<FColor>& Map = B->RoadMemoryMips.AddDefaulted_GetRef(); // SYNTHETIC: worn roads, to get holes
		Map.Init(FColor(250, 250, 200, 255), OsdsRoadMemory::Size * OsdsRoadMemory::Size);
		OsdsBrush::Paint(*B, Options(4.0));
		if (!B->Brush.IsValid()) continue;
		for (const FOsdsBrushBump& X : B->Brush->Bumps)
		{
			++Holes;
			TestTrue(TEXT("at most 38 mm"), X.Depth <= 0.0381f);
			TestTrue(TEXT("no deeper than a tyre sinks"), X.Depth <= TyreSinkM(2.0 * X.Radius, 0.31) + 1e-5);
		}
	}
	TestTrue(FString::Printf(TEXT("worn roads have potholes (%d)"), Holes), Holes > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBrushCliffTest, "OSDS.World.Brush.Cliff", OsdsBrushTest::Flags)
bool FOsdsBrushCliffTest::RunTest(const FString& Parameters)
{
	using namespace OsdsBrushTest;
	using namespace OsdsBrush;
	// A cliff gets rock, gullies and streaks on its face and scree at its foot; the flat top and bottom away from a road get nothing.
	TSharedRef<FOsdsTileBuild> B = Cliff();
	TArray<FOsdsMeshData> Meshes;
	OsdsBrush::Paint(*B, Options(1.0, &Meshes));
	if (!TestTrue(TEXT("painted"), B->Brush.IsValid())) return false;
	const FOsdsBrushPaint& P = *B->Brush;
	int32 Face = 0, Far = 0, Scree = 0, Rock = 0;
	for (const FOsdsBrushMark& M : P.Marks)
	{
		Face += M.Host == EHost::Cliff ? 1 : 0;
		Far += M.Centre.X < 200.f || M.Centre.X > 330.f ? 1 : 0;
	}
	for (const FOsdsBrushThing& T : P.Things)
	{
		Scree += T.Kind == EThing::StoneA || T.Kind == EThing::StoneB ? 1 : 0;
		Rock += T.Kind == EThing::OutcropA || T.Kind == EThing::OutcropB ? 1 : 0;
		Far += T.At.X < 200.f || T.At.X > 330.f ? 1 : 0;
	}
	TestTrue(FString::Printf(TEXT("marks on the face (%d)"), Face), Face > 0);
	TestTrue(FString::Printf(TEXT("rock on the face (%d)"), Rock), Rock > 0);
	TestTrue(FString::Printf(TEXT("scree at the foot (%d)"), Scree), Scree > 0);
	TestEqual(TEXT("nothing on the flat far from the cliff and from any road"), Far, 0);
	int32 Cut = 0;
	for (const FOsdsMeshData& M : Meshes) Cut += M.NumTriangles();
	TestTrue(FString::Printf(TEXT("the face marks are cut out of the ground (%d triangles)"), Cut), Cut > 0);
	AddInfo(FString::Printf(TEXT("Brush cliff tile: %d marks, %d things, %d triangles, %.0f KB, %.1f ms"), P.Marks.Num(), P.Things.Num(), P.Triangles, P.Bytes / 1024.0, P.Ms));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBrushThingsFaceOutTest, "OSDS.World.Brush.ThingsFaceOut", OsdsBrushTest::Flags)
bool FOsdsBrushThingsFaceOutTest::RunTest(const FString& Parameters)
{
	using namespace OsdsBrush;
	// A rock shows its outside. Inside out, its near side is not drawn, and on a slope only the underside of its flat top is left:
	// a dark crescent on the grass (Blue Ridge Parkway in 4.4). Every rock is a star seen from its axis, so out is away from there.
	for (const EThing Kind : { EThing::StoneA, EThing::StoneB, EThing::OutcropA, EThing::OutcropB })
	{
		for (int32 Lod = 0; Lod < 2; ++Lod)
		{
			FOsdsMeshData M;
			BuildThing(Kind, Lod, M);
			FBox Box(M.Positions);
			// The planes cut a ball round the origin of a -1..1 frame, which the mesh's height range moves (Rock in OsdsBrushDraw.cpp).
			const bool bOutcrop = Kind == EThing::OutcropA || Kind == EThing::OutcropB;
			const FVector Middle(0.0, 0.0, bOutcrop ? -12.5 : 20.0);
			TestTrue(TEXT("its middle is inside it"), Box.IsInside(Middle));
			int32 Faces = 0, Normals = 0, Winding = 0;
			for (int32 I = 0; I + 2 < M.Indices.Num(); I += 3)
			{
				const FVector A = M.Positions[M.Indices[I]], B = M.Positions[M.Indices[I + 1]], C = M.Positions[M.Indices[I + 2]];
				const FVector Out = (A + B + C) / 3.0 - Middle;
				++Faces;
				Normals += FVector::DotProduct(M.Normals[M.Indices[I]], Out) > 0.0 ? 1 : 0;
				Winding += FVector::DotProduct(FVector::CrossProduct(C - A, B - A), Out) > 0.0 ? 1 : 0; // Unreal's front face
			}
			TestTrue(TEXT("a mesh"), Faces >= 20);
			TestEqual(FString::Printf(TEXT("thing %d, detail %d: faces lit from outside"), static_cast<int32>(Kind), Lod), Normals, Faces);
			TestEqual(FString::Printf(TEXT("thing %d, detail %d: faces drawn from outside"), static_cast<int32>(Kind), Lod), Winding, Faces);
		}
	}
	return true;
}

#endif

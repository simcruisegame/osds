// Copyright OSDS contributors. All Rights Reserved.

#include "HAL/IConsoleManager.h"
#include "Knowledge/OsdsClimate.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "World/OsdsRealWater.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"

#if WITH_EDITOR
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCustom.h"
#endif

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsRealWaterTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	constexpr double Side = 512.0;
	constexpr int32 Grid = 64; // 8 m

	TArray<FVector2d> Box(double X0, double Y0, double X1, double Y1)
	{
		return { FVector2d(X0, Y0), FVector2d(X1, Y0), FVector2d(X1, Y1), FVector2d(X0, Y1) };
	}

	FOsdsTileData Tile(int32 X, int32 Y)
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(X, Y);
		Data.Grid = Grid;
		Data.Heights.Init(1.f, FMath::Square(Grid + 1));
		return Data;
	}

	void Add(FOsdsTileData& Data, const TCHAR* Class, const TArray<FVector2d>& Ring)
	{
		FOsdsLandPolygon L;
		L.Layer = TEXT("water");
		L.Class = Class;
		L.Rings.Add(Ring);
		Data.Land.Add(L);
	}

	float At(const TArray<float>& Values, int32 I, int32 J) { return Values[J * (Grid + 1) + I]; }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRealWaterShoreTest, "OSDS.World.RealWater.Shore", OsdsRealWaterTest::Flags)
bool FOsdsRealWaterShoreTest::RunTest(const FString& Parameters)
{
	using namespace OsdsRealWaterTest;
	// A lake over the border of two tiles of one map piece (ids 100 and 101 of 100..103), as each tile gets it.
	FOsdsTileData West = Tile(100, 100), East = Tile(101, 100);
	Add(West, TEXT("lake"), Box(0.5, 0.25, 1.5, 0.75));
	Add(East, TEXT("lake"), Box(-0.5, 0.25, 0.5, 0.75));
	const OsdsRealWater::FSurvey A = OsdsRealWater::Survey(West, Side, Grid), B = OsdsRealWater::Survey(East, Side, Grid);
	if (!TestEqual(TEXT("a survey of every corner"), A.ShoreM.Num(), FMath::Square(Grid + 1)) || !TestEqual(TEXT("and of the east tile's"), B.ShoreM.Num(), A.ShoreM.Num())) return false;
	TestNearlyEqual(TEXT("16 m inside the west shore"), At(A.ShoreM, 34, 32), 16.f, 0.01f);
	TestNearlyEqual(TEXT("16 m outside it"), At(A.ShoreM, 30, 32), -16.f, 0.01f);
	TestNearlyEqual(TEXT("far from every shore: the reach"), At(A.ShoreM, 50, 32), static_cast<float>(OsdsRealWater::ReachM), 0.01f);
	float Worst = 0.f;
	for (int32 J = 0; J <= Grid; ++J)
	{
		Worst = FMath::Max(Worst, FMath::Abs(At(A.ShoreM, Grid, J) - At(B.ShoreM, 0, J)));
		Worst = FMath::Max(Worst, FMath::Abs(At(A.FetchM, Grid, J) - At(B.FetchM, 0, J)));
	}
	TestTrue(FString::Printf(TEXT("both tiles say the same on their border (%.4f m)"), Worst), Worst < 0.05f);

	// A river running into the sea: the line between the two polygons is no shore, and the kinds mix there.
	FOsdsTileData Mouth = Tile(100, 100);
	Add(Mouth, TEXT("river"), Box(0.2, 0.4, 0.5, 0.6));
	Add(Mouth, TEXT("ocean"), Box(0.5, 0.1, 0.9, 0.9));
	const OsdsRealWater::FSurvey M = OsdsRealWater::Survey(Mouth, Side, Grid);
	TestTrue(TEXT("no shore across the river's mouth"), At(M.ShoreM, 32, 32) > 30.f);
	const FLinearColor Mixed = M.Kind[32 * (Grid + 1) + 32], Open = M.Kind[32 * (Grid + 1) + 48], Up = M.Kind[32 * (Grid + 1) + 18];
	TestTrue(TEXT("sea and river mix at the mouth"), Mixed.R > 0.2f && Mixed.G > 0.2f);
	TestTrue(TEXT("only sea outside, only river up it"), Open.R > 0.99f && Up.G > 0.99f);

	// Where the map piece ends (tile 100 is its first: 1/16 of a tile before its west side) the water goes on.
	FOsdsTileData Cut = Tile(100, 100);
	Add(Cut, TEXT("lake"), Box(-0.0625, 0.2, 0.5, 0.8));
	const OsdsRealWater::FSurvey C = OsdsRealWater::Survey(Cut, Side, Grid);
	TestNearlyEqual(TEXT("the map's cut is no shore"), At(C.ShoreM, 0, 32), static_cast<float>(OsdsRealWater::ReachM), 0.01f);
	TestNearlyEqual(TEXT("and the water behind it is wide"), At(C.FetchM, 8, 32), static_cast<float>(OsdsRealWater::OpenM), 1.f);

	// A brook a metre wide has no sheet of its own to count on: the ground keeps it painted. A wide river does not stay painted.
	FOsdsTileData Brook = Tile(100, 100), River = Tile(100, 100);
	Add(Brook, TEXT("stream"), Box(0.2, 0.5, 0.8, 0.5 + 1.0 / Side));
	Add(River, TEXT("river"), Box(0.2, 0.5, 0.8, 0.5 + 40.0 / Side));
	TestEqual(TEXT("a brook leaves the ground painted"), OsdsRealWater::ShoreDistance(Brook, Side, 256, 4.0).Num(), 0);
	TestEqual(TEXT("a river gets a bed"), OsdsRealWater::ShoreDistance(River, Side, 256, 4.0).Num(), 257 * 257);

	TestEqual(TEXT("dry ground: nothing"), OsdsRealWater::Survey(Tile(100, 100), Side, Grid).Cells, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRealWaterWavesTest, "OSDS.World.RealWater.WavesAndIce", OsdsRealWaterTest::Flags)
bool FOsdsRealWaterWavesTest::RunTest(const FString& Parameters)
{
	using namespace OsdsRealWater;
	TestTrue(TEXT("a pond has ripples of a centimetre or two"), WaveHeightM(5.0, 100.0) > 0.005 && WaveHeightM(5.0, 100.0) < 0.03);
	TestTrue(TEXT("a wide lake has more"), WaveHeightM(5.0, 10000.0) > 5.0 * WaveHeightM(5.0, 100.0));
	TestTrue(TEXT("more wind, more waves"), WaveHeightM(10.0, 1000.0) > WaveHeightM(5.0, 1000.0));
	TestEqual(TEXT("no wind, no waves"), WaveHeightM(0.0, 1000.0), 0.0);
	TestTrue(TEXT("never above a grown sea"), WaveHeightM(5.0, 1.0e7) <= 0.22 * 25.0 / 9.81 + 1.0e-6);
	TestTrue(TEXT("longer waves on wider water"), PeakLengthM(5.0, 10000.0) > PeakLengthM(5.0, 100.0));
	TestTrue(TEXT("deeper looking away from the shore"), LookDepthM(20.0, 0.0) > 3.0 && LookDepthM(0.0, 0.0) == BedM && LookDepthM(20.0, 1.0) < LookDepthM(20.0, 0.0));

	const uint8 Minneapolis = OsdsClimate::KoppenFromCode(TEXT("Dfb")), Chicago = OsdsClimate::KoppenFromCode(TEXT("Dfa")), Atlanta = OsdsClimate::KoppenFromCode(TEXT("Cfa"));
	TestTrue(TEXT("Minnesota in January: ice"), IceBelowC(Minneapolis, 1, 45.0) >= 0.0);
	TestTrue(TEXT("Chicago in January: only in real cold"), IceBelowC(Chicago, 1, 41.9) < 0.0 && IceBelowC(Chicago, 1, 41.9) > -10.0);
	TestEqual(TEXT("Minnesota in July: none"), IceBelowC(Minneapolis, 7, 45.0), NoIce);
	TestEqual(TEXT("Atlanta: none in any cold"), IceBelowC(Atlanta, 1, 33.7), NoIce);
	TestEqual(TEXT("an unknown climate: none"), IceBelowC(0, 1, 45.0), NoIce);
	TestTrue(TEXT("Miami's sea is clearer than Boston's"), SeaSecchiM(25.8) > SeaSecchiM(42.3));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRealWaterTileTest, "OSDS.World.RealWater.Tile", OsdsRealWaterTest::Flags)
bool FOsdsRealWaterTileTest::RunTest(const FString& Parameters)
{
	using namespace OsdsRealWaterTest;
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.RealWater"));
	if (!TestNotNull(TEXT("the switch"), Switch)) return false;
	const int32 Was = Switch->GetInt();
	ON_SCOPE_EXIT { Switch->Set(Was, ECVF_SetByConsole); };

	FOsdsTileData Data = Tile(100, 100);
	Add(Data, TEXT("lake"), Box(-0.5, 0.25, 0.5, 0.75)); // over the west border
	Switch->Set(0, ECVF_SetByConsole);
	const TSharedRef<FOsdsTileBuild> Old = OsdsTileBuilder::Build(Data, Side);
	Switch->Set(1, ECVF_SetByConsole);
	const TSharedRef<FOsdsTileBuild> New = OsdsTileBuilder::Build(Data, Side);

	TestTrue(TEXT("off: no see-through water"), Old->RealWater.IsEmpty());
	TestTrue(TEXT("off: the painted sheet"), !Old->Layer(EOsdsTileLayer::Water).IsEmpty());
	if (!TestTrue(TEXT("on: a mesh of its own"), !New->RealWater.IsEmpty())) return false;
	TestEqual(TEXT("on: as large as the painted sheet"), New->RealWater.NumTriangles(), New->Layer(EOsdsTileLayer::Water).NumTriangles());
	TestTrue(TEXT("on: with shared corners"), New->RealWater.Positions.Num() < New->Layer(EOsdsTileLayer::Water).Positions.Num());
	TestTrue(TEXT("the car's water is the same"), New->WaterLevels == Old->WaterLevels);
	TestTrue(TEXT("the shared heights are the same"), New->TerrainHeights == Old->TerrainHeights);

	const FOsdsMeshData& G0 = Old->Layer(EOsdsTileLayer::Terrain);
	const FOsdsMeshData& G1 = New->Layer(EOsdsTileLayer::Terrain);
	bool bAllDry = true;
	for (const FLinearColor& C : G0.Colors) bAllDry &= C.A == 1.f;
	TestTrue(TEXT("off: no ground is marked wet"), bAllDry);
	int32 Beds = 0, Dry = 0, Edges = 0, Wrong = 0, Ridge = 0, BorderBeds = 0;
	const double Level = 0.95 * 100.0; // the flat metre less 5 cm
	for (int32 V = 0; V < G1.Positions.Num(); ++V)
	{
		const FVector P = G1.Positions[V] / (Side * 100.0);
		const bool bLake = P.X < 0.49 && P.Y > 0.26 && P.Y < 0.74, bFar = P.X > 0.52 || P.Y < 0.23 || P.Y > 0.77;
		const float A = G1.Colors[V].A;
		Beds += A == 0.f; Dry += A == 1.f; Edges += A > 0.f && A < 1.f;
		Wrong += (bLake && A > 0.f) || (bFar && A < 1.f);
		if (P.X < 1.0e-6 && bLake) { ++BorderBeds; Ridge += G1.Positions[V].Z > Level - 50.0; }
	}
	TestTrue(FString::Printf(TEXT("bed %d, edge %d, dry %d"), Beds, Edges, Dry), Beds > 0 && Edges > 0 && Dry > 0);
	TestEqual(TEXT("no bed on land, no dry ground in the lake"), Wrong, 0);
	TestTrue(TEXT("the lake crosses the tile's border"), BorderBeds > 0);
	TestEqual(TEXT("and no ridge of ground stands in it there"), Ridge, 0);
	int32 Walls = 0, WallsOut = 0;
	for (int32 V = 0; V < G1.Positions.Num(); ++V)
	{
		if (FMath::Abs(G1.Normals[V].Z) > 0.01) continue;
		++Walls;
		WallsOut += G1.Positions[V].X < 0.1 && G1.Normals[V].X < -0.99;
	}
	TestTrue(TEXT("a wall under water closes the bed at the border"), Walls > 0);
	TestEqual(TEXT("only there, facing out"), WallsOut, Walls);
	TestEqual(TEXT("every ground corner has all its channels"), G1.UV2.Num(), G1.Positions.Num());

	// A road on the ground over that border keeps its bank: the shared heights stay as they are beside it.
	FOsdsTileData Dam = Data;
	FOsdsRoadRow Row;
	Row.Class = TEXT("secondary");
	Row.WidthM = 7.0;
	Row.Points = { FVector2d(0.0, 0.5), FVector2d(0.9, 0.5) };
	Dam.Roads.Add(Row);
	const TSharedRef<FOsdsTileBuild> Bank = OsdsTileBuilder::Build(Dam, Side);
	double AtRoad = 1.0e9, Away = -1.0e9;
	const FOsdsMeshData& G2 = Bank->Layer(EOsdsTileLayer::Terrain);
	for (int32 V = 0; V < G2.Positions.Num(); ++V)
	{
		const FVector P = G2.Positions[V] / 100.0;
		if (P.X > 1.0e-3 || FMath::Abs(G2.Normals[V].X) > 0.99) continue;
		if (FMath::Abs(P.Y - 0.5 * Side) < 4.0) AtRoad = FMath::Min(AtRoad, P.Z);
		if (FMath::Abs(P.Y - 0.35 * Side) < 8.0) Away = FMath::Max(Away, P.Z);
	}
	TestTrue(FString::Printf(TEXT("the bank stands at the road (%.2f m), the bed lies away from it (%.2f m)"), AtRoad, Away), AtRoad > 0.9 && Away < 0.45);
	return true;
}

#if WITH_EDITOR
// A package loads the saved copy; one saved from older code draws other water, or none.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRealWaterSavedTest, "OSDS.World.RealWater.Saved", OsdsRealWaterTest::Flags)
bool FOsdsRealWaterSavedTest::RunTest(const FString& Parameters)
{
	auto Codes = [](UMaterialInterface* Any)
	{
		TMap<FString, FString> Out;
		UMaterial* Material = Any ? Any->GetMaterial() : nullptr;
		if (!Material) return Out;
		for (const TObjectPtr<UMaterialExpression>& Node : Material->GetExpressions())
		{
			const UMaterialExpressionCustom* Custom = Cast<UMaterialExpressionCustom>(Node.Get());
			if (!Custom) continue;
			FString Text = Custom->Code.Replace(TEXT("\r\n"), TEXT("\n"));
			for (const FCustomInput& Input : Custom->Inputs) Text += TEXT(" ") + Input.InputName.ToString();
			Out.Add(Custom->Description, Text);
		}
		return Out;
	};
	UMaterialInterface* Saved = LoadObject<UMaterialInterface>(nullptr, OsdsRealWater::MaterialPath(), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!TestNotNull(TEXT("the saved material (else run the OsdsBuildWorldMaterials commandlet and commit the file)"), Saved)) return false;
	const TMap<FString, FString> Have = Codes(Saved), Want = Codes(OsdsRealWater::Material());
	TestEqual(TEXT("two shader nodes"), Want.Num(), 2);
	for (const TPair<FString, FString>& Pair : Want)
	{
		const FString* Text = Have.Find(Pair.Key);
		TestTrue(FString::Printf(TEXT("'%s' is saved as the code has it now (else run the commandlet)"), *Pair.Key), Text && Text->Equals(Pair.Value, ESearchCase::CaseSensitive));
	}
	return true;
}
#endif

#endif

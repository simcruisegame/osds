// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"

namespace OsdsStreetTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
	constexpr double SideM = 500.0;

	void AddBuilding(FOsdsTileData& Data, double X0, double Y0, double X1, double Y1, double HeightM, const TCHAR* Use = TEXT(""))
	{
		FOsdsBuildingRow& Row = Data.Buildings.AddDefaulted_GetRef();
		Row.Ring = { FVector2d(X0, Y0) / SideM, FVector2d(X1, Y0) / SideM, FVector2d(X1, Y1) / SideM, FVector2d(X0, Y1) / SideM };
		Row.Centre = FVector2d(X0 + X1, Y0 + Y1) * 0.5 / SideM;
		Row.HeightM = HeightM;
		Row.Use = Use;
		Data.BuildingCentres.Add(Row.Ring[0]);
		Data.BuildingFootprints.Add(Row.Ring);
	}

	/**
	 * A downtown avenue along y = 250 m that runs from one tile edge to the other (so its kerbs are drawn with the seam's
	 * 1.8 m walk), a cross street in the middle, and towers whose walls stand 6 m behind the avenue's paved edge.
	 * On the Chicago Loop's tile, where the place graph knows a dense core.
	 */
	FOsdsTileData Downtown()
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(16816, 24357);
		Data.Grid = 4;
		Data.Heights.Init(180.0f, 25);
		FOsdsRoadRow& Avenue = Data.Roads.AddDefaulted_GetRef();
		Avenue.Class = TEXT("secondary"); Avenue.Name = TEXT("Test Avenue"); Avenue.WidthM = 14.0; Avenue.Points = { { 0.0, 0.5 }, { 1.0, 0.5 } };
		FOsdsRoadRow& Cross = Data.Roads.AddDefaulted_GetRef();
		Cross.Class = TEXT("minor"); Cross.Name = TEXT("Test Street"); Cross.WidthM = 9.0; Cross.Points = { { 0.5, 0.0 }, { 0.5, 1.0 } };
		for (int32 k = 0; k < 16; ++k)
		{
			const double X0 = 4.0 + 31.0 * k;
			if (X0 + 29.0 > 238.0 && X0 < 262.0) continue; // the cross street
			AddBuilding(Data, X0, 263.0, X0 + 29.0, 293.0, 40.0, TEXT("commercial"));
			AddBuilding(Data, X0, 207.0, X0 + 29.0, 237.0, 40.0, TEXT("commercial"));
		}
		return Data;
	}

	/** Pieces of the tile that stand in a carriageway or inside a building. */
	int32 Misplaced(const FOsdsTileData& Data, const FOsdsTileBuild& B)
	{
		int32 Bad = 0;
		for (const FOsdsStreetPiece& Q : B.StreetPieces)
		{
			if (Q.Kind == TEXT("driveway")) continue;
			FOsdsRoadHit Hit;
			Bad += B.Roads.FindCarriageway(Q.P, Hit) || OsdsTileDetail::IsInsideBuilding(Data, SideM, Q.P);
		}
		return Bad;
	}

	int32 CountOf(const FOsdsTileBuild& B, FName Kind, bool bMapped)
	{
		int32 N = 0;
		for (const FOsdsStreetPiece& Q : B.StreetPieces) N += Q.Kind == Kind && Q.bMapped == bMapped;
		return N;
	}
}

// OpenStreetMap's points come with the map tile (helper/street-items.mjs) and stand without a furniture file: Chicago had
// "0 mapped of 0" on every tile (2026-12-21).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetItemsTest, "OSDS.World.Streets.MappedItems", OsdsStreetTest::Flags)
bool FOsdsStreetItemsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	FOsdsTileData Parsed;
	FString Error;
	OsdsTileData::Parse(TEXT("{\"id\":[16816,24357],\"grid\":1,\"h\":[1,1,1,1],\"street_items\":[[[0.25,0.5],\"post_box\"],[[0.1,0.2],\"\"],[\"bad\",\"bollard\"]]}"), Parsed, Error);
	if (TestEqual(TEXT("one good row of three"), Parsed.StreetItems.Num(), 1)) TestEqual(TEXT("its kind"), Parsed.StreetItems[0].Kind, FName(TEXT("post_box")));

	FOsdsTileData Data = Downtown();
	auto Add = [&Data](double X, double Y, const TCHAR* Kind) { Data.StreetItems.Add({ FVector2d(X, Y) / SideM, FName(Kind) }); };
	Add(60.0, 259.5, TEXT("waste_basket"));
	Add(80.0, 259.5, TEXT("bicycle_parking"));
	Add(80.6, 259.5, TEXT("bicycle_parking"));  // the same rack drawn twice
	Add(120.0, 256.0, TEXT("bus_stop"));        // in the road: it goes behind the kerb
	Add(123.0, 256.0, TEXT("bus_stop"));        // the next route's sign at the same stop
	Add(150.0, 259.5, TEXT("post_box"));
	Add(100.0, 280.0, TEXT("bollard"));         // inside a tower
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
	TestEqual(TEXT("the bin"), CountOf(*B, TEXT("waste_basket"), true), 1);
	TestEqual(TEXT("one rack of the pair"), CountOf(*B, TEXT("bicycle_parking"), true), 1);
	TestEqual(TEXT("one stop for two routes"), CountOf(*B, TEXT("bus_stop"), true), 1);
	TestEqual(TEXT("the post box"), CountOf(*B, TEXT("post_box"), true), 1);
	TestEqual(TEXT("no bollard in a tower"), CountOf(*B, TEXT("bollard"), true), 0);
	TestEqual(TEXT("nothing in a road or a building"), Misplaced(Data, *B), 0);
	return true;
}

#endif

// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/IConsoleManager.h"
#include "Misc/ScopeExit.h"
#include "World/OsdsCarlaCatalog.h"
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
		for (int32 k = 0; k < 14; ++k)
		{
			const double X0 = 4.0 + 33.0 * k + (k >= 7 ? 34.0 : 0.0); // the cross street's gap in the middle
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

// A downtown tile may not come out bare. The avenue here reaches both tile edges, the case that got a 1.8 m walk and with it
// "31 pieces in 1 group", nearly all of them drain grates, on Michigan Avenue (2026-12-21).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDowntownStreetTest, "OSDS.World.Streets.DowntownNotBare", OsdsStreetTest::Flags)
bool FOsdsDowntownStreetTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.AssetDressing.Streets"));
	IConsoleVariable* Density = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.AssetDressingScale"));
	if (!TestNotNull(TEXT("the switch"), Switch) || !TestNotNull(TEXT("the density knob"), Density)) return false;
	const int32 Was = Switch->GetInt();
	const float WasDensity = Density->GetFloat();
	ON_SCOPE_EXIT { Switch->Set(Was, ECVF_SetByCode); Density->Set(WasDensity, ECVF_SetByCode); };

	struct FPiece { FString Kind; FVector2d P; double DepthM; };
	auto Look = [](const FOsdsTileBuild& B)
	{
		TArray<FPiece> Out;
		const TArray<FOsdsCarlaEntry>& All = OsdsCarlaCatalog::Entries();
		for (const FOsdsPropInstance& I : B.PropInstances)
		{
			const FOsdsCarlaEntry& E = All[I.Entry];
			if ((E.Where != TEXT("sidewalk") && E.Where != TEXT("frontage")) || E.Kind == TEXT("litter") || E.Kind == TEXT("kerb_bags")) continue;
			Out.Add({ E.Kind, FVector2d(I.LocationCm.X, I.LocationCm.Y) * 0.01, E.DepthM > 0.0 ? E.DepthM : 2.0 * E.RadiusM });
		}
		for (const FOsdsStreetPiece& Q : B.StreetPieces)
		{
			if (Q.bMapped || Q.Kind == TEXT("fire_hydrant") || Q.Kind == TEXT("driveway")) continue;
			Out.Add({ Q.Kind.ToString(), Q.P, 0.6 });
		}
		return Out;
	};
	auto Count = [](const TArray<FPiece>& Of, const TCHAR* Kind) { int32 N = 0; for (const FPiece& Q : Of) N += Q.Kind == Kind; return N; };

	FOsdsTileData Data = Downtown();
	Density->Set(1.0f, ECVF_SetByCode);
	Switch->Set(0, ECVF_SetByCode);
	const TArray<FPiece> Before = Look(*OsdsTileBuilder::Build(Data, SideM));
	Switch->Set(1, ECVF_SetByCode);
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
	const TArray<FPiece> After = Look(*B);
	AddInfo(FString::Printf(TEXT("a downtown tile: %d upright pieces by the old rule, %d now (%d racks, %d bins, %d benches, %d planters)"), Before.Num(), After.Num(),
		Count(After, TEXT("bicycle_parking")), Count(After, TEXT("sidewalk_bin")), Count(After, TEXT("sidewalk_bench")), Count(After, TEXT("planter"))));

	bool bSeamWalk = false;
	for (const FOsdsRibbon& R : B->Roads.Ribbons)
	{
		if (R.Name != TEXT("Test Avenue")) continue;
		for (int32 k = 0; k < R.St.Num(); ++k) bSeamWalk |= R.Sides[0].Edge[k] == EOsdsRoadEdge::Kerb && FMath::IsNearlyEqual(R.Sides[0].SidewalkM[k], 1.75f, 0.1f);
	}
	TestTrue(TEXT("the avenue has the tile edge's narrow drawn walk (the case under test)"), bSeamWalk);
	TestTrue(TEXT("the downtown tile is not bare"), After.Num() > 0);
	TestTrue(TEXT("racks by rule, with or without the CARLA art"), Count(After, TEXT("bicycle_parking")) > 0);
	if (OsdsCarlaCatalog::MapEntries() > 0)
	{
		TestTrue(TEXT("bins"), Count(After, TEXT("sidewalk_bin")) > 0);
		TestTrue(TEXT("benches"), Count(After, TEXT("sidewalk_bench")) > 0);
		TestTrue(TEXT("planters"), Count(After, TEXT("planter")) > 0);
		// Two sides of 460 m: a piece every 50 m of a side, at the least.
		TestTrue(*FString::Printf(TEXT("a street's worth: %d pieces"), After.Num()), After.Num() >= 18);
	}
	else AddWarning(TEXT("the CARLA art is not in this checkout: only the code-built kinds are checked"));
	TestTrue(TEXT("more than the old rule stood"), After.Num() > Before.Num());

	// Where they stand on the avenue: behind the kerb, 1.2 m left to walk, off the corner, out of the towers.
	int32 InKerb = 0, NoWay = 0, AtCorner = 0;
	for (const FPiece& Q : After)
	{
		const double Off = FMath::Abs(Q.P.Y - 0.5 * SideM), FromCross = FMath::Abs(Q.P.X - 0.5 * SideM);
		if (Off > 13.0 || FromCross < 4.5) continue; // not the avenue's
		AtCorner += FromCross < 4.5 + 5.9;
		InKerb += Off - 0.5 * Q.DepthM < 7.0 + OsdsRoadSection::GutterM + OsdsRoadSection::CurbBatterM + 0.4;
		const bool bAgainstWall = Q.Kind == TEXT("planter");
		const double WayM = bAgainstWall ? Off - 0.5 * Q.DepthM - (7.0 + OsdsRoadSection::GutterM + OsdsRoadSection::CurbBatterM) : 13.0 - Off - 0.5 * Q.DepthM;
		if (FromCross > 20.0) NoWay += WayM < 1.15;
	}
	TestEqual(TEXT("none in the kerb's 0.46 m"), InKerb, 0);
	TestEqual(TEXT("1.2 m to walk past each"), NoWay, 0);
	TestEqual(TEXT("none within 6 m of the cross street"), AtCorner, 0);
	TestEqual(TEXT("none in a road or a building"), Misplaced(Data, *B), 0);

	// The density knob holds them, and a rack on the map ends the rule's racks.
	Density->Set(0.25f, ECVF_SetByCode);
	TestTrue(TEXT("a quarter of the density: fewer"), Look(*OsdsTileBuilder::Build(Data, SideM)).Num() < After.Num());
	Density->Set(1.0f, ECVF_SetByCode);
	Data.StreetItems.Add({ FVector2d(60.0, 259.5) / SideM, FName(TEXT("bicycle_parking")) });
	const TSharedRef<FOsdsTileBuild> Mapped = OsdsTileBuilder::Build(Data, SideM);
	TestEqual(TEXT("the mapped rack"), CountOf(*Mapped, TEXT("bicycle_parking"), true), 1);
	TestEqual(TEXT("and none by rule beside it"), CountOf(*Mapped, TEXT("bicycle_parking"), false), 0);
	return true;
}

#endif

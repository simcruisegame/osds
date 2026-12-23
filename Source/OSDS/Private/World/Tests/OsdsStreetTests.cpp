// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Dom/JsonObject.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "../OsdsMedians.h"
#include "Knowledge/OsdsRoadsideData.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsStreetProps.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"
#include "World/OsdsTraffic.h"
#include "World/OsdsTrees.h"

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
	 * bBackRow: a second row of towers behind the first. One row alone is 12-17 outlines in a 250 m square, and the road
	 * network's town rule (15, OsdsRoadNetwork) then gives a kerb to the avenue's ends only. The downtown fixtures in
	 * lab/fixtures have 27 (Chicago), 44 (Seattle) and 51 (San Francisco) in the middle; two rows are 24-33.
	 * WallM: from the avenue's paved edge to the walls.
	 */
	FOsdsTileData Downtown(bool bBackRow = false, double WallM = 6.0)
	{
		const double Back = WallM - 6.0;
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
			AddBuilding(Data, X0, 263.0 + Back, X0 + 29.0, 293.0 + Back, 40.0, TEXT("commercial"));
			AddBuilding(Data, X0, 207.0 - Back, X0 + 29.0, 237.0 - Back, 40.0, TEXT("commercial"));
			if (!bBackRow) continue;
			AddBuilding(Data, X0, 303.0 + Back, X0 + 29.0, 333.0 + Back, 40.0, TEXT("commercial"));
			AddBuilding(Data, X0, 167.0 - Back, X0 + 29.0, 197.0 - Back, 40.0, TEXT("commercial"));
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
	OsdsTileData::Parse(TEXT("{\"id\":[16816,24357],\"grid\":1,\"h\":[1,1,1,1],\"roads\":[],\"street_items\":[[[0.25,0.5],\"post_box\"],[[0.1,0.2],\"\"],[\"bad\",\"bollard\"]]}"), Parsed, Error);
	TestTrue(TEXT("the tile is read"), Error.IsEmpty());
	if (TestEqual(TEXT("one good row of three"), Parsed.StreetItems.Num(), 1)) TestEqual(TEXT("its kind"), Parsed.StreetItems[0].Kind, FName(TEXT("post_box")));

	FOsdsTileData Data = Downtown();
	auto Add = [&Data](double X, double Y, const TCHAR* Kind) { Data.StreetItems.Add({ FVector2d(X, Y) / SideM, FName(Kind) }); };
	Add(60.0, 259.5, TEXT("waste_basket"));
	Add(80.0, 259.5, TEXT("bicycle_parking"));
	Add(80.6, 259.5, TEXT("bicycle_parking"));  // the same rack drawn twice
	Add(120.0, 256.0, TEXT("bus_stop"));        // in the road: it goes behind the kerb
	Add(123.0, 256.0, TEXT("bus_stop"));        // the next route's sign at the same stop
	Add(150.0, 259.5, TEXT("post_box"));
	Add(110.0, 280.0, TEXT("bollard"));         // inside a tower (x 103-132), far from any road
	Add(101.0, 280.0, TEXT("bollard"));         // in the 4 m alley beside it: that one stands
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
	TestEqual(TEXT("the bin"), CountOf(*B, TEXT("waste_basket"), true), 1);
	TestEqual(TEXT("one rack of the pair"), CountOf(*B, TEXT("bicycle_parking"), true), 1);
	TestEqual(TEXT("one stop for two routes"), CountOf(*B, TEXT("bus_stop"), true), 1);
	TestEqual(TEXT("the post box"), CountOf(*B, TEXT("post_box"), true), 1);
	TestEqual(TEXT("the alley's bollard, and none in a tower"), CountOf(*B, TEXT("bollard"), true), 1);
	TestEqual(TEXT("nothing in a road or a building"), Misplaced(Data, *B), 0);

	// Far from a road, the ground under something raised is open (54 of the 141 rows of lab/fixtures/downtown-seattle.json
	// start over 2 m up); a part that starts lower is a wall to a bollard.
	auto AddPart = [&Data](double X0, double Y0, double X1, double Y1, double FromM, double ToM)
	{
		AddBuilding(Data, X0, Y0, X1, Y1, ToM, TEXT("commercial"));
		Data.Buildings.Last().MinHeightM = FromM;
	};
	AddPart(100.0, 320.0, 130.0, 340.0, 5.0, 12.0);
	AddPart(150.0, 320.0, 180.0, 340.0, 1.0, 12.0);
	AddPart(103.0, 263.0, 132.0, 293.0, 40.0, 60.0);  // the upper part of the tower with the bollard in it
	AddBuilding(Data, 100.0, 380.0, 130.0, 390.0, 5.0);
	Data.FuelStations.Add(FVector2d(115.0, 385.0) / SideM);
	Add(115.0, 330.0, TEXT("bollard"));
	Add(165.0, 330.0, TEXT("bollard"));
	Add(104.0, 383.0, TEXT("bollard"));
	const TSharedRef<FOsdsTileBuild> Raised = OsdsTileBuilder::Build(Data, SideM);
	auto Stands = [&Raised](double X, double Y)
	{
		return Raised->StreetPieces.ContainsByPredicate([X, Y](const FOsdsStreetPiece& Q) { return Q.Kind == TEXT("bollard") && FVector2d::Distance(Q.P, FVector2d(X, Y)) < 0.5; });
	};
	TestEqual(TEXT("the fuel station has its canopy"), Raised->FuelCanopies, 1);
	TestTrue(TEXT("a bollard under a part that starts 5 m up stands"), Stands(115.0, 330.0));
	TestTrue(TEXT("and one under a fuel canopy"), Stands(104.0, 383.0));
	TestFalse(TEXT("none in a part that starts 1 m up"), Stands(165.0, 330.0));
	TestFalse(TEXT("none in the tower, whatever is on top of it"), Stands(110.0, 280.0));
	TestTrue(TEXT("the alley's still stands"), Stands(101.0, 280.0));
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

	struct FPiece { FString Kind; FVector2d P; double DepthM; bool bAgainstWall = false; };
	auto Look = [](const FOsdsTileBuild& B)
	{
		TArray<FPiece> Out;
		const TArray<FOsdsCarlaEntry>& All = OsdsCarlaCatalog::Entries();
		for (const FOsdsPropInstance& I : B.PropInstances)
		{
			const FOsdsCarlaEntry& E = All[I.Entry];
			if ((E.Where != TEXT("sidewalk") && E.Where != TEXT("frontage")) || E.Kind == TEXT("litter") || E.Kind == TEXT("kerb_bags")) continue;
			Out.Add({ E.Kind, FVector2d(I.LocationCm.X, I.LocationCm.Y) * 0.01, E.DepthM > 0.0 ? E.DepthM : 2.0 * E.RadiusM, E.Where == TEXT("frontage") });
		}
		for (const FOsdsStreetPiece& Q : B.StreetPieces)
		{
			if (Q.bMapped || Q.Kind == TEXT("fire_hydrant") || Q.Kind == TEXT("driveway")) continue;
			Out.Add({ Q.Kind.ToString(), Q.P, 0.6 });
		}
		return Out;
	};
	auto Count = [](const TArray<FPiece>& Of, const TCHAR* Kind) { int32 N = 0; for (const FPiece& Q : Of) N += Q.Kind == Kind; return N; };

	FOsdsTileData Data = Downtown(true);
	Density->Set(1.0f, ECVF_SetByCode);
	Switch->Set(0, ECVF_SetByCode);
	const TArray<FPiece> Before = Look(*OsdsTileBuilder::Build(Data, SideM));
	Switch->Set(1, ECVF_SetByCode);
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
	const TArray<FPiece> After = Look(*B);
	AddInfo(FString::Printf(TEXT("a downtown tile: %d upright pieces by the old rule, %d now (%d racks, %d bins, %d benches, %d planters)"), Before.Num(), After.Num(),
		Count(After, TEXT("bicycle_parking")), Count(After, TEXT("sidewalk_bin")), Count(After, TEXT("sidewalk_bench")), Count(After, TEXT("planter"))));

	bool bSeamWalk = false;
	double KerbM = 0.0;
	for (const FOsdsRibbon& R : B->Roads.Ribbons)
	{
		if (R.Name != TEXT("Test Avenue")) continue;
		for (int32 Side = 0; Side < 2; ++Side) for (int32 k = 0; k + 1 < R.St.Num(); ++k)
		{
			if (R.Sides[Side].Edge[k] == EOsdsRoadEdge::Kerb && R.Sides[Side].Edge[k + 1] == EOsdsRoadEdge::Kerb) KerbM += R.St[k + 1].S - R.St[k].S;
		}
		for (int32 k = 0; k < R.St.Num(); ++k) bSeamWalk |= R.Sides[0].Edge[k] == EOsdsRoadEdge::Kerb && FMath::IsNearlyEqual(R.Sides[0].SidewalkM[k], 1.75f, 0.1f);
	}
	TestTrue(TEXT("the avenue has the tile edge's narrow drawn walk (the case under test)"), bSeamWalk);
	// Without a kerb there is no walk to dress: the count below means nothing on a street that has none.
	TestTrue(*FString::Printf(TEXT("a kerb along most of the avenue's two sides of 500 m: %.0f m"), KerbM), KerbM > 800.0);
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
	int32 InKerb = 0, NoWay = 0, AtCorner = 0, InRoad = 0, InWall = 0;
	for (const FPiece& Q : After)
	{
		// Every piece, the models too (Misplaced sees only StreetPieces), and before the avenue's own are picked out.
		FOsdsRoadHit Hit;
		InRoad += B->Roads.FindCarriageway(Q.P, Hit);
		InWall += OsdsTileDetail::IsInsideBuilding(Data, SideM, Q.P);
		const double Off = FMath::Abs(Q.P.Y - 0.5 * SideM), FromCross = FMath::Abs(Q.P.X - 0.5 * SideM);
		if (Off > 13.0 || FromCross < 4.5) continue; // not the avenue's
		AtCorner += FromCross < 4.5 + 5.9;
		InKerb += Off - 0.5 * Q.DepthM < 7.0 + OsdsRoadSection::GutterM + OsdsRoadSection::CurbBatterM + 0.4;
		const double WayM = Q.bAgainstWall ? Off - 0.5 * Q.DepthM - (7.0 + OsdsRoadSection::GutterM + OsdsRoadSection::CurbBatterM) : 13.0 - Off - 0.5 * Q.DepthM;
		if (FromCross > 20.0) NoWay += WayM < 1.15;
	}
	TestEqual(TEXT("no piece of any kind in a road"), InRoad, 0);
	TestEqual(TEXT("no piece of any kind inside a tower"), InWall, 0);
	TestEqual(TEXT("none in the kerb's 0.46 m"), InKerb, 0);
	TestEqual(TEXT("1.2 m to walk past each"), NoWay, 0);
	TestEqual(TEXT("none within 6 m of the cross street"), AtCorner, 0);
	TestEqual(TEXT("no mapped or built piece in a road or a building"), Misplaced(Data, *B), 0);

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

// More of the street (4.4, data/knowledge/assets/more.json): "I didn't see a lot of assets" after a drive in Chicago. The same downtown
// with the switch off and on: more pieces and more kinds, none of them in a road, a tower or a doorway's way.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetMoreTest, "OSDS.World.Streets.MoreAssets", OsdsStreetTest::Flags)
bool FOsdsStreetMoreTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	if (OsdsCarlaCatalog::MapEntries() == 0) { AddWarning(TEXT("the CARLA art is not in this checkout: not checked")); return true; }
	IConsoleVariable* More = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.AssetDressing.More"));
	IConsoleVariable* Density = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.AssetDressingScale"));
	if (!TestNotNull(TEXT("the switch"), More) || !TestNotNull(TEXT("the density knob"), Density)) return false;
	const int32 Was = More->GetInt();
	const float WasDensity = Density->GetFloat();
	ON_SCOPE_EXIT { More->Set(Was, ECVF_SetByCode); Density->Set(WasDensity, ECVF_SetByCode); };
	Density->Set(2.0f, ECVF_SetByCode);
	OsdsStreetProps::Warm(); // the planters, tables and cans of ours stand only once their models are checked
	ON_SCOPE_EXIT { OsdsStreetProps::ResetForTests(); };
	const TArray<FOsdsCarlaEntry>& All = OsdsCarlaCatalog::Entries();

	auto Look = [&](const FOsdsTileData& Data, const TCHAR* What)
	{
		TSet<FString> Kinds;
		int32 Of44 = 0, InRoad = 0, InWall = 0, Apart = 0;
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
		TMap<int32, FVector2d> Last;
		for (const FOsdsPropInstance& I : B->PropInstances)
		{
			const FOsdsCarlaEntry& E = All[I.Entry];
			if (!E.bMore) continue;
			++Of44;
			Kinds.Add(E.Kind);
			const FVector2d P = FVector2d(I.LocationCm.X, I.LocationCm.Y) * 0.01;
			FOsdsRoadHit Hit;
			InRoad += B->Roads.FindCarriageway(P, Hit);
			InWall += OsdsTileDetail::IsInsideBuilding(Data, SideM, P);
			// The pieces of a row come one after another: never one inside the next.
			if (const FVector2d* Before = Last.Find(I.Entry); Before && E.RowGapM >= 0.0) Apart += FVector2d::Distance(*Before, P) < 2.0 * E.RadiusM;
			Last.Add(I.Entry, P);
		}
		TestEqual(FString::Printf(TEXT("%s: none in a road"), What), InRoad, 0);
		TestEqual(FString::Printf(TEXT("%s: none in a building"), What), InWall, 0);
		TestEqual(FString::Printf(TEXT("%s: none in another of its row"), What), Apart, 0);
		AddInfo(FString::Printf(TEXT("%s: %d new pieces, %d kinds (%s)"), What, Of44, Kinds.Num(), *FString::Join(Kinds.Array(), TEXT(", "))));
		return TPair<int32, int32>(Of44, Kinds.Num());
	};

	const FOsdsTileData City = Downtown(true, 8.0);
	More->Set(0, ECVF_SetByCode);
	TestEqual(TEXT("0: the streets of 4.3"), Look(City, TEXT("downtown, off")).Key, 0);
	More->Set(1, ECVF_SetByCode);
	const TPair<int32, int32> On = Look(City, TEXT("downtown"));
	// Two sides of 460 m at twice the density: rows of bollards, blocks and scaffolds.
	TestTrue(*FString::Printf(TEXT("1: more of them (%d)"), On.Key), On.Key >= 6);
	TestTrue(*FString::Printf(TEXT("of more than one kind (%d)"), On.Value), On.Value >= 2);
	return true;
}

// The new things of a suburb stand on open ground: none in a car park, none on a home's driveway, with a kerb and without. At the
// density the game ships with a street gets more than it had.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetMoreOpenGroundTest, "OSDS.World.Streets.MoreAssetsOpenGround", OsdsStreetTest::Flags)
bool FOsdsStreetMoreOpenGroundTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	if (OsdsCarlaCatalog::MapEntries() == 0) { AddWarning(TEXT("the CARLA art is not in this checkout: not checked")); return true; }
	IConsoleVariable* More = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.AssetDressing.More"));
	IConsoleVariable* Density = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.AssetDressingScale"));
	if (!TestNotNull(TEXT("the switch"), More) || !TestNotNull(TEXT("the density knob"), Density)) return false;
	const int32 Was = More->GetInt();
	const float WasDensity = Density->GetFloat();
	ON_SCOPE_EXIT { More->Set(Was, ECVF_SetByCode); Density->Set(WasDensity, ECVF_SetByCode); };
	OsdsStreetProps::Warm();
	ON_SCOPE_EXIT { OsdsStreetProps::ResetForTests(); };
	const TArray<FOsdsCarlaEntry>& All = OsdsCarlaCatalog::Entries();

	auto Tile = [](int32 X)
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(X, 24400); // west of Chicago, outside the place graph's dense core
		Data.Grid = 4;
		Data.Heights.Init(200.0f, 25);
		return Data;
	};
	auto Street = [](FOsdsTileData& Data, double Y, double WidthM)
	{
		FOsdsRoadRow& Road = Data.Roads.AddDefaulted_GetRef();
		Road.Class = TEXT("tertiary"); Road.Name = FString::Printf(TEXT("Test Street %d"), static_cast<int32>(Y)); Road.WidthM = WidthM;
		Road.Points = { { 0.0, Y / SideM }, { 1.0, Y / SideM } };
	};

	// Three streets with mapped sidewalks and homes 15 m apart; the south side of the last one is a car park from the walk on.
	FOsdsTileData Suburb = Tile(16700);
	const FBox2d Lot(FVector2d(10.0, 383.0), FVector2d(490.0, 420.0));
	for (const double Y : { 125.0, 250.0, 375.0 })
	{
		Street(Suburb, Y, 11.0);
		for (const double Off : { -7.0, 7.0 })
		{
			FOsdsPathRow& Walk = Suburb.Pedestrian.AddDefaulted_GetRef();
			Walk.Kind = TEXT("sidewalk"); Walk.WidthM = 1.8; Walk.Points = { { 0.0, (Y + Off) / SideM }, { 1.0, (Y + Off) / SideM } };
		}
		for (int32 k = 0; k < 33; ++k)
		{
			const double X0 = 3.0 + 15.0 * k;
			AddBuilding(Suburb, X0, Y - 26.0, X0 + 12.0, Y - 16.0, 6.0, TEXT("house"));
			if (Y < 375.0) AddBuilding(Suburb, X0, Y + 16.0, X0 + 12.0, Y + 26.0, 6.0, TEXT("house"));
		}
	}
	FOsdsLandPolygon& Land = Suburb.Land.AddDefaulted_GetRef();
	Land.Layer = TEXT("parking");
	Land.Rings.AddDefaulted_GetRef() = { Lot.Min / SideM, FVector2d(Lot.Max.X, Lot.Min.Y) / SideM, Lot.Max / SideM, FVector2d(Lot.Min.X, Lot.Max.Y) / SideM };

	struct FSeen { int32 New = 0, Placed = 0, InLot = 0, OnDrive = 0, InRoad = 0, Drives = 0; };
	auto Look = [&](const FOsdsTileData& Data, bool bLot)
	{
		FSeen Out;
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
		Out.Drives = B->Drives.Num();
		for (const FOsdsPropInstance& I : B->PropInstances)
		{
			const FOsdsCarlaEntry& E = All[I.Entry];
			Out.Placed += !E.Where.IsEmpty();
			if (!E.bMore) continue;
			++Out.New;
			const FVector2d P = FVector2d(I.LocationCm.X, I.LocationCm.Y) * 0.01;
			FOsdsRoadHit Hit;
			Out.InRoad += B->Roads.FindCarriageway(P, Hit);
			Out.InLot += bLot && Lot.IsInside(P);
			Out.OnDrive += B->Drives.ContainsByPredicate([&](const FOsdsOpenOutline& D) { return D.DistanceM(P) < E.RadiusM; });
		}
		return Out;
	};

	Density->Set(1.0f, ECVF_SetByCode);
	const FOsdsTileData City = Downtown(true, 8.0);
	FSeen Suburbs[2];
	for (const int32 On : { 0, 1 })
	{
		More->Set(On, ECVF_SetByCode);
		Suburbs[On] = Look(Suburb, true);
		const FSeen Town = Look(City, false);
		AddInfo(FString::Printf(TEXT("switch %d, density 1: the suburb has %d placed models, %d of them new; downtown %d, %d new"), On, Suburbs[On].Placed, Suburbs[On].New, Town.Placed, Town.New));
	}
	TestEqual(TEXT("0: none of the new ones"), Suburbs[0].New, 0);
	TestTrue(*FString::Printf(TEXT("1: a suburb gets them at the game's own density (%d)"), Suburbs[1].New), Suburbs[1].New >= 10);
	TestTrue(*FString::Printf(TEXT("homes with drives (%d)"), Suburbs[1].Drives), Suburbs[1].Drives > 50);

	// Twice the density, so a rule that forgets the car park or the drives cannot pass by luck.
	Density->Set(2.0f, ECVF_SetByCode);
	const FSeen Dense = Look(Suburb, true);
	TestEqual(TEXT("none in the car park behind the walk"), Dense.InLot + Suburbs[1].InLot, 0);
	TestEqual(TEXT("none on a drive behind the walk"), Dense.OnDrive + Suburbs[1].OnDrive, 0);
	TestEqual(TEXT("none in a road"), Dense.InRoad + Suburbs[1].InRoad, 0);

	// A road with a gravel shoulder in a built-up area and few enough homes to keep it (under 15 in 250 m): their drives cross the verge.
	FSeen Verge;
	for (int32 t = 0; t < 6; ++t)
	{
		FOsdsTileData Data = Tile(16710 + 3 * t);
		Data.Around.Buildings = 100.0; Data.Around.BuiltShare = 0.1; Data.Around.StreetsKm = 6.0;
		Street(Data, 250.0, 9.0);
		for (int32 k = 0; k < 20; ++k) AddBuilding(Data, 8.0 + 24.0 * k, 266.0, 20.0 + 24.0 * k, 276.0, 6.0, TEXT("house"));
		const FSeen S = Look(Data, false);
		Verge.New += S.New; Verge.OnDrive += S.OnDrive; Verge.InRoad += S.InRoad; Verge.Drives += S.Drives;
	}
	AddInfo(FString::Printf(TEXT("six unkerbed roads: %d new things, %d drives"), Verge.New, Verge.Drives));
	TestTrue(TEXT("things on the verges, and drives across them"), Verge.New >= 6 && Verge.Drives >= 60);
	TestEqual(TEXT("none on a drive across a verge"), Verge.OnDrive, 0);
	TestEqual(TEXT("none in the unkerbed road"), Verge.InRoad, 0);
	return true;
}

// OpenStreetMap's walls were fetched with every tile and never drawn. They stand as closed runs of panels beside the road.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetWallsTest, "OSDS.World.Streets.MappedWalls", OsdsStreetTest::Flags)
bool FOsdsStreetWallsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	if (OsdsCarlaCatalog::MapEntries() == 0) { AddWarning(TEXT("the CARLA art is not in this checkout: not checked")); return true; }
	IConsoleVariable* More = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.AssetDressing.More"));
	if (!TestNotNull(TEXT("the switch"), More)) return false;
	const int32 Was = More->GetInt();
	FOsdsTileData Data;
	Data.Id = FIntPoint(12289, 26187); // a tile no other test stores a roadside for
	Data.Grid = 4;
	Data.Heights.Init(300.0f, 25);
	FOsdsRoadRow& Road = Data.Roads.AddDefaulted_GetRef();
	Road.Class = TEXT("secondary"); Road.Name = TEXT("Test Road"); Road.WidthM = 8.0; Road.Points = { { 0.02, 0.5 }, { 0.98, 0.5 } };
	FOsdsRoadside Side;
	FOsdsRoadsideWay& Way = Side.Barriers.AddDefaulted_GetRef();
	Way.Id = 1;
	Way.Kind = TEXT("wall");
	for (const double X : { 0.2, 0.6 })
	{
		double Lon = 0.0, Lat = 0.0;
		OsdsGeo::TileToLonLat(FVector2d(Data.Id.X + X, Data.Id.Y + 0.5 + 16.0 / SideM), Lon, Lat);
		Way.LonLat.Emplace(Lon, Lat);
	}
	OsdsRoadsideData::Store(Data.Id, Side, false);
	ON_SCOPE_EXIT { More->Set(Was, ECVF_SetByCode); OsdsRoadsideData::Store(Data.Id, FOsdsRoadside(), false); };

	auto Panels = [&]()
	{
		TArray<double> At;
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
		for (const FOsdsPropInstance& I : B->PropInstances)
		{
			const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[I.Entry];
			if (E.Where != TEXT("wall_line")) continue;
			const double Half = 0.5 * E.LengthM * I.Scale;
			At.Add(I.LocationCm.X * 0.01 - Half);
			At.Add(I.LocationCm.X * 0.01 + Half);
			TestTrue(TEXT("on the mapped line"), FMath::Abs(I.LocationCm.Y * 0.01 - 266.0) < 0.2);
		}
		At.Sort();
		return At;
	};
	More->Set(0, ECVF_SetByCode);
	TestEqual(TEXT("0: no walls, as in 4.3"), Panels().Num(), 0);
	More->Set(1, ECVF_SetByCode);
	const TArray<double> Ends = Panels();
	if (!TestTrue(TEXT("1: the wall stands"), Ends.Num() >= 4)) return false;
	TestNearlyEqual(TEXT("from the map's start"), Ends[0], 100.0, 0.3);
	TestNearlyEqual(TEXT("to its end"), Ends.Last(), 300.0, 0.3);
	double Gap = 0.0;
	for (int32 i = 1; i + 1 < Ends.Num(); i += 2) Gap = FMath::Max(Gap, Ends[i + 1] - Ends[i]);
	TestTrue(*FString::Printf(TEXT("closed: the widest gap %.2f m"), Gap), Gap < 0.05);

	// A wall that runs on into the next tile comes to within 2 m of the edge: its last panel there was refused whole.
	OsdsGeo::TileToLonLat(FVector2d(Data.Id.X + 1.1, Data.Id.Y + 0.5 + 16.0 / SideM), Side.Barriers[0].LonLat[1].X, Side.Barriers[0].LonLat[1].Y);
	OsdsRoadsideData::Store(Data.Id, Side, false);
	const TArray<double> Over = Panels();
	if (TestTrue(TEXT("the longer wall stands"), Over.Num() >= 4)) TestTrue(*FString::Printf(TEXT("to the tile's edge (%.1f of 500 m)"), Over.Last()), Over.Last() > 498.0);
	return true;
}

// A planter belongs against the shop. On a walk wider than the 8 m a kerbside piece is looked for, it stood where the look
// ended, out in the middle of the walk (Michigan Avenue, 2026-12-21); and where there was no wall at all it stood too.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetFrontageTest, "OSDS.World.Streets.PlantersAtTheWall", OsdsStreetTest::Flags)
bool FOsdsStreetFrontageTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	if (OsdsCarlaCatalog::MapEntries() == 0) { AddWarning(TEXT("the CARLA art is not in this checkout: the planters are not checked")); return true; }
	IConsoleVariable* Density = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.AssetDressingScale"));
	if (!TestNotNull(TEXT("the density knob"), Density)) return false;
	const float WasDensity = Density->GetFloat();
	ON_SCOPE_EXIT { Density->Set(WasDensity, ECVF_SetByCode); };
	Density->Set(2.0f, ECVF_SetByCode);

	constexpr double WallM = 10.0;
	FOsdsTileData Data = Downtown(true, WallM);
	// One tower of the north side away: its lot, x 103-132 m, is open to the walk.
	const int32 Lot = Data.Buildings.IndexOfByPredicate([](const FOsdsBuildingRow& Row) { return FVector2d::Distance(Row.Ring[0] * SideM, FVector2d(103.0, 267.0)) < 0.1; });
	if (!TestTrue(TEXT("the lot's tower"), Lot != INDEX_NONE)) return false;
	Data.Buildings.RemoveAt(Lot);
	Data.BuildingCentres.RemoveAt(Lot);
	Data.BuildingFootprints.RemoveAt(Lot);
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
	int32 Planters = 0, InLot = 0;
	double Farthest = 0.0;
	for (const FOsdsPropInstance& I : B->PropInstances)
	{
		if (OsdsCarlaCatalog::Entries()[I.Entry].Kind != TEXT("planter")) continue;
		const FVector2d P = FVector2d(I.LocationCm.X, I.LocationCm.Y) * 0.01;
		const double ToWall = 7.0 + WallM - FMath::Abs(P.Y - 0.5 * SideM);
		if (ToWall < 0.0 || FMath::Abs(P.X - 0.5 * SideM) < 40.0) continue; // the avenue's only
		++Planters;
		Farthest = FMath::Max(Farthest, ToWall);
		InLot += P.Y > 250.0 && P.X > 105.0 && P.X < 130.0;
	}
	TestTrue(TEXT("planters on the avenue"), Planters > 0);
	// 0.2 m off the wall, half a planter's 1 m, and the 0.25 m step of the look.
	TestTrue(*FString::Printf(TEXT("%d planters, the farthest one's middle %.2f m from its wall"), Planters, Farthest), Farthest < 1.2);
	TestEqual(TEXT("none before the open lot"), InLot, 0);
	return true;
}

// #271, the boxes in front of the towers: bus shelters and subway stairs are outlines on the map and stood as small concrete
// buildings. The Chicago fixture's outlines with OpenStreetMap's own points for them (street_items, read off the same tile).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetBoxesTest, "OSDS.World.Streets.NoBoxes", OsdsStreetTest::Flags)
bool FOsdsStreetBoxesTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.StreetBoxes"));
	if (!TestNotNull(TEXT("the switch"), Switch)) return false;
	const int32 Was = Switch->GetInt();
	ON_SCOPE_EXIT { Switch->Set(Was, ECVF_SetByCode); };
	// Wall corners standing on an outline, where it is mapped.
	auto WallsOn = [](const FOsdsTileBuild& B, const FOsdsOpenOutline& O)
	{
		const FOsdsMeshData& Mesh = B.Layer(EOsdsTileLayer::Building);
		const FVector2d Left(-O.Along.Y, O.Along.X);
		int32 N = 0;
		for (int32 i = 0; i < Mesh.Positions.Num(); ++i)
		{
			const float Kind = FMath::RoundToFloat(Mesh.UV1[i].X);
			if (Kind != OsdsSurfaceKind::Wall && Kind != OsdsSurfaceKind::WallFront) continue;
			const FVector2d D = FVector2d(Mesh.Positions[i].X, Mesh.Positions[i].Y) * 0.01 - (O.C - O.MovedM);
			N += FMath::Abs(FVector2d::DotProduct(D, O.Along)) < 0.5 * O.LengthM + 0.05 && FMath::Abs(FVector2d::DotProduct(D, Left)) < 0.5 * O.WidthM + 0.05;
		}
		return N;
	};

	FOsdsTileData Chicago;
	FString Error;
	if (!OsdsTileData::LoadFile(FPaths::ProjectDir() / TEXT("lab/fixtures/downtown-chicago.json"), Chicago, Error)) { AddError(Error); return false; }
	const double Side = OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Chicago.Id.Y));
	for (const FVector2d& U : { FVector2d(0.2373, 0.66699), FVector2d(0.21777, 0.66699), FVector2d(0.41797, 0.5957), FVector2d(0.5127, 0.85547), FVector2d(0.56445, 0.39453) })
	{
		Chicago.StreetItems.Add({ U, FName(TEXT("shelter")) });
	}
	for (const FVector2d& U : { FVector2d(0.3916, 0.37695), FVector2d(0.41895, 0.38477), FVector2d(0.11621, 0.79883), FVector2d(0.15137, 0.72559) })
	{
		Chicago.StreetItems.Add({ U, FName(TEXT("subway_entrance")) });
	}
	Switch->Set(0, ECVF_SetByCode);
	const TSharedRef<FOsdsTileBuild> Before = OsdsTileBuilder::Build(Chicago, Side);
	Switch->Set(1, ECVF_SetByCode);
	const TSharedRef<FOsdsTileBuild> After = OsdsTileBuilder::Build(Chicago, Side);
	TestEqual(TEXT("switch off: every outline is a building"), Before->OpenOutlines.Num(), 0);
	int32 Shelters = 0, Stairs = 0, BoxesBefore = 0, BoxesAfter = 0;
	for (const FOsdsOpenOutline& O : After->OpenOutlines)
	{
		Shelters += O.Kind == TEXT("shelter");
		Stairs += O.Kind == TEXT("subway_entrance");
		BoxesBefore += WallsOn(*Before, O) > 0;
		BoxesAfter += WallsOn(*After, O) > 0;
	}
	AddInfo(FString::Printf(TEXT("Chicago: %d shelters, %d subway stairs; walled boxes there %d before, %d now"), Shelters, Stairs, BoxesBefore, BoxesAfter));
	int32 InRoad = 0;
	for (const FOsdsOpenOutline& O : After->OpenOutlines)
	{
		TArray<FVector2d> Points = O.Corners();
		Points.Add(O.C);
		FOsdsRoadHit Hit;
		for (const FVector2d& P : Points) InRoad += !O.Kind.IsNone() && After->Roads.FindCarriageway(P, Hit);
	}
	TestEqual(TEXT("no shelter or stair in a road"), InRoad, 0);
	// The walls by cell say what the scan of every row says (no outline is left out of this build).
	{
		const OsdsTileDetail::FContext X{ Chicago, *Before, Side };
		const OsdsTileDetail::FStandingWalls Walls(X);
		int32 In = 0, Differ = 0;
		for (int32 y = 0; y < 60; ++y) for (int32 x = 0; x < 60; ++x)
		{
			const FVector2d P((x + 0.37) / 60.0 * Side, (y + 0.61) / 60.0 * Side);
			const bool bIn = OsdsTileDetail::IsInsideBuilding(Chicago, Side, P);
			In += bIn;
			Differ += bIn != Walls.Contains(P);
		}
		TestTrue(TEXT("points inside buildings"), In > 100);
		TestEqual(TEXT("the same answer by cell"), Differ, 0);
	}
	TestEqual(TEXT("the five shelters"), Shelters, 5);
	TestTrue(TEXT("the four stairs"), Stairs >= 4);
	TestTrue(TEXT("they were walled boxes"), BoxesBefore >= 9);
	TestTrue(TEXT("no walls there now, but for two that touch a building's own"), BoxesAfter <= 2);
	TestEqual(TEXT("the shelters are drawn"), CountOf(*After, TEXT("shelter"), true), Shelters);
	TestEqual(TEXT("the stairs are drawn"), CountOf(*After, TEXT("subway_entrance"), true), Stairs);

	// No point on the map: only the narrow, free-standing, unmarked outline by the kerb is left out.
	FOsdsTileData Data = Downtown();
	const int32 Narrow = Data.Buildings.Num();
	AddBuilding(Data, 40.0, 259.4, 48.0, 262.0, 5.0);                       // 2.6 m wide, 1 m clear of the tower: the box beside the car
	AddBuilding(Data, 70.0, 296.0, 78.0, 298.6, 5.0);                       // as narrow, behind the towers: far from any road
	AddBuilding(Data, 106.0, 237.0, 114.0, 239.6, 5.0);                     // against a tower: a lobby
	AddBuilding(Data, 140.0, 259.4, 148.0, 262.0, 5.0, TEXT("retail"));     // a kiosk by its mapped use
	AddBuilding(Data, 170.0, 259.4, 178.0, 262.0, 4.0);                     // its height is known
	const TSharedRef<FOsdsTileBuild> Street = OsdsTileBuilder::Build(Data, SideM);
	if (TestEqual(TEXT("one of five is left out"), Street->OpenOutlines.Num(), 1))
	{
		TestEqual(TEXT("the narrow one by the kerb"), Street->OpenOutlines[0].Building, Narrow);
		TestTrue(TEXT("and nothing stands for it"), Street->OpenOutlines[0].Kind.IsNone() && WallsOn(*Street, Street->OpenOutlines[0]) == 0);
	}
	return true;
}

// A shelter never stands in the road, has its stop's pole beside it, and is drawn once.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetSheltersTest, "OSDS.World.Streets.Shelters", OsdsStreetTest::Flags)
bool FOsdsStreetSheltersTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	FOsdsTileData Data = Downtown();
	auto Add = [&Data](double X, double Y, const TCHAR* Kind) { Data.StreetItems.Add({ FVector2d(X, Y) / SideM, FName(Kind) }); };
	auto Outline = [&Data](double X0, double Y0, double X1, double Y1) { AddBuilding(Data, X0, Y0, X1, Y1, 5.0); return Data.Buildings.Num() - 1; };
	// The avenue's paved edge is at y = 257.
	const int32 InAvenue = Outline(40.0, 248.9, 44.0, 250.6);  // its middle on the centre line
	Add(42.0, 249.7, TEXT("shelter"));
	const int32 InLane = Outline(100.0, 255.2, 104.0, 256.8);  // the avenue drawn wider than it is: all of it in the near lane
	Add(102.0, 256.0, TEXT("shelter"));
	const int32 Pole = Outline(200.0, 258.6, 204.0, 260.2);    // the pole 2.5 m from the shelter's middle
	Add(202.0, 259.4, TEXT("shelter"));
	Add(204.5, 259.4, TEXT("bus_stop"));
	const int32 Outside = Outline(300.0, 258.6, 304.0, 260.2); // its point 0.3 m outside it, the stop 7 m along
	Add(302.0, 258.3, TEXT("shelter"));
	Add(309.0, 259.4, TEXT("bus_stop"));
	const int32 Within = Outline(350.0, 258.6, 354.0, 260.2);  // the stop mapped in the shelter
	Add(352.0, 259.4, TEXT("shelter"));
	Add(352.0, 259.4, TEXT("bus_stop"));
	Add(400.0, 259.4, TEXT("bus_stop"));                       // no outline: the stop draws the shelter
	Add(403.0, 259.4, TEXT("shelter"));
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
	auto Of = [&B](int32 Row) { return B->OpenOutlines.FindByPredicate([Row](const FOsdsOpenOutline& O) { return O.Building == Row; }); };

	const FOsdsOpenOutline* Middle = Of(InAvenue);
	if (TestNotNull(TEXT("the outline in the avenue is known"), Middle)) TestTrue(TEXT("and nothing stands for it"), Middle->Kind.IsNone());
	const FOsdsOpenOutline* Lane = Of(InLane);
	if (TestNotNull(TEXT("the outline in the lane is known"), Lane))
	{
		TestEqual(TEXT("it is a shelter"), Lane->Kind, FName(TEXT("shelter")));
		TestTrue(TEXT("moved"), Lane->MovedM.Size() > 1.0);
		FOsdsRoadHit Hit;
		int32 InRoad = B->Roads.FindCarriageway(Lane->C, Hit);
		for (const FVector2d& P : Lane->Corners()) InRoad += B->Roads.FindCarriageway(P, Hit);
		TestEqual(TEXT("out of the road"), InRoad, 0);
	}
	TestEqual(TEXT("four outlines are drawn"), CountOf(*B, TEXT("shelter"), true), 4);
	TestEqual(TEXT("every stop has its pole"), CountOf(*B, TEXT("bus_stop"), true), 4);
	// A stop that draws a shelter of its own takes 2.4 m of ground, a pole 0.6 m.
	int32 OwnShelter = 0, InShelter = 0;
	for (const FOsdsStreetPiece& Q : B->StreetPieces)
	{
		if (Q.Kind != TEXT("bus_stop")) continue;
		OwnShelter += Q.RadiusM > 1.0;
		TestTrue(TEXT("only the stop with no outline draws one"), (Q.RadiusM > 1.0) == (Q.P.X > 390.0));
		for (const int32 Row : { Pole, Outside, Within })
		{
			const FOsdsOpenOutline* O = Of(Row);
			InShelter += O && O->DistanceM(Q.P + FVector2d(0.0, -0.3)) < 0.3; // the post is 0.3 m nearer the road
		}
	}
	TestEqual(TEXT("one stop's own shelter"), OwnShelter, 1);
	TestEqual(TEXT("no pole in a shelter"), InShelter, 0);
	return true;
}

// An outline that is left out (#271) is open ground to what is placed after it, not an unseen wall.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetOpenGroundTest, "OSDS.World.Streets.LeftOutIsOpen", OsdsStreetTest::Flags)
bool FOsdsStreetOpenGroundTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	FOsdsTileData Data = Downtown();
	const int32 Towers = Data.Buildings.Num();
	for (int32 k = 0; k < 14; ++k)
	{
		const double X0 = 8.0 + 33.0 * k + (k >= 7 ? 34.0 : 0.0);
		AddBuilding(Data, X0, 259.9, X0 + 20.0, 262.4, 5.0); // before each tower, 0.6 m clear of it
		AddBuilding(Data, X0, 237.6, X0 + 20.0, 240.1, 5.0);
	}
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
	TestEqual(TEXT("every box is left out"), B->OpenOutlines.Num(), Data.Buildings.Num() - Towers);
	const OsdsTileDetail::FContext X{ Data, *B, SideM };
	const OsdsTileDetail::FStandingWalls Walls(X);
	TestTrue(TEXT("the map has a box there"), OsdsTileDetail::IsInsideBuilding(Data, SideM, FVector2d(18.0, 261.0)));
	TestFalse(TEXT("nothing stands there"), Walls.Contains(FVector2d(18.0, 261.0)));
	TestTrue(TEXT("the tower behind it does"), Walls.Contains(FVector2d(18.0, 270.0)));
	if (OsdsCarlaCatalog::MapEntries() == 0) { AddWarning(TEXT("the CARLA art is not in this checkout: the planters are not checked")); return true; }
	// The planters go to the towers' walls, 13 m out: on the ground the boxes had.
	int32 OnBoxes = 0;
	for (const FOsdsPropInstance& I : B->PropInstances)
	{
		if (OsdsCarlaCatalog::Entries()[I.Entry].Kind != TEXT("planter")) continue;
		const FVector2d P = FVector2d(I.LocationCm.X, I.LocationCm.Y) * 0.01;
		OnBoxes += B->OpenOutlines.ContainsByPredicate([&P](const FOsdsOpenOutline& O) { return O.DistanceM(P) <= 0.0; });
	}
	TestTrue(*FString::Printf(TEXT("%d planters stand against the towers where the boxes were"), OnBoxes), OnBoxes > 0);
	return true;
}

// The canopy map sees no small trees between a kerb and a tower: Michigan Avenue's walk had one crown in 1.4 km (2026-12-21).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetTreeRowTest, "OSDS.World.Streets.TreeRows", OsdsStreetTest::Flags)
bool FOsdsStreetTreeRowTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.StreetTrees"));
	if (!TestNotNull(TEXT("the switch"), Switch)) return false;
	const int32 Was = Switch->GetInt();
	ON_SCOPE_EXIT { Switch->Set(Was, ECVF_SetByCode); };
	const FOsdsTileData Data = Downtown(true);
	Switch->Set(0, ECVF_SetByCode);
	TestEqual(TEXT("switched off: none"), OsdsTileBuilder::Build(Data, SideM)->StreetTrees.Num(), 0);
	Switch->Set(1, ECVF_SetByCode);
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
	const TArray<FOsdsStreetTree>& Trees = B->StreetTrees;
	int32 InLane = 0, OffRow = 0, InWall = 0, AtCorner = 0, Crowded = 0, AtLamp = 0, North = 0;
	for (int32 k = 0; k < Trees.Num(); ++k)
	{
		const FOsdsStreetTree& T = Trees[k];
		FOsdsRoadHit Hit;
		InLane += B->Roads.FindCarriageway(T.P, Hit, INDEX_NONE, 0.6);
		// The avenue's middle is y 250 m: its trees stand 1.4 m from its edge, on both sides.
		const bool bAvenue = B->Roads.FindCarriageway(T.P, Hit, INDEX_NONE, 1.6) && B->Roads.Ribbons.IsValidIndex(Hit.Ribbon);
		OffRow += !bAvenue;
		North += T.P.Y < 250.0;
		AtCorner += FMath::Abs(T.P.Y - 250.0) < 20.0 && FMath::Abs(T.P.X - 250.0) < 4.5 + 8.5;
		for (int32 a = 0; a < 16; ++a)
		{
			const double A = UE_DOUBLE_TWO_PI * a / 16.0;
			InWall += OsdsTileDetail::IsInsideBuilding(Data, SideM, T.P + FVector2d(FMath::Cos(A), FMath::Sin(A)) * (0.65 * T.CrownM));
		}
		for (int32 j = 0; j < k; ++j) Crowded += FVector2d::Distance(Trees[j].P, T.P) < 4.0;
		for (const FVector& L : B->LampBasesCm) AtLamp += FVector2d::Distance(FVector2d(L.X, L.Y) * 0.01, T.P) < 2.0;
	}
	AddInfo(FString::Printf(TEXT("%d street trees, %d on the avenue's low-y side"), Trees.Num(), North));
	// Two sides of about 470 m clear of the corner, one every 9 m, 15 % left out: near 85. Half of that is a row.
	TestTrue(*FString::Printf(TEXT("%d trees make rows"), Trees.Num()), Trees.Num() >= 40 && Trees.Num() <= 120);
	TestTrue(TEXT("on both sides"), North >= 15 && Trees.Num() - North >= 15);
	TestEqual(TEXT("none in or at a lane"), InLane, 0);
	TestEqual(TEXT("all just behind a kerb"), OffRow, 0);
	TestEqual(TEXT("no leaves in a wall"), InWall, 0);
	TestEqual(TEXT("the corners stay open"), AtCorner, 0);
	TestEqual(TEXT("none in another"), Crowded, 0);
	TestEqual(TEXT("none at a lamp"), AtLamp, 0);

	// A walk with no room for a crown before the wall gets none.
	// (Before the 4 m gap between two buildings one may stand, if its leaves clear both.)
	const FOsdsTileData Tight = Downtown(true, 2.6);
	int32 Narrow = 0, NarrowInWall = 0;
	for (const FOsdsStreetTree& T : OsdsTileBuilder::Build(Tight, SideM)->StreetTrees)
	{
		if (FMath::Abs(T.P.Y - 250.0) >= 15.0) continue;
		Narrow += OsdsTileDetail::IsInsideBuilding(Tight, SideM, FVector2d(T.P.X, T.P.Y < 250.0 ? 250.0 - 13.0 : 250.0 + 13.0));
		for (int32 a = 0; a < 16; ++a)
		{
			const double A = UE_DOUBLE_TWO_PI * a / 16.0;
			NarrowInWall += OsdsTileDetail::IsInsideBuilding(Tight, SideM, T.P + FVector2d(FMath::Cos(A), FMath::Sin(A)) * (0.65 * T.CrownM));
		}
	}
	TestEqual(TEXT("none before a wall 2.6 m from the lanes"), Narrow, 0);
	TestEqual(TEXT("no leaves in a wall beside a gap"), NarrowInWall, 0);

	// A tree the canopy map has keeps its place; the rule's own beside it goes.
	if (Trees.Num() > 0)
	{
		FOsdsTreeRow Seen;
		Seen.TileUV = FVector2D(Trees[0].P.X + 1.0, Trees[0].P.Y) / SideM;
		Seen.HeightM = 12.0;
		Seen.CrownM = 6.0;
		const TArray<FOsdsTreeRow> Rows = AOsdsTrees::WithStreetTrees({ Seen }, Trees, SideM);
		TestEqual(TEXT("one gives way to the measured tree"), Rows.Num(), Trees.Num());
		TestTrue(TEXT("the measured tree is kept"), !Rows[0].bStreet && Rows.Last().bStreet);
		// A tile full of measured trees draws no more for the rule.
		TArray<FOsdsTreeRow> Full;
		Full.Init(Seen, AOsdsTrees::MaxWithStreetTrees - 5);
		TestTrue(TEXT("the rule fills a tile up, never past its bound"), AOsdsTrees::WithStreetTrees(Full, Trees, SideM).Num() == AOsdsTrees::MaxWithStreetTrees);
		Full.Init(Seen, AOsdsTrees::MaxWithStreetTrees + 5);
		TestEqual(TEXT("and takes no measured one away"), AOsdsTrees::WithStreetTrees(Full, Trees, SideM).Num(), Full.Num());
	}
	// A planted median is green in the ground mask, as a lawn is, and in a palm region a lawn's crowns make way for the tile's own palms.
	FOsdsTreeRow Street, Lawn;
	Street.bStreet = true;
	TestFalse(TEXT("a median's tree stays in a palm region"), AOsdsTrees::LeavesToPalms(Street, FColor(255, 0, 0, 0)));
	TestTrue(TEXT("a lawn's crown makes way there"), AOsdsTrees::LeavesToPalms(Lawn, FColor(255, 0, 0, 0)));
	return true;
}

// Utility poles: none along a city park's drives (Chicago's 16817,24357 had 24), and none grown into a street tree.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetPolesTest, "OSDS.World.Streets.Poles", OsdsStreetTest::Flags)
bool FOsdsStreetPolesTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.StreetTrees"));
	IConsoleVariable* Urban = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.UrbanArea"));
	if (!TestNotNull(TEXT("the trees' switch"), Switch) || !TestNotNull(TEXT("the urban switch"), Urban)) return false;
	const int32 Was = Switch->GetInt(), WasUrban = Urban->GetInt();
	ON_SCOPE_EXIT { Switch->Set(Was, ECVF_SetByCode); Urban->Set(WasUrban, ECVF_SetByCode); };
	Switch->Set(1, ECVF_SetByCode);
	Urban->Set(1, ECVF_SetByCode);

	// The Downtown street between low houses. Six streets in ten have a line, by their name: take the first name that has one.
	FOsdsTileData Town = Downtown(true);
	for (FOsdsBuildingRow& Row : Town.Buildings) Row.HeightM = 8.0;
	TSharedPtr<FOsdsTileBuild> B;
	for (int32 k = 0; k < 12 && (!B.IsValid() || !B->PolesM.ContainsByPredicate([](const FVector2d& P) { return FMath::Abs(P.Y - 0.5 * SideM) < 12.0; })); ++k)
	{
		Town.Roads[0].Name = FString::Printf(TEXT("Test Avenue %d"), k);
		B = OsdsTileBuilder::Build(Town, SideM);
	}
	double Nearest = 1e9;
	for (const FVector2d& P : B->PolesM) for (const FOsdsStreetTree& T : B->StreetTrees) Nearest = FMath::Min(Nearest, FVector2d::Distance(P, T.P));
	AddInfo(FString::Printf(TEXT("%d poles and %d trees, the nearest two %.2f m apart"), B->PolesM.Num(), B->StreetTrees.Num(), Nearest));
	TestTrue(TEXT("a street with a line and trees"), B->PolesM.Num() > 0 && B->StreetTrees.Num() > 0);
	TestTrue(TEXT("no pole in a tree"), Nearest >= 1.5);

	// The same street with the city counted round it (Grant Park's numbers): built on both sides, it keeps its line.
	const int32 Before = B->PolesM.Num();
	Town.Around = { 227.0, 0.18, 34.0, 11.0 };
	TestEqual(TEXT("a built-up street has the same poles, no more"), OsdsTileBuilder::Build(Town, SideM)->PolesM.Num(), Before);
	// The houses gone: a park's drive in the city, and a country road without it.
	FOsdsTileData Park = Town;
	Park.Buildings.Reset(); Park.BuildingCentres.Reset(); Park.BuildingFootprints.Reset();
	TestEqual(TEXT("none in the city's park"), OsdsTileBuilder::Build(Park, SideM)->PolesM.Num(), 0);
	Park.Around = FOsdsSurroundings();
	TestTrue(TEXT("a country road keeps its line"), OsdsTileBuilder::Build(Park, SideM)->PolesM.Num() > 0);
	return true;
}

// A divided town street has a raised median, not raw ground between two flush edges (Michigan Avenue, Chicago, 2026-12-21).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMedianTest, "OSDS.World.Streets.Median", OsdsStreetTest::Flags)
bool FOsdsMedianTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.Medians"));
	if (!TestNotNull(TEXT("the switch"), Switch)) return false;
	IConsoleVariable* Trees = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.StreetTrees"));
	if (!TestNotNull(TEXT("the trees' switch"), Trees)) return false;
	// Without the Seam Web first (a planted top over the ground), then with it (the bed is the ground).
	IConsoleVariable* Web = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.SeamWeb"));
	if (!TestNotNull(TEXT("the web's switch"), Web)) return false;
	const int32 Was = Switch->GetInt(), WasTrees = Trees->GetInt(), WasWeb = Web->GetInt();
	ON_SCOPE_EXIT { Switch->Set(Was, ECVF_SetByCode); Trees->Set(WasTrees, ECVF_SetByCode); Web->Set(WasWeb, ECVF_SetByCode); };
	Web->Set(0, ECVF_SetByCode);
	Trees->Set(1, ECVF_SetByCode);

	// Two one-way halves of 10 m with GapM between their edges round y 250, crossed at x 250, in a town; a pit in the elevation
	// model between them at x 375 (the Chicago garage ramp's mouth is one).
	auto Divided = [](double GapM, int32 OneWay, bool bTown)
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(16816, 24357);
		Data.Grid = 100; // 5 m cells: the pit ends at the lanes
		Data.Heights.Init(180.0f, 101 * 101);
		Data.Heights[50 * 101 + 75] = 178.0f;
		for (const double Way : { -1.0, 1.0 })
		{
			FOsdsRoadRow& Half = Data.Roads.AddDefaulted_GetRef();
			const double Y = (250.0 + Way * (5.0 + 0.5 * GapM)) / SideM;
			Half.Class = TEXT("secondary"); Half.Name = TEXT("Test Boulevard"); Half.WidthM = 10.0; Half.OneWay = OneWay;
			Half.Points = { { Way > 0.0 ? 0.0 : 1.0, Y }, { Way > 0.0 ? 1.0 : 0.0, Y } };
		}
		FOsdsRoadRow& Cross = Data.Roads.AddDefaulted_GetRef();
		Cross.Class = TEXT("minor"); Cross.Name = TEXT("Test Street"); Cross.WidthM = 9.0; Cross.Points = { { 0.5, 0.0 }, { 0.5, 1.0 } };
		for (int32 k = 0; k < 14 && bTown; ++k) for (const double Y0 : { 150.0, 190.0, 290.0, 330.0 })
		{
			const double X0 = 4.0 + 33.0 * k + (k >= 7 ? 34.0 : 0.0);
			AddBuilding(Data, X0, Y0, X0 + 29.0, Y0 + 20.0, 40.0, TEXT("commercial"));
		}
		return Data;
	};
	/** The highest top surface over P in the tile's solid layers, m. */
	auto TopAt = [](const FOsdsTileBuild& B, const FVector2d& P)
	{
		double Top = -1e9;
		for (const EOsdsTileLayer L : { EOsdsTileLayer::Terrain, EOsdsTileLayer::Asphalt, EOsdsTileLayer::Concrete })
		{
			const FOsdsMeshData& M = B.Layer(L);
			for (int32 t = 0; t + 2 < M.Indices.Num(); t += 3)
			{
				const FVector A = M.Positions[M.Indices[t]] * 0.01, Q = M.Positions[M.Indices[t + 1]] * 0.01, C = M.Positions[M.Indices[t + 2]] * 0.01;
				const double Det = (Q.X - A.X) * (C.Y - A.Y) - (Q.Y - A.Y) * (C.X - A.X);
				if (FMath::Abs(Det) < 1e-9) continue;
				const double U = ((P.X - A.X) * (C.Y - A.Y) - (P.Y - A.Y) * (C.X - A.X)) / Det, V = ((Q.X - A.X) * (P.Y - A.Y) - (Q.Y - A.Y) * (P.X - A.X)) / Det;
				if (U >= -1e-6 && V >= -1e-6 && U + V <= 1.0 + 1e-6) Top = FMath::Max(Top, A.Z + U * (Q.Z - A.Z) + V * (C.Z - A.Z));
			}
		}
		return Top;
	};
	/** The most a point over the strip is off a kerb's height over the lanes beside it, clear of the crossing. */
	auto WorstOff = [&TopAt](const FOsdsTileBuild& B, double GapM)
	{
		double Worst = 0.0;
		for (double X = 71.2; X < 440.0; X += 21.7) // one of them is x 375
		{
			if (FMath::Abs(X - 250.0) < 25.0) continue;
			const double Lanes = 0.5 * (TopAt(B, FVector2d(X, 250.0 - 0.5 * GapM - 0.05)) + TopAt(B, FVector2d(X, 250.0 + 0.5 * GapM + 0.05)));
			for (const double Off : { -0.12, 0.0, 0.12 }) Worst = FMath::Max(Worst, FMath::Abs(TopAt(B, FVector2d(X, 250.0 + Off * GapM)) - Lanes - 0.115));
		}
		return Worst;
	};
	for (const double GapM : { 2.0, 6.0 })
	{
		const FOsdsTileData Data = Divided(GapM, 1, true);
		Switch->Set(0, ECVF_SetByCode);
		const TSharedRef<FOsdsTileBuild> Flat = OsdsTileBuilder::Build(Data, SideM);
		const double Before = WorstOff(*Flat, GapM);
		Switch->Set(1, ECVF_SetByCode);
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
		const double After = WorstOff(*B, GapM);
		AddInfo(FString::Printf(TEXT("a %.0f m strip: %.0f m of side, at most %.3f m off a level median (%.3f m without)"), GapM, B->MedianSideM, After, Before));
		TestEqual(TEXT("switched off: none"), Flat->MedianSideM, 0.0);
		TestTrue(TEXT("both sides, all but the crossing"), B->MedianSideM > 800.0 && B->MedianSideM < 1000.0);
		TestTrue(TEXT("the bare strip is no median"), Before > 0.1);
		TestTrue(TEXT("one surface from kerb top to kerb top, pit or not"), After < 0.06);
		TestTrue(TEXT("the crossing stays open"), TopAt(*B, FVector2d(250.0, 250.0)) - TopAt(*B, FVector2d(250.0, 250.0 - 0.5 * GapM - 0.5)) < 0.06);
		const FOsdsMeshData& Ground = B->Layer(EOsdsTileLayer::Terrain);
		TestTrue(TEXT("every ground vertex keeps its blend data"), Ground.UV0.Num() == Ground.Positions.Num() && Ground.UV2.Num() == Ground.Positions.Num());
		TestEqual(TEXT("only the wide one is planted"), Ground.Positions.Num() > Flat->Layer(EOsdsTileLayer::Terrain).Positions.Num(), GapM > 2.5);
		// What asks for the ground's height (grass, scatter, the trees' feet) gets the planted top, not the grid 0.12 m and more under it.
		double Buried = 0.0;
		int32 OnMask = 0, Asked = 0;
		for (double X = 71.2; X < 440.0; X += 21.7)
		{
			if (FMath::Abs(X - 250.0) < 25.0) continue;
			for (const double Off : { -0.12, 0.0, 0.12 })
			{
				const FVector2d P(X, 250.0 + Off * GapM);
				if (GapM > 2.5) Buried = FMath::Max(Buried, FMath::Abs(B->TerrainHeightAt(P) - TopAt(*B, P)));
				const FColor& M = B->Mask[FMath::FloorToInt(P.Y / SideM * OsdsGroundMask::Size) * OsdsGroundMask::Size + FMath::FloorToInt(P.X / SideM * OsdsGroundMask::Size)];
				OnMask += GapM > 2.5 ? M.R > 200 && M.B == 0 : M.B > 200 && M.R == 0;
				++Asked;
			}
		}
		TestTrue(*FString::Printf(TEXT("grass stands on the planted top (%.3f m off it)"), Buried), Buried < 0.02);
		TestEqual(TEXT("the wide one is green in the ground mask, the narrow one paved"), OnMask, Asked);
		int32 Row = 0, Lane = 0;
		for (const FOsdsStreetTree& T : B->StreetTrees)
		{
			FOsdsRoadHit Hit;
			Row += FMath::Abs(T.P.Y - 250.0) < 0.3;
			Lane += B->Roads.FindCarriageway(T.P, Hit, INDEX_NONE, 0.6);
		}
		TestTrue(TEXT("a row of trees down the wide one only"), GapM > 2.5 ? Row >= 20 : Row == 0);
		TestEqual(TEXT("no tree at a lane"), Lane, 0);
	}
	Switch->Set(1, ECVF_SetByCode);
	TestEqual(TEXT("two-way roads side by side have none"), OsdsTileBuilder::Build(Divided(6.0, 0, true), SideM)->MedianSideM, 0.0);
	TestEqual(TEXT("nor has a road in the country"), OsdsTileBuilder::Build(Divided(6.0, 1, false), SideM)->MedianSideM, 0.0);
	TestEqual(TEXT("nor 25 m of park"), OsdsTileBuilder::Build(Divided(25.0, 1, true), SideM)->MedianSideM, 0.0);

	// With the Seam Web it is raised too, and paved from kerb to kerb: nothing here says that anything grows on it
	// (Michigan Avenue, 2026-12-23: two strips of dirt with a flat grey slab between them).
	constexpr int32 Px = OsdsGroundMask::Size;
	auto MaskAt = [](const TArray<FColor>& Mask, double X, double Y) { return Mask[FMath::FloorToInt(Y / SideM * Px) * Px + FMath::FloorToInt(X / SideM * Px)]; };
	Web->Set(1, ECVF_SetByCode);
	for (const double GapM : { 2.0, 6.0 })
	{
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Divided(GapM, 1, true), SideM);
		const double Off = WorstOff(*B, GapM);
		AddInfo(FString::Printf(TEXT("a %.0f m strip with the web: %.0f m of side, at most %.3f m off a level median"), GapM, B->MedianSideM, Off));
		TestTrue(TEXT("web: both sides, all but the crossing"), B->MedianSideM > 800.0 && B->MedianSideM < 1000.0);
		TestTrue(TEXT("web: one surface from kerb top to kerb top, pit or not"), Off < 0.06);
		TestTrue(TEXT("web: the crossing stays open"), TopAt(*B, FVector2d(250.0, 250.0)) - TopAt(*B, FVector2d(250.0, 250.0 - 0.5 * GapM - 0.5)) < 0.06);
		int32 Asked = 0, Right = 0;
		for (double X = 71.2; X < 440.0; X += 21.7)
		{
			if (FMath::Abs(X - 250.0) < 25.0) continue;
			for (const double At : { -0.12, 0.0, 0.12 })
			{
				const FColor Now = MaskAt(B->Mask, X, 250.0 + At * GapM);
				Right += Now.B > 200 && Now.R == 0;
				++Asked;
			}
		}
		TestEqual(TEXT("web: paved without a sign of green"), Right, Asked);
	}
	// A 12 m strip that the map calls grass: a kerb, and the lawn itself behind it, level with the kerb's top all the way over.
	{
		constexpr double GapM = 12.0;
		FOsdsTileData Data = Divided(GapM, 1, true);
		FOsdsLandPolygon& Lawn = Data.Land.AddDefaulted_GetRef();
		Lawn.Layer = TEXT("landcover"); Lawn.Class = TEXT("grass");
		Lawn.Rings.Add({ { 0.0, 244.0 / SideM }, { 1.0, 244.0 / SideM }, { 1.0, 256.0 / SideM }, { 0.0, 256.0 / SideM } });
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
		double Worst = 0.0;
		int32 Asked = 0, Green = 0;
		for (double X = 71.2; X < 440.0; X += 21.7)
		{
			if (FMath::Abs(X - 250.0) < 25.0) continue;
			const double Lanes = 0.5 * (TopAt(*B, FVector2d(X, 243.95)) + TopAt(*B, FVector2d(X, 256.05)));
			for (const double In : { 1.0, 2.0, 3.0, 6.0, 9.0, 10.0, 11.0 })
			{
				Worst = FMath::Max(Worst, FMath::Abs(TopAt(*B, FVector2d(X, 244.0 + In)) - Lanes - 0.115));
				const FColor Now = MaskAt(B->Mask, X, 244.0 + FMath::Clamp(In, 2.0, 10.0));
				Green += Now.R > 200 && Now.B == 0;
				++Asked;
			}
		}
		AddInfo(FString::Printf(TEXT("a 12 m lawn with the web: %.0f m of side, at most %.3f m off its kerbs' tops"), B->MedianSideM, Worst));
		TestTrue(TEXT("web: the lawn has kerbs"), B->MedianSideM > 800.0);
		TestTrue(TEXT("web: no trench or pit in the lawn"), Worst < 0.06);
		TestEqual(TEXT("web: the lawn stays green"), Green, Asked);
	}

	// The marks alone, on networks the builder left without them.
	Web->Set(0, ECVF_SetByCode);
	const TArray<uint8> NoPhoto;
	TArray<FColor> Bare;
	Bare.Init(FColor(0, 0, 0, 0), Px * Px);
	auto Beds = [](const FOsdsRoadNetwork& Roads, float& Least, float& Most)
	{
		Least = 2.f; Most = -1.f;
		for (const FOsdsRibbon& R : Roads.Ribbons) for (const FOsdsRibbonSide& S : R.Sides) for (int32 i = 0; i < S.MedianBed.Num(); ++i)
		{
			if (S.MedianAt(i) <= 0.0) continue;
			Least = FMath::Min(Least, S.MedianBed[i]); Most = FMath::Max(Most, S.MedianBed[i]);
		}
	};
	{
		FOsdsRoadNetwork Roads = OsdsTileBuilder::Build(Divided(6.0, 1, true), SideM)->Roads; // marked
		float Least, Most;
		TestEqual(TEXT("no lawn, no leaves: no bed"), OsdsMedians::Dress(Roads, Bare, Px, SideM, NoPhoto), 0.0);
		TArray<FColor> Lawn = Bare;
		TArray<uint8> Leaves;
		Leaves.Init(0, Px * Px);
		for (int32 Y = 0; Y < Px; ++Y) for (int32 X = 0; X < Px; ++X)
		{
			const double Off = FMath::Abs((Y + 0.5) * SideM / Px - 250.0);
			if (Off < 3.5) Lawn[Y * Px + X] = FColor(255, 0, 0, 0);
			if (Off < 0.8) Leaves[Y * Px + X] = 1;
		}
		TestTrue(TEXT("the map's lawn is a bed"), OsdsMedians::Dress(Roads, Lawn, Px, SideM, NoPhoto) > 800.0);
		Beds(Roads, Least, Most);
		TestTrue(TEXT("... up to the kerbs"), Least == 1.f && Most == 1.f);
		TestTrue(TEXT("the photograph's leaves are a bed"), OsdsMedians::Dress(Roads, Bare, Px, SideM, Leaves) > 800.0);
		Beds(Roads, Least, Most);
		TestTrue(TEXT("... in the middle, with paving beside it"), Least >= 0.25f && Most < 0.9f);
	}
	Switch->Set(0, ECVF_SetByCode); // no median takes the strip: only its verges are asked
	auto Verges = [](const FOsdsRoadNetwork& Roads, bool bInner)
	{
		int32 Count = 0;
		for (const FOsdsRibbon& R : Roads.Ribbons) for (int32 s = 0; s < 2; ++s) for (int32 i = 0; i < R.St.Num(); ++i)
		{
			if (!R.Sides[s].PavedVergeAt(i)) continue;
			const FVector2d E = R.St[i].C + R.St[i].R * ((s == 0 ? -1.0 : 1.0) * (R.St[i].HalfW + 1.0));
			Count += (FMath::Abs(E.Y - 250.0) < 3.0) == bInner;
		}
		return Count;
	};
	{
		const FOsdsRoadNetwork Town = OsdsTileBuilder::Build(Divided(6.0, 1, true), SideM)->Roads;
		FOsdsRoadNetwork Roads = Town;
		TArray<FColor> Mask = Bare;
		TestTrue(TEXT("the strip between two carriageways is no dirt"), OsdsMedians::PaveVerges(Roads, Mask, Px, SideM, NoPhoto) > 800.0 && Verges(Roads, true) > 0);
		TestTrue(TEXT("its ground is paved"), MaskAt(Mask, 114.6, 250.0) == FColor(0, 0, 255, 0));
		{
			// Leaves along the middle only: the edges are paved, the leaves keep their ground.
			FOsdsRoadNetwork Middle = Town;
			TArray<FColor> Ground = Bare;
			TArray<uint8> Leaves;
			Leaves.Init(0, Px * Px);
			for (int32 Y = 0; Y < Px; ++Y) for (int32 X = 0; X < Px; ++X) Leaves[Y * Px + X] = FMath::Abs((Y + 0.5) * SideM / Px - 250.0) < 0.7;
			OsdsMedians::PaveVerges(Middle, Ground, Px, SideM, Leaves);
			TestTrue(TEXT("leaves the photograph shows are not paved over"), MaskAt(Ground, 114.6, 250.0) == Bare[0] && MaskAt(Ground, 114.6, 248.0).B == 255);
		}
		TestEqual(TEXT("a yard beside the road stays a yard"), Verges(Roads, false), 0);
		// A walk 3.5 m out along the south road's far edge (y 263).
		TArray<uint8> Grey, Grass;
		Grey.Init(0, Px * Px); Grass.Init(1, Px * Px);
		TArray<FColor> Walk = Bare;
		for (int32 Y = 0; Y < Px; ++Y) for (int32 X = 0; X < Px; ++X) if (FMath::Abs((Y + 0.5) * SideM / Px - 267.5) < 1.0) Walk[Y * Px + X] = FColor(0, 0, 255, 0);
		for (const bool bGrass : { false, true })
		{
			Roads = Town;
			Mask = Walk;
			OsdsMedians::PaveVerges(Roads, Mask, Px, SideM, bGrass ? Grass : Grey);
			const bool bTownEdge = Town.Ribbons.ContainsByPredicate([](const FOsdsRibbon& R)
			{
				for (int32 s = 0; s < 2; ++s) for (int32 i = 0; i < R.St.Num(); ++i)
				{
					const FVector2d E = R.St[i].C + R.St[i].R * ((s == 0 ? -1.0 : 1.0) * R.St[i].HalfW);
					if (R.Sides[s].Edge[i] == EOsdsRoadEdge::Town && !R.Sides[s].Cut[i] && FMath::Abs(E.Y - 263.0) < 0.5 && FMath::Abs(E.X - 250.0) > 30.0) return true;
				}
				return false;
			});
			if (bTownEdge) TestEqual(bGrass ? TEXT("grass before the walk stays") : TEXT("bare ground before the walk is paved"), Verges(Roads, false) > 0, !bGrass);
			else AddInfo(TEXT("the far edge has a kerb: no verge to ask about"));
		}
		Roads = Town;
		Mask.Init(FColor(255, 0, 0, 0), Px * Px);
		TestEqual(TEXT("a lawn stays a lawn"), OsdsMedians::PaveVerges(Roads, Mask, Px, SideM, NoPhoto), 0.0);
		TestTrue(TEXT("... in the ground mask too"), MaskAt(Mask, 114.6, 250.0) == FColor(255, 0, 0, 0));
		Roads = OsdsTileBuilder::Build(Divided(6.0, 1, false), SideM)->Roads;
		Mask.Init(FColor(0, 0, 255, 0), Px * Px);
		TestEqual(TEXT("a country road keeps its shoulder"), OsdsMedians::PaveVerges(Roads, Mask, Px, SideM, NoPhoto), 0.0);
		FOsdsTileData Fast = Divided(6.0, 1, true);
		for (FOsdsRoadRow& Row : Fast.Roads) Row.Class = TEXT("trunk");
		Roads = OsdsTileBuilder::Build(Fast, SideM)->Roads;
		Mask = Bare;
		TestEqual(TEXT("so does a divided highway"), OsdsMedians::PaveVerges(Roads, Mask, Px, SideM, NoPhoto), 0.0);
	}
	return true;
}

// No parked cars, stall ticks or parking lane on the median side of a divided road (Michigan Avenue, Chicago, 2026-12-22:
// one lane between two rows of parked cars), and the same lanes for paint, traffic and parked cars.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDividedParkingTest, "OSDS.World.Streets.DividedParking", OsdsStreetTest::Flags)
bool FOsdsDividedParkingTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.DividedParking"));
	if (!TestNotNull(TEXT("the switch"), Switch)) return false;
	const int32 Was = Switch->GetInt();
	ON_SCOPE_EXIT { Switch->Set(Was, ECVF_SetByCode); };
	Switch->Set(1, ECVF_SetByCode);

	// Roads along x in a town: each a centre line's y and the way it runs (0 both ways).
	struct FWayRow { double Y; int32 Way; };
	auto Town = [](const TCHAR* Class, double WidthM, const TArray<FWayRow>& Rows)
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(16816, 24357);
		Data.Grid = 4;
		Data.Heights.Init(180.0f, 25);
		for (const FWayRow& W : Rows)
		{
			FOsdsRoadRow& Row = Data.Roads.AddDefaulted_GetRef();
			Row.Class = Class; Row.Name = TEXT("Test Boulevard"); Row.WidthM = WidthM; Row.OneWay = W.Way != 0 ? 1 : 0;
			Row.Points = { { W.Way < 0 ? 1.0 : 0.0, W.Y / SideM }, { W.Way < 0 ? 0.0 : 1.0, W.Y / SideM } };
		}
		for (int32 k = 0; k < 14; ++k) for (const double Y0 : { 150.0, 190.0, 290.0, 330.0 }) AddBuilding(Data, 4.0 + 35.0 * k, Y0, 33.0 + 35.0 * k, Y0 + 20.0, 40.0, TEXT("commercial"));
		return Data;
	};
	struct FDividedSeen { int32 Inner = 0, Outer = 0, Lanes = 0, OffRoad = 0; };
	/** Parked cars nearer to y 250 than their road's centre line and farther, the fewest lanes one way, and lane centres off the free road. */
	auto Look = [](const FOsdsTileBuild& B)
	{
		FDividedSeen Out;
		Out.Lanes = 99;
		for (const FOsdsParkedCar& Car : B.ParkedCars)
		{
			FOsdsRoadHit Hit;
			const FVector2d P(Car.LocationCm.X * 0.01, Car.LocationCm.Y * 0.01);
			if (!B.Roads.FindCarriageway(P, Hit)) { ++Out.OffRoad; continue; }
			const double Centre = B.Roads.Ribbons[Hit.Ribbon].St[Hit.Station].C.Y;
			++(FMath::Abs(P.Y - 250.0) < FMath::Abs(Centre - 250.0) ? Out.Inner : Out.Outer);
		}
		for (const FOsdsRibbon& R : B.Roads.Ribbons) for (int32 i = 0; i < R.St.Num(); ++i)
		{
			const FOsdsRibbonStation& St = R.St[i];
			if (St.C.X < 80.0 || St.C.X > 420.0) continue;
			const int32 Dir = St.Travel != 0 ? St.Travel : 1;
			const int32 Lanes = OsdsTrafficModel::LaneCount(R, i, Dir);
			Out.Lanes = FMath::Min(Out.Lanes, Lanes);
			const OsdsLanes::FParking Park = OsdsLanes::Parking(R, i, St.HalfW);
			for (int32 k = 0; k < Lanes; ++k)
			{
				const double L = OsdsTrafficModel::LaneOffsetM(R, i, Dir, k);
				Out.OffRoad += L < -St.HalfW + Park.Left + 1.0 || L > St.HalfW - Park.Right - 1.0;
			}
		}
		return Out;
	};
	const TArray<FWayRow> Halves = { { 258.0, 1 }, { 242.0, -1 } }; // US traffic: each half keeps the median on its left
	const FDividedSeen Secondary = Look(*OsdsTileBuilder::Build(Town(TEXT("secondary"), 9.3, Halves), SideM));
	TestEqual(TEXT("divided secondary: nobody parks at the median"), Secondary.Inner, 0);
	TestTrue(TEXT("... but at the sidewalk"), Secondary.Outer > 5);
	TestEqual(TEXT("... and two lanes are left"), Secondary.Lanes, 2);
	TestEqual(TEXT("... all clear of the parked cars"), Secondary.OffRoad, 0);
	Switch->Set(0, ECVF_SetByCode);
	const FDividedSeen Old = Look(*OsdsTileBuilder::Build(Town(TEXT("secondary"), 9.3, Halves), SideM));
	TestTrue(TEXT("switched off: cars at the median and one lane"), Old.Inner > 5 && Old.Lanes == 1);
	Switch->Set(1, ECVF_SetByCode);
	const FDividedSeen Primary = Look(*OsdsTileBuilder::Build(Town(TEXT("primary"), 9.6, Halves), SideM));
	TestTrue(TEXT("divided primary: no parking, two lanes"), Primary.Inner + Primary.Outer == 0 && Primary.Lanes == 2 && Primary.OffRoad == 0);
	auto Sides = [](const FOsdsRoadNetwork& Roads)
	{
		int32 Marks = 0;
		for (const FOsdsRibbon& R : Roads.Ribbons) for (const FOsdsRibbonSide& S : R.Sides) Marks += S.Divided.Num();
		return Marks;
	};
	const TSharedRef<FOsdsTileBuild> Alone = OsdsTileBuilder::Build(Town(TEXT("secondary"), 9.3, { { 258.0, 1 } }), SideM);
	const FDividedSeen One = Look(*Alone);
	TestTrue(TEXT("a plain one-way street parks on both sides, as before"), One.Inner > 5 && One.Outer > 5 && One.Lanes == 1 && Sides(Alone->Roads) == 0);
	const TSharedRef<FOsdsTileBuild> Both = OsdsTileBuilder::Build(Town(TEXT("secondary"), 14.0, { { 258.0, 0 } }), SideM);
	const FDividedSeen Two = Look(*Both);
	TestTrue(TEXT("so does a two-way street"), Two.Inner > 5 && Two.Outer > 5 && Sides(Both->Roads) == 0);
	TestEqual(TEXT("two one-way streets the same way are no divided road"), Sides(OsdsTileBuilder::Build(Town(TEXT("secondary"), 9.3, { { 258.0, 1 }, { 242.0, 1 } }), SideM)->Roads), 0);
	TestEqual(TEXT("nor two with a park between them"), Sides(OsdsTileBuilder::Build(Town(TEXT("secondary"), 9.3, { { 265.0, 1 }, { 235.0, -1 } }), SideM)->Roads), 0);

	// The map's lanes reach the row they belong to, past a row that was thrown away.
	FOsdsTileData Parsed;
	FString Error;
	const bool bRead = OsdsTileData::Parse(TEXT("{\"id\":[16816,24357],\"grid\":1,\"h\":[1,1,1,1],\"roads\":[[\"path\",0,\"\",[[0.1,0.1],[0.2,0.1]],0.2],")
		TEXT("[\"secondary\",1,\"Test Avenue\",[[0,0.5],[0.7,0.5],[1,0.5]],9.3],[\"secondary\",0,\"Other\",[[0,0.7],[1,0.7]],11]],")
		TEXT("\"road_lanes\":{\"version\":1,\"status\":\"checked\",\"roads\":[[1,[[0,0,3,3,0,30],[1,1,4,4,0,30]]],[9,[[0,0,2,1,1,30]]],\"bad\"]}}"), Parsed, Error);
	if (TestTrue(TEXT("parses"), bRead) && TestEqual(TEXT("two rows are kept"), Parsed.Roads.Num(), 2))
	{
		TestEqual(TEXT("three lanes, not the turn bay's four"), Parsed.Roads[0].Lanes, 3);
		TestEqual(TEXT("not known elsewhere"), Parsed.Roads[1].Lanes, 0);
		FOsdsRoadNetwork Roads;
		Roads.Build(Parsed, SideM);
		int32 Known = 0;
		for (const FOsdsRibbon& R : Roads.Ribbons) if (R.Name == TEXT("Test Avenue")) for (const FOsdsRibbonStation& St : R.St) Known += St.MapLanes == 3;
		TestTrue(TEXT("and the road's stations know them"), Known > 100);
	}
	return true;
}

// An underground garage's ramp led into an open pit: the game builds no tunnel, and the elevation model has a blurred dip there.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRampMouthTest, "OSDS.World.Streets.RampMouth", OsdsStreetTest::Flags)
bool FOsdsRampMouthTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	FOsdsTileData Parsed;
	FString Error;
	OsdsTileData::Parse(TEXT("{\"id\":[16816,24356],\"grid\":1,\"h\":[1,1,1,1],\"roads\":[],\"ramp_mouths\":[[0.47,0.8],\"bad\"]}"), Parsed, Error);
	TestEqual(TEXT("the mouth is read"), Parsed.RampMouths.Num(), 1);

	// Two streets 30 m apart that rise along y, 1 m higher on the east one; dips of 2 m between them and outside them.
	FOsdsTileData Data;
	Data.Grid = 100;
	const int32 Stride = 101;
	for (int32 j = 0; j < Stride; ++j) for (int32 i = 0; i < Stride; ++i) Data.Heights.Add(static_cast<float>(180.0 + 0.01 * j + FMath::Clamp((i - 47) / 6.0, 0.0, 1.0)));
	for (const double X : { 235.0, 265.0 })
	{
		FOsdsRoadRow& Row = Data.Roads.AddDefaulted_GetRef();
		Row.Class = TEXT("secondary"); Row.Points = { { X / SideM, 0.0 }, { X / SideM, 1.0 } };
	}
	auto Node = [Stride](int32 I, int32 J) { return J * Stride + I; };
	const TArray<float> Ground = Data.Heights;
	for (const int32 I : { 50, 60 }) Data.Heights[Node(I, 50)] -= 2.0f;
	Data.Heights[Node(50, 80)] -= 2.0f; // between the streets, far from any mouth: a real hollow for all the map says
	Data.Heights[Node(50, 52)] -= 0.2f; // the ground's own unevenness
	const TArray<float> Dipped = Data.Heights;
	TestEqual(TEXT("no mouth: the ground is the model's"), OsdsTileData::LevelRampMouths(Data, SideM), 0);
	Data.RampMouths.Add(FVector2d(0.5, 0.52));
	TestEqual(TEXT("one dip is filled"), OsdsTileData::LevelRampMouths(Data, SideM), 1);
	TestTrue(TEXT("level between the two streets"), FMath::Abs(Data.Heights[Node(50, 50)] - Ground[Node(50, 50)]) < 0.05);
	int32 Changed = 0;
	for (int32 K = 0; K < Dipped.Num(); ++K) Changed += Data.Heights[K] != Dipped[K];
	TestEqual(TEXT("and nothing else moves"), Changed, 1);

	// Not a garage's ramp: a cut 6 m deep, with its banks; a motorway or water between the streets.
	auto Stays = [&](FOsdsTileData Cut)
	{
		const TArray<float> Was = Cut.Heights;
		const int32 Said = OsdsTileData::LevelRampMouths(Cut, SideM);
		return Said == 0 && Cut.Heights == Was;
	};
	FOsdsTileData Deep = Data;
	Deep.Heights = Ground;
	for (int32 J = 0; J < Stride; ++J)
	{
		Deep.Heights[Node(50, J)] -= 6.0f;
		for (const int32 I : { 49, 51 }) Deep.Heights[Node(I, J)] -= 1.5f;
	}
	TestTrue(TEXT("a 6 m cut and its banks stay"), Stays(Deep));
	FOsdsTileData Freeway = Data;
	Freeway.Heights = Dipped;
	FOsdsRoadRow& Lanes = Freeway.Roads.AddDefaulted_GetRef();
	Lanes.Class = TEXT("motorway"); Lanes.Points = { { 0.5, 0.0 }, { 0.5, 1.0 } };
	TestTrue(TEXT("a motorway's own ground stays"), Stays(Freeway));
	FOsdsTileData River = Data;
	River.Heights = Dipped;
	FOsdsLandPolygon& Water = River.Land.AddDefaulted_GetRef();
	Water.Layer = TEXT("water"); Water.Class = TEXT("river"); Water.Rings.Add({ { 0.49, 0.0 }, { 0.51, 0.0 }, { 0.51, 1.0 }, { 0.49, 1.0 } });
	TestTrue(TEXT("a river's bank stays"), Stays(River));

	// A dip that goes over the seam: the shared row stays, and the ground rises from it without a wall.
	FOsdsTileData Seam = Data;
	Seam.Heights = Ground;
	for (int32 J = 0; J <= 6; ++J) Seam.Heights[Node(50, J)] -= 1.5f;
	const TArray<float> SeamDip = Seam.Heights;
	Seam.RampMouths = { FVector2d(0.5, 0.02) };
	TestTrue(TEXT("the dip at the seam is raised"), OsdsTileData::LevelRampMouths(Seam, SideM) > 0);
	TestEqual(TEXT("not on the seam itself"), Seam.Heights[Node(50, 0)], SeamDip[Node(50, 0)]);
	TestTrue(TEXT("all of it 20 m in"), FMath::Abs(Seam.Heights[Node(50, 4)] - Ground[Node(50, 4)]) < 0.05);
	double Steepest = 0.0;
	for (int32 J = 0; J < 6; ++J) Steepest = FMath::Max(Steepest, FMath::Abs(static_cast<double>(Seam.Heights[Node(50, J + 1)] - Seam.Heights[Node(50, J)])) / (0.01 * SideM));
	TestTrue(*FString::Printf(TEXT("at most 1 in %.1f"), 1.0 / FMath::Max(Steepest, 1e-3)), Steepest < 0.14);
	return true;
}

// Lamps, hydrants and signs were set out before the driveways were known, so some stood in a drive's mouth (#289).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGroundPlanTest, "OSDS.World.GroundPlan", OsdsStreetTest::Flags)
bool FOsdsGroundPlanTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	using namespace OsdsTileDetail;
	// Four streets of homes 15 m apart (a drive takes about a fifth of each front) and one cross street, with a car park.
	FOsdsTileData Data;
	Data.Id = FIntPoint(16816, 24357);
	Data.Grid = 4;
	Data.Heights.Init(180.0f, 25);
	const FBox2d Lot(FVector2d(380.0, 318.5), FVector2d(430.0, 340.0));
	for (const double Y : { 62.0, 187.0, 312.0, 437.0 })
	{
		FOsdsRoadRow& Street = Data.Roads.AddDefaulted_GetRef();
		Street.Class = TEXT("tertiary"); Street.Name = FString::Printf(TEXT("Test Street %d"), static_cast<int32>(Y)); Street.WidthM = 11.0;
		Street.Points = { { 0.0, Y / SideM }, { 1.0, Y / SideM } };
		for (int32 k = 0; k < 33; ++k)
		{
			const double X0 = 3.0 + 15.0 * k;
			if (X0 + 12.0 > 235.0 && X0 < 265.0) continue; // the cross street's gap
			AddBuilding(Data, X0, Y - 26.0, X0 + 12.0, Y - 16.0, 6.0, TEXT("house"));
			if (Y == 312.0 && X0 + 12.0 > Lot.Min.X && X0 < Lot.Max.X) continue;
			AddBuilding(Data, X0, Y + 16.0, X0 + 12.0, Y + 26.0, 6.0, TEXT("house"));
		}
	}
	FOsdsRoadRow& Cross = Data.Roads.AddDefaulted_GetRef();
	Cross.Class = TEXT("minor"); Cross.Name = TEXT("Test Avenue"); Cross.WidthM = 9.0; Cross.Points = { { 0.5, 0.0 }, { 0.5, 1.0 } };
	FOsdsLandPolygon& Land = Data.Land.AddDefaulted_GetRef();
	Land.Layer = TEXT("parking");
	Land.Rings.AddDefaulted_GetRef() = { Lot.Min / SideM, FVector2d(Lot.Max.X, Lot.Min.Y) / SideM, Lot.Max / SideM, FVector2d(Lot.Min.X, Lot.Max.Y) / SideM };

	// With the Seam Web, which cuts and reorders the road's faces, and without it: the plan must say the same.
	IConsoleVariable* Web = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.SeamWeb"));
	if (!TestNotNull(TEXT("the seam web's switch"), Web)) return false;
	const int32 WasWeb = Web->GetInt();
	ON_SCOPE_EXIT { Web->Set(WasWeb, ECVF_SetByCode); };
	for (const int32 WebOn : { 1, 0 })
	{
		Web->Set(WebOn, ECVF_SetByCode);
		AddInfo(FString::Printf(TEXT("Seam Web %d"), WebOn));
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
		TArray<const FOsdsStreetPiece*> Mouths;
		for (const FOsdsStreetPiece& Q : B->StreetPieces) if (Q.Kind == TEXT("driveway")) Mouths.Add(&Q);
		int32 Things = 0, OnRoad = 0, OnDrive = 0, OnLot = 0;
		auto Look = [&](const FVector2d& P, bool bLamp)
		{
			++Things;
			FOsdsRoadHit Hit;
			OnRoad += B->Roads.FindCarriageway(P, Hit);
			OnDrive += Mouths.ContainsByPredicate([&P](const FOsdsStreetPiece* Q) { return FVector2d::Distance(Q->P, P) < Q->RadiusM - 0.5; }); // half the drive's width
			OnLot += !bLamp && Lot.IsInside(P);
		};
		for (const FOsdsStreetPiece& Q : B->StreetPieces) if (!Q.bMapped && Q.Kind != TEXT("driveway")) Look(Q.P, false);
		for (const FVector& P : B->SignPointsCm) Look(FVector2d(P.X, P.Y) * 0.01, false);
		for (const FVector& P : B->LampBasesCm) Look(FVector2d(P.X, P.Y) * 0.01, true);
		AddInfo(FString::Printf(TEXT("%d driveways, %d lamps, %d things by rule: %d in a road, %d in a drive's mouth, %d in the car park"), Mouths.Num(), B->LampBasesCm.Num(), Things, OnRoad, OnDrive, OnLot));
		TestTrue(TEXT("homes with drives, and things beside the streets"), Mouths.Num() > 50 && B->LampBasesCm.Num() > 10 && Things > 20);
		TestEqual(TEXT("nothing in a road"), OnRoad, 0);
		TestEqual(TEXT("nothing in a drive's mouth"), OnDrive, 0);
		TestEqual(TEXT("nothing in the car park"), OnLot, 0);

		// The plan's own answers on the finished tile.
		const FContext Context{ Data, *B, SideM, 41.88, -87.63, [](const FVector2d&) { return false; }, [](const FVector2d&) { return false; }, [](const FVector2d&) { return false; } };
		const TSharedRef<const FGroundPlan> Plan = GroundPlan(Context);
		auto Owner = [&](const FVector2d& P) { return Plan->At(P, B->TerrainHeightAt(P)).Owner; };
		TestTrue(TEXT("the street owns its middle"), Owner(FVector2d(100.0, 187.0)) == EGroundOwner::Street);
		TestTrue(TEXT("a house its floor"), Owner(FVector2d(9.0, 208.0)) == EGroundOwner::Building);
		TestTrue(TEXT("the car park its bays"), Owner(Lot.GetCenter()) == EGroundOwner::Parking);
		TestTrue(TEXT("nobody the back garden"), Owner(FVector2d(100.0, 125.0)) == EGroundOwner::Open);
		TestTrue(TEXT("a thing may stand in the garden"), Plan->MayStand(FVector2d(100.0, 125.0)));
		TestFalse(TEXT("not in the street"), Plan->MayStand(FVector2d(100.0, 187.0)));
		TestTrue(TEXT("a car park's own lamp may stand in it, nothing else"), Plan->MayStand(Lot.GetCenter(), 0.3, FGroundPlan::OnParking) && !Plan->MayStand(Lot.GetCenter()));
		if (TestTrue(TEXT("the plan has the drives"), B->Drives.Num() == Mouths.Num() && !B->Drives.IsEmpty()))
		{
			const FVector2d Mid = B->Drives[0].C;
			TestTrue(TEXT("a drive owns its slab"), Owner(Mid) == EGroundOwner::Driveway);
			TestTrue(TEXT("a car may stand in it, a hydrant not"), Plan->MayStand(Mid, 0.3, FGroundPlan::OnDrive) && !Plan->MayStand(Mid));
		}
		FString First;
		TestEqual(TEXT("the plan's own count of things on paving, as logged for every tile"), Plan->CountOnPaving(First), 0);
		if (!First.IsEmpty()) AddInfo(First);
	}

	// Who wins where two overlap is written once, in seam-web.json; the plan's order must be the same.
	FString Text;
	TSharedPtr<FJsonObject> Json;
	FFileHelper::LoadFileToString(Text, *FPaths::Combine(FPaths::ProjectDir(), TEXT("data/knowledge/seam-web.json")));
	const TSharedPtr<FJsonObject>* Order = nullptr;
	if (TestTrue(TEXT("the seam web's priorities"), FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Json) && Json.IsValid() && Json->TryGetObjectField(TEXT("priority"), Order)))
	{
		struct FRow { EGroundOwner Key; const TCHAR* Value; };
		const FRow Rows[] = { { EGroundOwner::Path, TEXT("path") }, { EGroundOwner::Parking, TEXT("parking_plaza") }, { EGroundOwner::Driveway, TEXT("driveway") },
			{ EGroundOwner::Street, TEXT("road") }, { EGroundOwner::Pit, TEXT("pit_apron") }, { EGroundOwner::Track, TEXT("track") } };
		for (int32 k = 1; k < UE_ARRAY_COUNT(Rows); ++k)
		{
			TestTrue(FString::Printf(TEXT("%s is over %s in both"), Rows[k].Value, Rows[k - 1].Value),
				Rows[k].Key > Rows[k - 1].Key && (*Order)->GetNumberField(Rows[k].Value) > (*Order)->GetNumberField(Rows[k - 1].Value));
		}
	}
	return true;
}

// The graded verge past a shoulder is drawn in the road's layer; taken for road, it kept every sign, lamp and mailbox away
// from streets without a kerb.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGroundPlanVergeTest, "OSDS.World.GroundPlanVerge", OsdsStreetTest::Flags)
bool FOsdsGroundPlanVergeTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
	using namespace OsdsTileDetail;
	// A country road in open land, a street of homes with no mapped walk, and a local road that crosses both.
	constexpr double RuralY = 60.0, TownY = 400.0, CrossX = 250.0;
	FOsdsTileData Data;
	Data.Id = FIntPoint(16816, 24357);
	Data.Grid = 4;
	Data.Heights.Init(180.0f, 25);
	for (const double Y : { RuralY, TownY })
	{
		FOsdsRoadRow& Road = Data.Roads.AddDefaulted_GetRef();
		Road.Class = TEXT("tertiary"); Road.Name = Y == RuralY ? TEXT("Test Country Road") : TEXT("Test Street"); Road.WidthM = 9.0;
		Road.Points = { { 0.0, Y / SideM }, { 1.0, Y / SideM } };
	}
	FOsdsRoadRow& Cross = Data.Roads.AddDefaulted_GetRef();
	Cross.Class = TEXT("minor"); Cross.Name = TEXT("Test Avenue"); Cross.WidthM = 8.0; Cross.Points = { { CrossX / SideM, 0.0 }, { CrossX / SideM, 1.0 } };
	for (int32 k = 0; k < 33; ++k)
	{
		const double X0 = 3.0 + 15.0 * k;
		if (X0 + 12.0 > CrossX - 15.0 && X0 < CrossX + 15.0) continue;
		AddBuilding(Data, X0, TownY - 26.0, X0 + 12.0, TownY - 16.0, 6.0, TEXT("house"));
		AddBuilding(Data, X0, TownY + 16.0, X0 + 12.0, TownY + 26.0, 6.0, TEXT("house"));
	}
	// With the Seam Web, which cuts and reorders the road's faces, and without it: the plan must say the same.
	IConsoleVariable* Web = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.SeamWeb"));
	if (!TestNotNull(TEXT("the seam web's switch"), Web)) return false;
	const int32 WasWeb = Web->GetInt();
	ON_SCOPE_EXIT { Web->Set(WasWeb, ECVF_SetByCode); };
	for (const int32 WebOn : { 1, 0 })
	{
		Web->Set(WebOn, ECVF_SetByCode);
		AddInfo(FString::Printf(TEXT("Seam Web %d"), WebOn));
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
		const FContext Context{ Data, *B, SideM, 41.88, -87.63, [](const FVector2d&) { return false; }, [](const FVector2d&) { return false; }, [](const FVector2d&) { return false; } };
		const TSharedRef<const FGroundPlan> Plan = GroundPlan(Context);
		int32 Asked[2] = { 0, 0 }, Refused[2] = { 0, 0 }, AsRoad = 0, OnShoulder = 0; // [0] country, [1] town
		for (const FOsdsRibbon& R : B->Roads.Ribbons)
		for (int32 s = 0; s < 2; ++s)
		for (int32 k = 1; k + 1 < R.St.Num(); ++k)
		{
			const FOsdsRibbonStation& St = R.St[k];
			const FOsdsRibbonSide& Sd = R.Sides[s];
			const EOsdsRoadEdge Edge = Sd.Edge[k];
			if (Edge == EOsdsRoadEdge::Kerb || Sd.Edge[k - 1] != Edge || Sd.Edge[k + 1] != Edge || Sd.Cut[k - 1] || Sd.Cut[k] || Sd.Cut[k + 1]) continue;
			if (FMath::Min(FVector2d::Distance(St.C, FVector2d(CrossX, RuralY)), FVector2d::Distance(St.C, FVector2d(CrossX, TownY))) < 25.0) continue;
			if (FMath::Min3(St.C.X, St.C.Y, FMath::Min(SideM - St.C.X, SideM - St.C.Y)) < 10.0) continue;
			const bool bTown = Edge == EOsdsRoadEdge::Town;
			auto At = [&](double Out) { return St.C + St.R * ((s == 0 ? -1.0 : 1.0) * (St.HalfW + Out)); };
			// Where the rules put a mailbox, a lamp, a stop sign and a road sign.
			for (const double Past : { 0.18, 0.3, 0.4, 0.6 })
			{
				const FVector2d P = At(OsdsRoadSection::EdgeWidthM(Edge) + Past);
				++Asked[bTown];
				Refused[bTown] += !Plan->MayStand(P, 0.3, FGroundPlan::OnDrive);
				AsRoad += Plan->At(P, B->TerrainHeightAt(P)).Owner == EGroundOwner::Street;
			}
			if (!bTown) OnShoulder += Plan->MayStand(At(0.6 * OsdsRoadSection::RuralShoulderM));
		}
		AddInfo(FString::Printf(TEXT("country: %d of %d spots refused; town without kerbs: %d of %d; %d lamps, %d stop signs, %d speed limits"),
			Refused[0], Asked[0], Refused[1], Asked[1], B->LampBasesCm.Num(), B->StopSigns, B->SpeedLimitSigns));
		TestTrue(TEXT("both kinds of edge were there to ask about"), Asked[0] > 400 && Asked[1] > 400);
		TestEqual(TEXT("a thing may stand on the verge of a country road"), Refused[0], 0);
		TestEqual(TEXT("and behind a paved edge in town"), Refused[1], 0);
		TestEqual(TEXT("neither is the street's"), AsRoad, 0);
		TestEqual(TEXT("the gravel shoulder still is"), OnShoulder, 0);
		TestTrue(TEXT("the street of homes is lit"), B->LampBasesCm.Num() >= 3);
		TestTrue(TEXT("stop signs on the road that crosses"), B->StopSigns >= 2);
	}
	return true;
}

#endif

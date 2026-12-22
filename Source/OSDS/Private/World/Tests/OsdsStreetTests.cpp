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
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsGeo.h"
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
	 * bBackRow: a second row of towers behind the first. One row alone is 12-17 outlines in a 250 m square, and the road
	 * network's town rule (15, OsdsRoadNetwork) then gives a kerb to the avenue's ends only. The downtown fixtures in
	 * lab/fixtures have 27 (Chicago), 44 (Seattle) and 51 (San Francisco) in the middle; two rows are 24-33.
	 */
	FOsdsTileData Downtown(bool bBackRow = false)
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
			if (!bBackRow) continue;
			AddBuilding(Data, X0, 303.0, X0 + 29.0, 333.0, 40.0, TEXT("commercial"));
			AddBuilding(Data, X0, 167.0, X0 + 29.0, 197.0, 40.0, TEXT("commercial"));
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
		const bool bAgainstWall = Q.Kind == TEXT("planter");
		const double WayM = bAgainstWall ? Off - 0.5 * Q.DepthM - (7.0 + OsdsRoadSection::GutterM + OsdsRoadSection::CurbBatterM) : 13.0 - Off - 0.5 * Q.DepthM;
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

// Lamps, hydrants and signs were set out before the driveways were known, so some stood in a drive's mouth (#289).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGroundPlanTest, "OSDS.World.GroundPlan", OsdsStreetTest::Flags)
bool FOsdsGroundPlanTest::RunTest(const FString& Parameters)
{
	using namespace OsdsStreetTest;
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
	using namespace OsdsTileDetail;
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
	return true;
}

#endif

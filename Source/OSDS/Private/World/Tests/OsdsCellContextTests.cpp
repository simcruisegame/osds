// Copyright OSDS contributors. All Rights Reserved.

#include "IImageWrapper.h"
#include "Serialization/MemoryWriter.h"
#include "Misc/FileHelper.h"
#include "HAL/PlatformMisc.h"
#include "IImageWrapperModule.h"
#include "Knowledge/OsdsClimate.h"
#include "Knowledge/OsdsRoadsideData.h"
#include "Misc/AutomationTest.h"
#include "Modules/ModuleManager.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileDetail.h"
#include "World/OsdsTileData.h"
#include "World/OsdsWorldResources.h"
#include "World/OsdsWorldSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsCellContextTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	const FIntPoint OceanDrive(18180, 27907);

	bool LoadOceanDrive(FAutomationTestBase& Test, FOsdsTileData& Data, double& Side)
	{
		FString Error;
		if (!Test.TestTrue(TEXT("tile loads"), OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(OceanDrive), Data, Error))) return false;
		Side = FOsdsWorldFrame::ForPlace(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat).TileSizeM;
		return true;
	}

	/**
	 * SYNTHETIC TEST DATA written by hand: shaped like an Overpass answer, not OpenStreetMap
	 * data. The road way follows the ribbon it is made from (its points turned into lon/lat).
	 */
	FString SyntheticOverpass(const FIntPoint& Tile, double Side, const FOsdsRibbon& Ribbon, int32 MidIndex, bool bReversed)
	{
		FString Geometry;
		const int32 N = Ribbon.St.Num();
		for (int32 k = 0; k < N; ++k)
		{
			const FOsdsRibbonStation& S = Ribbon.St[bReversed ? N - 1 - k : k];
			double Lon, Lat;
			OsdsGeo::TileToLonLat(FVector2d(Tile.X, Tile.Y) + S.C / Side, Lon, Lat);
			Geometry += FString::Printf(TEXT("%s{\"lat\":%.8f,\"lon\":%.8f}"), k ? TEXT(",") : TEXT(""), Lat, Lon);
		}
		const FOsdsRibbonStation& Mid = Ribbon.St[MidIndex];
		auto LonLatAt = [&](const FVector2d& P, double& Lat, double& Lon) { OsdsGeo::TileToLonLat(FVector2d(Tile.X, Tile.Y) + P / Side, Lon, Lat); };
		double LampLat, LampLon, RailLat0, RailLon0, RailLat1, RailLon1;
		// A lamp 1.5 m beyond the right edge, a guard rail 2 m beyond the left edge, both at the middle.
		LonLatAt(Mid.C + Mid.R * (Mid.HalfW + 1.5), LampLat, LampLon);
		LonLatAt(Mid.C - Mid.R * (Mid.HalfW + 2.0) - Mid.T * 10.0, RailLat0, RailLon0);
		LonLatAt(Mid.C - Mid.R * (Mid.HalfW + 2.0) + Mid.T * 10.0, RailLat1, RailLon1);
		// sidewalk=right of the way's own direction: right of the ribbon when the way runs with it.
		return FString::Printf(TEXT(R"json({"elements":[
			{"type":"way","id":4242,"tags":{"highway":"tertiary","name":"Synthetic Way","surface":"concrete","smoothness":"good","sidewalk":"right","lit":"no","maxspeed":"35 mph"},"geometry":[%s]},
			{"type":"way","id":77,"tags":{"barrier":"guard_rail"},"geometry":[{"lat":%.8f,"lon":%.8f},{"lat":%.8f,"lon":%.8f}]},
			{"type":"node","id":9001,"lat":%.8f,"lon":%.8f,"tags":{"highway":"street_lamp"}},
			{"type":"node","id":9002,"lat":%.8f,"lon":%.8f,"tags":{"shop":"bakery","name":"Test Bakery","brand":"Test Brand","brand:wikidata":"Q0"}},
			{"type":"node","id":9002,"lat":%.8f,"lon":%.8f,"tags":{"shop":"bakery","name":"Test Bakery"}}]})json"),
			*Geometry, RailLat0, RailLon0, RailLat1, RailLon1, LampLat, LampLon, LampLat, LampLon, LampLat, LampLon);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsContextStableTest, "OSDS.World.Context.SameRecordTwoBuilds", OsdsCellContextTest::Flags)
bool FOsdsContextStableTest::RunTest(const FString& Parameters)
{
	// The same place gives the same record and the same seeds on two builds (the cache cleared in between).
	FOsdsTileData Data;
	double Side;
	if (!OsdsCellContextTest::LoadOceanDrive(*this, Data, Side)) return false;
	OsdsCellContext::ClearCache();
	const TSharedRef<FOsdsTileBuild> A = OsdsTileBuilder::Build(Data, Side);
	OsdsCellContext::ClearCache();
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, Side);
	if (!TestTrue(TEXT("both builds have a record"), A->Context.IsValid() && B->Context.IsValid())) return false;
	const FOsdsTileContext& Ca = *A->Context;
	const FOsdsTileContext& Cb = *B->Context;
	AddInfo(Ca.Describe(4));
	TestTrue(TEXT("hundreds of cells"), Ca.Cells.Num() > 50);
	TestEqual(TEXT("same cell count"), Ca.Cells.Num(), Cb.Cells.Num());
	TestTrue(TEXT("same data hash"), Ca.DataHash == Cb.DataHash);
	TestTrue(TEXT("same tile seed"), Ca.TileSeed == Cb.TileSeed);
	int32 Diff = 0;
	TSet<uint32> Seeds;
	for (int32 i = 0; i < FMath::Min(Ca.Cells.Num(), Cb.Cells.Num()); ++i)
	{
		const FOsdsCellContext& X = Ca.Cells[i];
		const FOsdsCellContext& Y = Cb.Cells[i];
		Diff += X.Seed != Y.Seed || X.Surface != Y.Surface || X.Sides[0].LandUse != Y.Sides[0].LandUse || X.Sides[1].LandUse != Y.Sides[1].LandUse
			|| X.Lit != Y.Lit || FMath::Abs(X.S0 - Y.S0) > 1e-6;
		Seeds.Add(X.Seed);
	}
	TestEqual(TEXT("no cell differs"), Diff, 0);
	TestTrue(TEXT("cells have their own seeds"), Seeds.Num() > Ca.Cells.Num() * 9 / 10);
	TestEqual(TEXT("same grass dryness"), Ca.GrassDry, Cb.GrassDry);
	TestFalse(TEXT("a climate"), Ca.Climate.IsNone());
	TestTrue(TEXT("coconut palms on Ocean Drive"), Ca.SpeciesWeight(TEXT("cocos_nucifera")) > 0.9f);

	// The cache: a third build of the same data returns the stored record.
	bool bHit = false;
	const OsdsCellContext::FInputs In{ Data, A->Roads, Side, 25.78, -80.13, Ca.Month, nullptr };
	const TSharedRef<const FOsdsTileContext, ESPMode::ThreadSafe> Again = OsdsCellContext::ForBuild(In, &bHit);
	TestTrue(TEXT("third build hits the cache"), bHit);
	TestTrue(TEXT("cached record has the same seeds"), Again->Cells.Num() > 0 && Ca.Cells.Num() > 0 && Again->Cells[0].Seed == Ca.Cells[0].Seed);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsContextReadyTest, "OSDS.World.Context.ReadyBefore300m", OsdsCellContextTest::Flags)
bool FOsdsContextReadyTest::RunTest(const FString& Parameters)
{
	// The record is baked inside the tile build, so it is ready when the tile is. Tiles
	// stream one ring round the car's tile (OsdsTileManager RingRadius 1): a tile starts
	// building at least one tile width before the car can reach it. At 100 km/h it must
	// finish with 300 m to spare.
	FOsdsTileData Data;
	double Side;
	if (!OsdsCellContextTest::LoadOceanDrive(*this, Data, Side)) return false;
	OsdsCellContext::ClearCache();
	const double T0 = FPlatformTime::Seconds();
	const TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, Side);
	const double BuildS = FPlatformTime::Seconds() - T0;
	if (!TestTrue(TEXT("record built"), Build->Context.IsValid())) return false;
	const FOsdsTileContext& C = *Build->Context;
	int32 Uncovered = 0;
	for (int32 r = 0; r < Build->Roads.Ribbons.Num(); ++r)
	{
		const FOsdsRibbon& R = Build->Roads.Ribbons[r];
		if (R.St.Num() < 2 || R.Length() < 0.5) continue;
		const FIntPoint Range = C.RibbonCells.IsValidIndex(r) ? C.RibbonCells[r] : FIntPoint(0, 0);
		if (Range.Y == 0) { ++Uncovered; continue; }
		const double Covered = C.Cells[Range.X + Range.Y - 1].S1 - C.Cells[Range.X].S0;
		if (FMath::Abs(Covered - R.Length()) > 0.01) ++Uncovered;
		for (int32 i = Range.X; i < Range.X + Range.Y; ++i) if (C.Cells[i].S1 - C.Cells[i].S0 > OsdsCellContext::CellM * 1.05) ++Uncovered; // 5 degree bands
	}
	TestEqual(TEXT("every road covered by cells of about 32 m"), Uncovered, 0);
	const double Speed = 100.0 / 3.6;
	for (const double Lat : { 25.78, 35.48, 45.0 })
	{
		const double Spare = OsdsGeo::TileSizeMetres(Lat) - Speed * BuildS;
		AddInfo(FString::Printf(TEXT("lat %.1f: tile %.0f m, build %.0f ms (record %.2f ms), %.0f m to spare"), Lat, OsdsGeo::TileSizeMetres(Lat), BuildS * 1000.0, C.BakeMs, Spare));
		// Asserted for the hero roads' latitudes; farther north the spare is reported (it shrinks
		// with the tile and with a busy PC's tile build, not with the record's ~1 ms).
		if (Lat < 40.0) TestTrue(FString::Printf(TEXT("ready 300 m before the car at lat %.0f"), Lat), Spare >= 300.0);
	}
	TestTrue(TEXT("record bake under 20 ms"), C.BakeMs < 20.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadsideParseTest, "OSDS.Knowledge.Roadside.Parse", OsdsCellContextTest::Flags)
bool FOsdsRoadsideParseTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("35 mph"), OsdsRoadsideData::ParseMaxSpeedKph(TEXT("35 mph")), 56);
	TestEqual(TEXT("50"), OsdsRoadsideData::ParseMaxSpeedKph(TEXT("50")), 50);
	TestEqual(TEXT("none"), OsdsRoadsideData::ParseMaxSpeedKph(TEXT("none")), 0);
	TestTrue(TEXT("the query asks for road geometry"), OsdsRoadsideData::OverpassGeometryStatements(TEXT("(1,2,3,4)")).Contains(TEXT("out tags geom")));

	FOsdsTileData Data;
	double Side;
	if (!OsdsCellContextTest::LoadOceanDrive(*this, Data, Side)) return false;
	const TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, Side);
	// "A road": the longest ribbon with a stretch clear of other roads by 6 m (not a divided avenue).
	int32 Best = INDEX_NONE;
	auto Clearance = [&](int32 Self, const FVector2d& P)
	{
		double Min = 1e9;
		for (int32 r = 0; r < Build->Roads.Ribbons.Num(); ++r)
		{
			if (r == Self) continue;
			const FOsdsRibbon& O = Build->Roads.Ribbons[r];
			for (int32 i = 0; i + 1 < O.St.Num(); ++i)
			{
				Min = FMath::Min(Min, FVector2d::Distance(P, FMath::ClosestPointOnSegment2D(P, O.St[i].C, O.St[i + 1].C)) - FMath::Max(O.St[i].HalfW, O.St[i + 1].HalfW));
			}
		}
		return Min;
	};
	TArray<int32> Order;
	for (int32 r = 0; r < Build->Roads.Ribbons.Num(); ++r) if (Build->Roads.Ribbons[r].St.Num() >= 12) Order.Add(r);
	Order.Sort([&](int32 A, int32 B) { return Build->Roads.Ribbons[A].Length() > Build->Roads.Ribbons[B].Length(); });
	int32 Mid = INDEX_NONE;
	for (const int32 r : Order)
	{
		const FOsdsRibbon& R = Build->Roads.Ribbons[r];
		for (int32 k = R.St.Num() / 4; k + R.St.Num() / 4 < R.St.Num() && Mid == INDEX_NONE; ++k)
		{
			const FOsdsRibbonStation& S = R.St[k];
			// The lamp, the rail, and the cell's whole length must be clear of other roads.
			if (Clearance(r, S.C + S.R * (S.HalfW + 1.5)) > 6.0 && Clearance(r, S.C - S.R * (S.HalfW + 2.0)) > 6.0
				&& Clearance(r, S.C - S.T * 16.0) > 6.0 && Clearance(r, S.C + S.T * 16.0) > 6.0) Mid = k;
		}
		if (Mid != INDEX_NONE) { Best = r; break; }
	}
	if (!TestTrue(TEXT("a road with a clear stretch"), Best != INDEX_NONE)) return false;
	const FOsdsRibbon& Ribbon = Build->Roads.Ribbons[Best];
	if (!TestTrue(TEXT("a clear station"), Mid != INDEX_NONE)) return false;

	for (const bool bReversed : { false, true })
	{
		FOsdsRoadside RS;
		FString Error;
		if (!TestTrue(TEXT("parses"), OsdsRoadsideData::ParseOverpass(OsdsCellContextTest::SyntheticOverpass(Data.Id, Side, Ribbon, Mid, bReversed), RS, Error))) return false;
		TestEqual(TEXT("one road"), RS.Roads.Num(), 1);
		TestEqual(TEXT("one barrier"), RS.Barriers.Num(), 1);
		TestEqual(TEXT("a lamp and one bakery (the duplicate dropped)"), RS.Points.Num(), 2);
		if (RS.Roads.Num() != 1) return false;
		TestEqual(TEXT("sidewalk right only"), RS.Roads[0].Sidewalk[1], FString(TEXT("yes")));
		TestEqual(TEXT("no sidewalk left"), RS.Roads[0].Sidewalk[0], FString(TEXT("no")));
		TestEqual(TEXT("maxspeed"), RS.Roads[0].MaxSpeedKph, 56);
		// The cache file format keeps everything.
		FOsdsRoadside Back;
		TestTrue(TEXT("round trip"), OsdsRoadsideData::FromJson(OsdsRoadsideData::ToJson(Data.Id, RS), Back));
		TestTrue(TEXT("round trip hash"), Back.Hash() == RS.Hash());

		const OsdsCellContext::FInputs In{ Data, Build->Roads, Side, 25.78, -80.13, 11, &RS };
		FOsdsTileContext C;
		OsdsCellContext::Bake(In, C);
		const FIntPoint Range = C.RibbonCells[Best];
		int32 OnWay = 0, Concrete = 0, Unlit = 0, RightWalk = 0, LeftWalk = 0;
		for (int32 i = Range.X; i < Range.X + Range.Y; ++i)
		{
			const FOsdsCellContext& Cell = C.Cells[i];
			if (Cell.WayId != 4242) continue;
			++OnWay;
			Concrete += Cell.Surface == TEXT("concrete") && Cell.bSurfaceMapped;
			Unlit += Cell.Lit == TEXT("no") && Cell.bLitMapped;
			// The way's right is the ribbon's right when it runs with it, its left when against.
			RightWalk += Cell.Sides[bReversed ? 0 : 1].Sidewalk == TEXT("yes") && Cell.Sides[bReversed ? 0 : 1].bSidewalkMapped;
			LeftWalk += Cell.Sides[bReversed ? 1 : 0].Sidewalk == TEXT("no");
			TestTrue(TEXT("seed from way and station"), Cell.Seed == OsdsCellContext::StableSeed(4242, Cell.WayStation, FVector2d::ZeroVector, NAME_None));
		}
		AddInfo(FString::Printf(TEXT("%s: %d of %d cells on the way"), bReversed ? TEXT("reversed") : TEXT("with"), OnWay, Range.Y));
		TestTrue(TEXT("most cells matched"), OnWay >= Range.Y * 8 / 10);
		TestEqual(TEXT("surface mapped"), Concrete, OnWay);
		TestEqual(TEXT("lit mapped"), Unlit, OnWay);
		TestEqual(TEXT("sidewalk on the way's right"), RightWalk, OnWay);
		TestEqual(TEXT("no sidewalk on the way's left"), LeftWalk, OnWay);
		// The guard rail on the left, the lamp on the right, at the middle.
		const FOsdsCellContext* MidCell = C.At(Best, Ribbon.St[Mid].S);
		if (TestNotNull(TEXT("middle cell"), MidCell))
		{
			TestEqual(TEXT("guard rail left"), MidCell->Sides[0].Barrier, FName(TEXT("guard_rail")));
			TestTrue(TEXT("rail offset about 2 m"), FMath::Abs(MidCell->Sides[0].BarrierOffsetM - 2.0f) < 1.0f);
		}
		const FOsdsPlacedPoint* Lamp = C.Points.FindByPredicate([](const FOsdsPlacedPoint& P) { return P.Kind == TEXT("street_lamp"); });
		if (TestNotNull(TEXT("lamp placed"), Lamp))
		{
			const FOsdsRibbon& On = Build->Roads.Ribbons[Lamp->Ribbon];
			AddInfo(FString::Printf(TEXT("lamp on ribbon %d (%s %s, %d stations) side %d offset %.2f m; expected ribbon %d (%s %s) station %d"),
				Lamp->Ribbon, *On.Class, *On.Name, On.St.Num(), Lamp->Side, Lamp->OffsetM, Best, *Ribbon.Class, *Ribbon.Name, Mid));
			TestEqual(TEXT("lamp on its ribbon"), Lamp->Ribbon, Best);
			TestEqual(TEXT("lamp on the right"), Lamp->Side, 1);
			TestTrue(TEXT("lamp 1.5 m beyond the edge"), FMath::Abs(Lamp->OffsetM - 1.5) < 0.3);
		}
		// The street lights follow the map: a pole at the mapped lamp, and none from the spacing rule on this
		// way (it is mapped lit=no; its one mapped lamp wins over that).
		{
			FOsdsTileBuild& Lit = *Build; // the lights are added again to its props; only the lamp points are read
			Lit.StreetLights = 0;
			Lit.LampPointsCm.Reset();
			const OsdsTileDetail::FContext DX{ Data, Lit, Side, 25.78, -80.13, nullptr, nullptr, nullptr, &C };
			OsdsTileDetail::BuildStreetLights(DX);
			const FOsdsRibbonStation& M = Ribbon.St[Mid];
			const FVector2d Expected = M.C + M.R * (M.HalfW + 1.5);
			int32 AtLamp = 0, AlongWay = 0;
			for (const FVector& L : Lit.LampPointsCm)
			{
				const FVector2d P(L.X / 100.0, L.Y / 100.0);
				AtLamp += FVector2d::Distance(P, Expected) < 3.5 ? 1 : 0;
				const FOsdsRoadHit Hit = Lit.Roads.Project(Best, FMath::Clamp(Mid, 0, Ribbon.St.Num() - 2), P);
				AlongWay += (FMath::Abs(Hit.Lateral) < Hit.HalfW + 4.0 && FMath::Abs(FVector2d::Distance(P, M.C)) < 15.0) ? 1 : 0;
			}
			TestEqual(TEXT("a pole at the mapped lamp"), AtLamp, 1);
			TestEqual(TEXT("no rule poles beside it on the mapped way"), AlongWay, 1);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsClimateTest, "OSDS.Knowledge.Climate.Koppen", OsdsCellContextTest::Flags)
bool FOsdsClimateTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("Am tropical"), OsdsClimate::ClimateFact(2), FName(TEXT("climate:tropical")));
	TestEqual(TEXT("Cfa humid subtropical"), OsdsClimate::ClimateFact(OsdsClimate::KoppenFromCode(TEXT("Cfa"))), FName(TEXT("climate:humid_subtropical")));
	TestEqual(TEXT("Dfb humid continental"), OsdsClimate::ClimateFact(OsdsClimate::KoppenFromCode(TEXT("Dfb"))), FName(TEXT("climate:humid_continental")));
	TestEqual(TEXT("Dfc subarctic"), OsdsClimate::ClimateFact(OsdsClimate::KoppenFromCode(TEXT("Dfc"))), FName(TEXT("climate:subarctic")));
	TestEqual(TEXT("Csb mediterranean"), OsdsClimate::ClimateFact(OsdsClimate::KoppenFromCode(TEXT("Csb"))), FName(TEXT("climate:mediterranean")));
	// November: Tennessee's warm-season grass is turning; Miami's is green; Sydney's (south) is spring-green.
	const uint8 Cfa = OsdsClimate::KoppenFromCode(TEXT("Cfa"));
	TestTrue(TEXT("Cfa November dry-ish"), OsdsClimate::GrassDry(Cfa, NAME_None, 35.5, 11) > 0.3f);
	TestTrue(TEXT("Am November green"), OsdsClimate::GrassDry(2, NAME_None, 25.8, 11) < 0.15f);
	TestTrue(TEXT("Cfa south in November is spring"), OsdsClimate::GrassDry(Cfa, NAME_None, -33.9, 11) < 0.2f);
	// Winter dormancy: a cold-winter lawn turns straw, a summer one does not; a dry season does not
	// count (the aerial photograph already carries it, and the green left in it is evergreen).
	const uint8 Dfa = OsdsClimate::KoppenFromCode(TEXT("Dfa"));
	// Part green since 4.0 (winter lawns keep some green; the share is an estimate).
	TestTrue(TEXT("a continental winter lawn is part straw"), OsdsClimate::DormantShare(Dfa, NAME_None, 41.0, 2) > 0.3f);
	TestEqual(TEXT("and green in July"), OsdsClimate::DormantShare(Dfa, NAME_None, 41.0, 7), 0.0f);
	TestEqual(TEXT("south of the equator July is winter"), OsdsClimate::DormantShare(Dfa, NAME_None, -41.0, 8), OsdsClimate::DormantShare(Dfa, NAME_None, 41.0, 2));
	TestEqual(TEXT("a Mediterranean dry summer is not dormancy"), OsdsClimate::DormantShare(OsdsClimate::KoppenFromCode(TEXT("Csb")), NAME_None, 36.4, 7), 0.0f);
	TestEqual(TEXT("nor is a desert"), OsdsClimate::DormantShare(OsdsClimate::KoppenFromCode(TEXT("BWh")), NAME_None, 33.4, 1), 0.0f);
	TestTrue(TEXT("no dormancy leaves the class colour"), OsdsClimate::DormantGrassTint(0.0f).Equals(FLinearColor::White));
	// Leaf-off broadleaves (generative-realism loop 2): bare in a continental February, in leaf in July,
	// never in the tropics, and the Gulf coast keeps more leaves than Tennessee.
	TestEqual(TEXT("a continental February is leaf-off"), OsdsClimate::LeafOffShare(Dfa, NAME_None, 41.0, 2), 1.0f);
	TestEqual(TEXT("July is in leaf"), OsdsClimate::LeafOffShare(Dfa, NAME_None, 41.0, 7), 0.0f);
	TestEqual(TEXT("the tropics never drop"), OsdsClimate::LeafOffShare(OsdsClimate::KoppenFromCode(TEXT("Af")), NAME_None, 19.7, 1), 0.0f);
	TestTrue(TEXT("Florida keeps more leaves than Tennessee in January"),
		OsdsClimate::LeafOffShare(OsdsClimate::KoppenFromCode(TEXT("Cfa")), NAME_None, 27.0, 1) < OsdsClimate::LeafOffShare(OsdsClimate::KoppenFromCode(TEXT("Cfa")), NAME_None, 35.5, 1));
	const FLinearColor Green = OsdsScan::GroundClassColour(OsdsScan::EClass::GrassShort);
	const FLinearColor Straw = OsdsClimate::DormantGrassTint(1.0f) * Green;
	TestTrue(TEXT("straw is lighter than green grass and within the grass albedo limit"),
		Straw.GetLuminance() > 1.8f * Green.GetLuminance() && Straw.GetLuminance() <= 0.18f);
	TestTrue(TEXT("straw is warm, not green"), Straw.R > Straw.G && Straw.G > Straw.B);
	// Wild grass: coastal California in November is still cured gold (the rains have not greened it),
	// green by February; a built-up tile has no wild grass, a ranch or a race track does.
	const uint8 Csb = OsdsClimate::KoppenFromCode(TEXT("Csb"));
	TestTrue(TEXT("Csb wild grass cured in November"), OsdsClimate::WildCuredShare(Csb, NAME_None, 36.6, 11) >= 0.7f);
	TestTrue(TEXT("Csb wild grass green in February"), OsdsClimate::WildCuredShare(Csb, NAME_None, 36.6, 2) <= 0.2f);
	TestTrue(TEXT("Csb wild grass cures later than a lawn"), OsdsClimate::WildCuredShare(Csb, NAME_None, 36.6, 11) > OsdsClimate::GrassDry(Csb, NAME_None, 36.6, 11));
	TestEqual(TEXT("other climates follow GrassDry"), OsdsClimate::WildCuredShare(Dfa, NAME_None, 41.0, 1), OsdsClimate::GrassDry(Dfa, NAME_None, 41.0, 1));
	TestEqual(TEXT("a ranch tile keeps its wild grass"), OsdsClimate::WildGrassBuiltFactor(8, 500.0), 1.0f);
	TestEqual(TEXT("a suburb keeps its yards and verges"), OsdsClimate::WildGrassBuiltFactor(300, 500.0), 0.6f);
	TestTrue(TEXT("Florida turf stays green in December"), OsdsClimate::DormantShare(Cfa, NAME_None, 29.2, 12) < 0.05f);
	TestTrue(TEXT("Tennessee turf is part straw in December"), OsdsClimate::DormantShare(Cfa, NAME_None, 35.5, 12) > 0.3f);

	TestEqual(TEXT("season north"), OsdsClimate::Season(Cfa, NAME_None, 35.5, 1), FName(TEXT("season:winter")));
	TestEqual(TEXT("season south"), OsdsClimate::Season(Cfa, NAME_None, -33.9, 1), FName(TEXT("season:summer")));
	TestEqual(TEXT("Am dry season"), OsdsClimate::Season(2, NAME_None, 25.8, 1), FName(TEXT("season:dry")));
	TestEqual(TEXT("fallback from the fact"), OsdsClimate::Season(0, TEXT("climate:tropical"), 25.8, 7), FName(TEXT("season:wet")));

	// A 36 x 18 grid (10 degree cells): Cfa everywhere, a sea column at 0-10 E, Af at row 8 (10 N-0).
	TArray<uint8> Raw;
	Raw.Init(Cfa, 36 * 18);
	for (int32 y = 0; y < 18; ++y) Raw[y * 36 + 18] = 0;
	for (int32 x = 0; x < 36; ++x) if (x != 18) Raw[8 * 36 + x] = 1;
	IImageWrapperModule& Module = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	const TSharedPtr<IImageWrapper> Png = Module.CreateImageWrapper(EImageFormat::PNG);
	if (!TestTrue(TEXT("encode"), Png.IsValid() && Png->SetRaw(Raw.GetData(), Raw.Num(), 36, 18, ERGBFormat::Gray, 8))) return false;
	const TArray64<uint8> Bytes64 = Png->GetCompressed();
	const TArray<uint8> Bytes(Bytes64.GetData(), static_cast<int32>(Bytes64.Num()));
	if (!TestTrue(TEXT("test grid loads"), OsdsClimate::LoadGridForTest(Bytes))) { OsdsClimate::ResetGrid(); return false; }
	TestTrue(TEXT("Cfa at 35 N 84 W"), OsdsClimate::KoppenAt(35.5, -83.9) == Cfa);
	TestTrue(TEXT("Af at 5 N 50 W"), OsdsClimate::KoppenAt(5.0, -50.0) == 1);
	TestTrue(TEXT("a sea cell takes the nearest land"), OsdsClimate::KoppenAt(40.0, 5.0) == Cfa);
	TestTrue(TEXT("wraps at 180"), OsdsClimate::KoppenAt(40.0, 179.99) == Cfa);
	// The place graph takes the class where no region speaks (Sydney is in none).
	FOsdsFactSet F;
	OsdsPlaceGraph::Rules().RegionFacts(-33.9, 151.2, F);
	TestTrue(TEXT("Köppen fact"), F.Has(TEXT("koppen:Cfa")));
	OsdsClimate::ResetGrid();
	return true;
}

#endif

#if WITH_DEV_AUTOMATION_TESTS
#include "World/OsdsRoadCheck.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadStepsTest, "OSDS.World.RoadSteps.BundledTiles", OsdsCellContextTest::Flags)
bool FOsdsRoadStepsTest::RunTest(const FString& Parameters)
{
	// Every bundled tile (Miami Beach, the Ocean Drive pre-flight's ground): along every road's
	// centre line and wheel lines, no step over 2 cm in 0.5 m on the surface the wheels meet.
	const double Side = FOsdsWorldFrame::ForPlace(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat).TileSizeM;
	int32 Tiles = 0, Total = 0, Over5 = 0, AtFixedJunction = 0;
	double Worst = 0.0;
	for (int32 X = 18178; X <= 18181; ++X)
	for (int32 Y = 27905; Y <= 27910; ++Y)
	{
		FOsdsTileData Data;
		FString Error;
		if (!OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(FIntPoint(X, Y)), Data, Error)) continue;
		const TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, Side);
		const TArray<FOsdsRoadStep> Steps = OsdsRoadCheck::FindSteps(*Build);
		++Tiles;
		Total += Steps.Num();
		for (const FOsdsRoadStep& St : Steps)
		{
			Over5 += St.JumpCm > 5.0;
			// 5th Street into MacArthur Causeway (tile 18178_27909, about (430, 60) m): 65 cm before the
			// per-column junction fade.
			AtFixedJunction += X == 18178 && Y == 27909 && FVector2d::Distance(St.PositionM, FVector2d(430.0, 60.0)) < 12.0 && St.JumpCm > 5.0
				&& Build->Roads.Ribbons[St.Ribbon].Name == TEXT("5th Street");
		}
		if (Steps.Num() > 0)
		{
			Worst = FMath::Max(Worst, Steps[0].JumpCm);
			AddInfo(OsdsRoadCheck::Describe(*Build, Steps, 6));
		}
	}
	AddInfo(FString::Printf(TEXT("%d tiles, %d steps over 2 cm (%d over 5 cm), worst %.1f cm"), Tiles, Total, Over5, Worst));
	TestEqual(TEXT("all bundled tiles checked"), Tiles, 24);
	TestEqual(TEXT("5th Street meets MacArthur Causeway without a step"), AtFixedJunction, 0);
	// A ratchet until the rest are fixed (2026-11-14: 381 steps over 2 cm, worst 65 cm, before the
	// per-column junction fade; the remaining ones are service-road joins and grade-separated
	// overlaps with no bridge in the data). It may only go down.
	constexpr int32 MaxOver5 = 140;
	TestTrue(FString::Printf(TEXT("at most %d steps over 5 cm (was %d)"), MaxOver5, Over5), Over5 <= MaxOver5);
	return true;
}
#endif

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTerrainProbe, "OSDS.Debug.TerrainProbe", OsdsCellContextTest::Flags)
bool FOsdsTerrainProbe::RunTest(const FString& Parameters)
{
	// Debug only: builds the helper tile named by OSDS_PROBE_TILE (a saved "tile" answer) and writes its
	// natural and conditioned ground grids to Saved/terrain-probe.bin (N, side, then 2 x (N+1)^2 floats).
	const FString Path = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_PROBE_TILE"));
	if (Path.IsEmpty()) { AddInfo(TEXT("OSDS_PROBE_TILE not set: nothing to probe")); return true; }
	FOsdsTileData Data;
	FString Error;
	if (!TestTrue(Error, OsdsTileData::LoadFile(Path, Data, Error))) return false;
	double Lon, Lat;
	OsdsGeo::TileToLonLat(FVector2d(Data.Id.X + 0.5, Data.Id.Y + 0.5), Lon, Lat);
	const double Side = FOsdsWorldFrame::ForPlace(Lon, Lat).TileSizeM;
	const TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, Side);
	TArray<uint8> Bytes;
	FMemoryWriter W(Bytes);
	int32 N = Build->TerrainN;
	double S = Side;
	W << N << S;
	TArray<float> T = Build->TerrainHeights, Nat = Build->NaturalHeights;
	for (float& V : T) W << V;
	for (float& V : Nat) W << V;
	const FString Out = FPaths::ProjectSavedDir() / TEXT("terrain-probe.bin");
	FFileHelper::SaveArrayToFile(Bytes, *Out);
	AddInfo(FString::Printf(TEXT("TERRAINPROBE tile %d,%d N %d side %.1f -> %s"), Data.Id.X, Data.Id.Y, N, Side, *Out));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadStepProbe, "OSDS.Debug.RoadStepProbe", OsdsCellContextTest::Flags)
bool FOsdsRoadStepProbe::RunTest(const FString& Parameters)
{
	// Temporary probe: the surface along the worst flagged line, and which ribbons cover each point.
	const double Side = FOsdsWorldFrame::ForPlace(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat).TileSizeM;
	FOsdsTileData Data;
	FString Error;
	OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(FIntPoint(18178, 27909)), Data, Error);
	const TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, Side);
	const TArray<FOsdsRoadStep> Steps = OsdsRoadCheck::FindSteps(*Build);
	for (int32 n = 0; n < FMath::Min(3, Steps.Num()); ++n)
	{
		const FOsdsRoadStep& Worst = Steps[n];
		const FOsdsRibbon& R = Build->Roads.Ribbons[Worst.Ribbon];
		FString Text = FString::Printf(TEXT("Probe %s ribbon %d %s lane %+.1f around s %.1f (rank %d, %d stations)"), *R.Name, Worst.Ribbon, *R.Class, Worst.Lateral, Worst.S, R.Rank, R.St.Num());
		for (double S = Worst.S - 1.0; S <= Worst.S + 1.0; S += 0.1)
		{
			int32 I = 0;
			while (I + 2 < R.St.Num() && R.St[I + 1].S < S) ++I;
			const double T = FMath::Clamp((S - R.St[I].S) / FMath::Max(R.St[I + 1].S - R.St[I].S, 1e-9), 0.0, 1.0);
			const double HalfW = FMath::Lerp(R.St[I].HalfW, R.St[I + 1].HalfW, T);
			const FVector2d P = FMath::Lerp(R.St[I].C, R.St[I + 1].C, T) + FMath::Lerp(R.St[I].R, R.St[I + 1].R, T).GetSafeNormal() * (Worst.Lateral * HalfW);
			const double Own = FMath::Lerp(R.St[I].Height(Worst.Lateral * HalfW), R.St[I + 1].Height(Worst.Lateral * HalfW), T);
			double Top = 0.0;
			OsdsRoadCheck::TopSurface(*Build, P, Top);
			Text += FString::Printf(TEXT("\n  s %.1f top %.3f own %.3f |"), S, Top, Own);
			for (int32 o = 0; o < Build->Roads.Ribbons.Num(); ++o)
			{
				if (o == Worst.Ribbon) continue;
				FOsdsRoadHit Hit;
				const FOsdsRibbon& O = Build->Roads.Ribbons[o];
				// Covered by another ribbon (its own carriageway only).
				TArray<TPair<int32, int32>> Segs;
				Build->Roads.GatherSegments(P, 30.0, Segs);
				for (const TPair<int32, int32>& Sg : Segs)
				{
					if (Sg.Key != o) continue;
					const FOsdsRoadHit H = Build->Roads.Project(o, Sg.Value, P);
					if (FMath::Abs(H.Lateral) <= H.HalfW + 0.6 && FMath::Abs(H.Along) < 0.01)
					{
						Text += FString::Printf(TEXT(" r%d %s %s lat %.2f/%.2f h %.3f;"), o, *O.Class, *O.Name, H.Lateral, H.HalfW, H.Height);
						break;
					}
				}
			}
		}
		Text += FString::Printf(TEXT("\n  S0 %.1f S1 %.1f start-on-boundary %d end-on-boundary %d bridge0 %d"), R.St[0].S, R.St.Last().S, R.bStartOnBoundary, R.bEndOnBoundary, R.St[0].bBridge);
		for (const FOsdsRibbonStation& St : R.St)
		{
			if (FMath::Abs(St.S - Worst.S) > 3.0) continue;
			Text += FString::Printf(TEXT("\n  st s %.2f HL %.3f HQL %.3f HC %.3f HQR %.3f HR %.3f Z %.3f halfw %.2f bridge %d"), St.S, St.HL, St.HQL, St.HC, St.HQR, St.HR, St.Z, St.HalfW, St.bBridge);
		}
		AddInfo(Text);
	}
	return true;
}
#endif

#if WITH_DEV_AUTOMATION_TESTS
#include "World/OsdsTileManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTileBufferTest, "OSDS.World.TileManager.Buffer", OsdsCellContextTest::Flags)
bool FOsdsTileBufferTest::RunTest(const FString& Parameters)
{
	// Settle near a corner. Even a stationary driver must have the full eighth-mile buffer.
	constexpr double TileM = 432.0;
	const FVector2d Focus(0.99, 0.01);
	for (double Speed : { 0.0, 15.0, 70.0 })
	{
		FOsdsTileManager M;
		M.Reset();
		M.SetFocus(Focus, Focus + FVector2d(FOsdsTileManager::LookAheadM(Speed, 8.0, 4.0) / TileM, 0.0));
		for (int32 Step = 0; Step < M.MaxResident(); ++Step)
		{
			const auto Jobs = M.TakeRequests(Step);
			if (Jobs.IsEmpty()) break;
			for (const auto& Job : Jobs) M.Complete(Job, true, Step);
		}
		for (int32 Degree = 0; Degree < 360; ++Degree)
		{
			const double Angle = FMath::DegreesToRadians(double(Degree));
			const FVector2d Point = Focus + FVector2d(FMath::Cos(Angle), FMath::Sin(Angle)) * (201.168 / TileM);
			TestTrue(TEXT("Eighth-mile ring resident"), M.IsResident(FIntPoint(FMath::FloorToInt(Point.X), FMath::FloorToInt(Point.Y))));
		}
		if (Speed > 0.0)
		{
			TestTrue(TEXT("Forward route resident"), M.IsResident(FIntPoint(3, 0)));
			TestTrue(TEXT("Beside the forward route resident"), M.IsResident(FIntPoint(3, -1)));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHighwayLookAheadTest, "OSDS.World.TileManager.HighwayLookAhead", OsdsCellContextTest::Flags)
bool FOsdsHighwayLookAheadTest::RunTest(const FString& Parameters)
{
	// 432 m tiles (45 N) on four headings with two load slots (and the route's extra one), tiles
	// taking 4, 6 and 8 s to load, as AOsdsWorldStreamer sets the look-ahead (speed x (2 x load + 4 s)):
	// at 130 km/h (reached at once) each tile must be resident at least 4 s before the car crosses
	// into it (at 50 km/h at least 201.168 m before); at 250 and 320 km/h, reached at 6 m/s^2 (estimate: a C8 takes about 11 s to 250 km/h),
	// at least 2 s before.
	constexpr double Dt = 0.1;
	struct FCase { double Kmh; double Accel; double MinReadyS; };
	const FCase Cases[] = { { 50.0, 1e9, 201.168 / (50.0 / 3.6) + 2.0 * Dt }, { 130.0, 1e9, 4.0 }, { 250.0, 6.0, 2.0 }, { 320.0, 6.0, 2.0 } };
	const double TileM = 432.0;
	const FVector2d Headings[] = { FVector2d(1.0, 0.0), FVector2d(0.7071, 0.7071), FVector2d(0.9397, 0.342), FVector2d(0.5, -0.866) };
	for (const FCase& Case : Cases)
	for (const double LoadS : { 4.0, 6.0, 8.0 })
	for (const FVector2d& Heading : Headings)
	{
		FOsdsTileManager M;
		M.MaxInFlight = 2;
		M.Reset();
		TMap<FIntPoint, double> ReadyAt;
		TArray<TPair<double, FOsdsTileJobTicket>> Jobs;
		FVector2d Pos(0.37 * TileM, 0.61 * TileM);
		double Worst = 1e9, Speed = 0.0;
		int32 MaxJobs = 0;
		FIntPoint Last(MAX_int32, MAX_int32);
		for (double T = 0.0; T < 260.0; T += Dt)
		{
			const bool bMoving = T >= 30.0; // a drive starts standing still
			if (bMoving)
			{
				Speed = FMath::Min(Case.Kmh / 3.6, Speed + Case.Accel * Dt);
				Pos += Heading * Speed * Dt;
			}
			const FVector2d Focus = Pos / TileM;
			const FVector2d Ahead = (Pos + Heading * FOsdsTileManager::LookAheadM(Speed, LoadS, 4.0)) / TileM;
			M.SetFocus(Focus, Ahead);
			M.TakeEvictions();
			for (const FOsdsTileJobTicket& Tk : M.TakeRequests(T)) Jobs.Add(TPair<double, FOsdsTileJobTicket>(T + LoadS, Tk));
			MaxJobs = FMath::Max(MaxJobs, M.NumInFlight());
			for (int32 j = Jobs.Num() - 1; j >= 0; --j)
			{
				if (Jobs[j].Key > T) continue;
				if (M.Complete(Jobs[j].Value, true, T)) ReadyAt.Add(Jobs[j].Value.Tile, T);
				Jobs.RemoveAt(j);
			}
			const FIntPoint Here(FMath::FloorToInt(Focus.X), FMath::FloorToInt(Focus.Y));
			if (bMoving && Here != Last)
			{
				const double* Ready = ReadyAt.Find(Here);
				Worst = FMath::Min(Worst, Ready && M.IsResident(Here) ? T - *Ready : -1.0);
			}
			Last = Here;
		}
		const FString What = FString::Printf(TEXT("%.0f km/h, %.0f s loads, heading (%.2f, %.2f)"), Case.Kmh, LoadS, Heading.X, Heading.Y);
		AddInfo(FString::Printf(TEXT("%s: worst %.1f s ready before the car, at most %d jobs"), *What, Worst, MaxJobs));
		TestTrue(FString::Printf(TEXT("ready %.0f s ahead at %s"), Case.MinReadyS, *What), Worst >= Case.MinReadyS - 2.0 * Dt);
		TestTrue(FString::Printf(TEXT("jobs bounded at %s"), *What), MaxJobs <= M.MaxJobs());
	}
	return true;
}
#endif

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadRouteTest, "OSDS.World.TileManager.RoadAhead", OsdsCellContextTest::Flags)
bool FOsdsRoadRouteTest::RunTest(const FString& Parameters)
{
	// A road that bends north a little way ahead of a car driving east (the drives of 2026-12-22: the car met a tile
	// that was not there, while tiles it never drove on were built). It is known only to the end of the built tile (0,-1).
	const FVector2d Car(0.5, 0.5), Straight(3.0, 0.5);
	const TArray<FVector2d> Road = { FVector2d(0.45, 0.5), FVector2d(0.9, 0.5), FVector2d(0.9, -0.05), FVector2d(0.9, -0.95) };
	FOsdsTileManager Line, Bend;
	for (FOsdsTileManager* M : { &Line, &Bend })
	{
		M->Reset();
		if (M == &Bend) M->SetRoad(Road);
		M->SetFocus(Car, Straight);
	}
	TestTrue(TEXT("no road known: the straight line, as before"), Line.IsOnRoute(FIntPoint(2, 0)) && !Line.IsOnRoute(FIntPoint(0, -1)));
	TestTrue(TEXT("the tile round the bend is on the route"), Bend.IsOnRoute(FIntPoint(0, -1)));
	TestTrue(TEXT("so is the one past the road's known end"), Bend.IsOnRoute(FIntPoint(0, -2)));
	TestFalse(TEXT("the field straight ahead is not"), Bend.IsOnRoute(FIntPoint(2, 0)));
	TArray<FIntPoint> Order;
	for (int32 Step = 0; Step < 8; ++Step)
	{
		for (const FOsdsTileJobTicket& Job : Bend.TakeRequests(Step)) { if (Bend.IsOnRoute(Job.Tile)) Order.Add(Job.Tile); Bend.Complete(Job, true, Step); }
	}
	if (TestTrue(TEXT("route tiles asked for"), Order.Num() >= 3))
	{
		TestTrue(TEXT("in the order the car meets them"), Order[0] == FIntPoint(0, 0) && Order[1] == FIntPoint(0, -1) && Order[2] == FIntPoint(0, -2));
	}

	// A car far from the road given a second ago, and one that stands: no road.
	Bend.SetFocus(FVector2d(1.6, 0.5), FVector2d(4.0, 0.5));
	TestTrue(TEXT("off the road: the straight line again"), Bend.IsOnRoute(FIntPoint(3, 0)));

	// A tile that fails again and again on the road is asked for every 15 s; one beside it waits longer each time.
	auto Waits = [](bool bSoon)
	{
		FOsdsTileManager M;
		M.bRetryRouteSoon = bSoon;
		M.Reset();
		M.SetFocus(FVector2d(0.5, 0.5), FVector2d(1.9, 0.5));
		TArray<double> Asked;
		for (double T = 0.0; T < 100.0; T += 1.0)
		{
			for (const FOsdsTileJobTicket& Job : M.TakeRequests(T))
			{
				const bool bNext = Job.Tile == FIntPoint(1, 0);
				if (bNext) Asked.Add(T);
				M.Complete(Job, !bNext, T);
			}
		}
		return Asked.Num();
	};
	TestEqual(TEXT("doubled waits: at 0, 15 and 45 s"), Waits(false), 3);
	TestEqual(TEXT("on the route: at 0, 15, 30, 45, 60, 75 and 90 s"), Waits(true), 7);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFallbackGroundTest, "OSDS.World.TileManager.FallbackGround", OsdsCellContextTest::Flags)
bool FOsdsFallbackGroundTest::RunTest(const FString& Parameters)
{
	// A failed tile between built neighbours: its slab sits at the mean height of the edges they
	// share with it; with no neighbour, at the default (the car's height).
	FOsdsTileBuild East, North;
	East.TerrainN = 2;
	East.TerrainHeights = { 10.f, 50.f, 50.f,   12.f, 50.f, 50.f,   14.f, 50.f, 50.f }; // west column 10, 12, 14
	North.TerrainN = 2;
	North.TerrainHeights = { 90.f, 90.f, 90.f,   90.f, 90.f, 90.f,   20.f, 22.f, 24.f }; // south row 20, 22, 24
	const FIntPoint Hole(100, 200);
	auto Find = [&](const FIntPoint& T) -> const FOsdsTileBuild*
	{
		if (T == Hole + FIntPoint(1, 0)) return &East;
		if (T == Hole + FIntPoint(0, -1)) return &North;
		return nullptr;
	};
	int32 Neighbours = 0;
	const double H = OsdsFallbackGround::HeightM(Hole, Find, -5.0, &Neighbours);
	TestEqual(TEXT("two built neighbours"), Neighbours, 2);
	TestEqual(TEXT("mean of the shared edges"), H, (10.0 + 12.0 + 14.0 + 20.0 + 22.0 + 24.0) / 6.0, 1e-6);
	TestEqual(TEXT("no neighbour: the default"), OsdsFallbackGround::HeightM(FIntPoint(0, 0), [](const FIntPoint&) -> const FOsdsTileBuild* { return nullptr; }, -5.0), -5.0, 1e-9);
	return true;
}
#endif

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTextureSeamTest, "OSDS.World.TextureSeam", OsdsCellContextTest::Flags)
bool FOsdsTextureSeamTest::RunTest(const FString& Parameters)
{
	// The ground materials' surface metres: local + TextureAnchorM. Across every border the two
	// sides must differ by a whole number of anchor periods (1664 m), and every pattern period
	// the shaders use (SeamCode's QP, the 26-cell hex lattices, the noise cells) must divide it,
	// so the grass, sand, asphalt, concrete and paint patterns and the detail kit continue
	// across the border (2026-11-14 review, P0: with the old 64 m anchor most of them jumped).
	const double P = OsdsTileBuilder::TextureAnchorPeriodM;
	int32 Bad = 0;
	for (const double Lat : { 19.7, 25.78, 35.48, 46.9, 61.2 })
	{
		const double S = OsdsGeo::TileSizeMetres(Lat);
		for (const FIntPoint Tile : { FIntPoint(18180, 27907), FIntPoint(8000, 24000), FIntPoint(65000, 100), FIntPoint(1, 65534) })
		for (const FIntPoint Step : { FIntPoint(1, 0), FIntPoint(0, 1) })
		{
			const FVector2d A = OsdsTileBuilder::TextureAnchorM(Tile, S);
			const FVector2d B = OsdsTileBuilder::TextureAnchorM(Tile + Step, S);
			const double Diff = Step.X ? A.X + S - B.X : A.Y + S - B.Y;
			const double K = Diff / P;
			if (FMath::Abs(K - FMath::RoundToDouble(K)) > 1e-6) { ++Bad; AddError(FString::Printf(TEXT("lat %.1f tile %d,%d: anchor jumps by %.6f m"), Lat, Tile.X, Tile.Y, Diff)); }
			TestTrue(TEXT("anchor in [0, period)"), A.X >= 0.0 && A.X < P && A.Y >= 0.0 && A.Y < P);
		}
	}
	// The pattern sizes in SeamCode's quantiser (the shader's QP: P / round(P / t)).
	for (const double T : { 2.3, 9.7, 2.9, 5.0 * 7.37, 3.1, 23.0, 2.6, 61.0, 1.9, 17.0, 9.0, 26.0 * 1.7, 26.0 * 1.0, 26.0 * 1.2, 26.0 * 1.5 })
	{
		const double Q = P / FMath::Max(FMath::RoundToDouble(P / T), 1.0);
		TestTrue(FString::Printf(TEXT("%.2f m quantised to %.4f m (within 6 %%)"), T, Q), FMath::Abs(Q / T - 1.0) < 0.06);
	}
	TestEqual(TEXT("no border jumps"), Bad, 0);

	// The field noise (MakeFieldNoise) the grass field and the steep ground read instead of
	// hashing per pixel: periodic over the texture (so whole repeats per anchor period continue
	// across borders), as smooth across its wrap as inside, mean near 0.5, channels independent.
	{
		const int32 N = 256; // the same lattice at a quarter of the game's 1024 texels
		double Sum[4] = {}, Cross = 0.0, Wrap = 0.0, Inner = 0.0;
		for (int32 Y = 0; Y < N; Y += 3)
		for (int32 X = 0; X < N; X += 3)
		{
			for (int32 C = 0; C < 4; ++C) Sum[C] += UOsdsWorldResources::FieldNoiseValue(N, C, X, Y);
			Cross += (UOsdsWorldResources::FieldNoiseValue(N, 0, X, Y) - 0.5) * (UOsdsWorldResources::FieldNoiseValue(N, 1, X, Y) - 0.5);
		}
		const double Count = FMath::Square((N + 2) / 3);
		for (int32 C = 0; C < 4; ++C) TestTrue(FString::Printf(TEXT("field noise channel %d mean %.3f"), C, Sum[C] / Count), FMath::Abs(Sum[C] / Count - 0.5) < 0.05);
		TestTrue(FString::Printf(TEXT("field noise channels independent (covariance %.4f)"), Cross / Count), FMath::Abs(Cross / Count) < 0.004);
		for (int32 Y = 0; Y < N; ++Y)
		{
			TestEqual(TEXT("field noise periodic"), UOsdsWorldResources::FieldNoiseValue(N, 2, Y, N + 5), UOsdsWorldResources::FieldNoiseValue(N, 2, Y, 5));
			Wrap = FMath::Max(Wrap, (double)FMath::Abs(UOsdsWorldResources::FieldNoiseValue(N, 0, N - 1, Y) - UOsdsWorldResources::FieldNoiseValue(N, 0, 0, Y)));
			Inner = FMath::Max(Inner, (double)FMath::Abs(UOsdsWorldResources::FieldNoiseValue(N, 0, N / 2 - 1, Y) - UOsdsWorldResources::FieldNoiseValue(N, 0, N / 2, Y)));
		}
		TestTrue(FString::Printf(TEXT("field noise as smooth across its wrap (%.3f) as inside (%.3f)"), Wrap, Inner), Wrap <= 1.5 * Inner + 0.01);
		// The shader's frequencies (FGF.NS): a whole number of 256-cell repeats per 1664 m, near the size asked for.
		for (const double F : { 2.2, 1.0 / 6.5, 1.0 / 1.6 })
		{
			const double Repeats = FMath::Max(FMath::RoundToDouble(F * P / 256.0), 1.0), Q = Repeats * 256.0 / P;
			TestTrue(FString::Printf(TEXT("%.3f cells a metre quantised to %.3f (within 8 %%)"), F, Q), FMath::Abs(Q / F - 1.0) < 0.08);
		}
	}
	return true;
}
#endif

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRuralSectionTest, "OSDS.World.RuralCrossSection", OsdsCellContextTest::Flags)
bool FOsdsRuralSectionTest::RunTest(const FString& Parameters)
{
	// A rural road along a 20 % hillside (the ground rises to the north): beyond the uphill
	// shoulder the ground drops into a ditch (foreslope 1:4, about 0.45 m deep) before the cut
	// rises back to the hill; far out the natural ground is untouched.
	constexpr double Side = 550.0;
	const int32 Grid = 64;
	FString H;
	for (int32 j = 0; j <= Grid; ++j)
	for (int32 i = 0; i <= Grid; ++i)
	{
		const double South = (j / double(Grid)) * Side;
		if (!H.IsEmpty()) H += TEXT(",");
		H += FString::Printf(TEXT("%.3f"), 100.0 + 0.2 * (0.5 * Side - South));
	}
	FOsdsTileData Data;
	FString Error;
	const FString Json = FString::Printf(TEXT("{\"id\":[300,600],\"grid\":%d,\"h\":[%s],\"roads\":[[\"secondary\",0,\"Hill Road\",[[0.05,0.5],[0.95,0.5]],7]]}"), Grid, *H);
	if (!TestTrue(FString::Printf(TEXT("synthetic tile parses (%s)"), *Error), OsdsTileData::Parse(Json, Data, Error))) return false;
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, Side);
	FOsdsRoadHit Hit;
	const FVector2d Mid(0.5 * Side, 0.5 * Side);
	if (!TestTrue(TEXT("the road is there"), B->Roads.FindNearest(Mid, 10.0, Hit))) return false;
	const FOsdsRibbon& R = B->Roads.Ribbons[Hit.Ribbon];
	const FOsdsRibbonStation& St = R.St[Hit.Station];
	// The uphill side: -y (north). Which ribbon side that is depends on the station direction.
	const int32 Up = FVector2d::DotProduct(St.R, FVector2d(0.0, -1.0)) > 0.0 ? 1 : 0;
	TestTrue(TEXT("a rural edge"), R.Sides[Up].Edge.IsValidIndex(Hit.Station) && R.Sides[Up].Edge[Hit.Station] == EOsdsRoadEdge::Rural);
	double Outer = 0.0, OuterH = 0.0;
	B->Roads.OuterEdge(Hit.Ribbon, Hit.Station, Up, Outer, OuterH);
	const FVector2d Dir = St.R * (Up == 1 ? 1.0 : -1.0);
	double Lowest = 1e9, LowestD = 0.0;
	for (double D = 0.5; D <= 5.0; D += 0.25)
	{
		const double Z = B->TerrainHeightAt(St.C + Dir * (Outer + D));
		if (Z < Lowest) { Lowest = Z; LowestD = D; }
	}
	const double FarD = 25.0;
	const FVector2d FarP = St.C + Dir * (Outer + FarD);
	const double Far = B->TerrainHeightAt(FarP), FarNatural = Data.HeightAtUnit(FarP / Side);
	AddInfo(FString::Printf(TEXT("shoulder %.2f m; ditch %.2f m below it at %.1f m out; 25 m out %.2f m (natural %.2f)"), OuterH, OuterH - Lowest, LowestD, Far, FarNatural));
	TestTrue(TEXT("a ditch below the shoulder on the uphill side"), OuterH - Lowest > 0.25 && OuterH - Lowest < 0.9);
	TestTrue(TEXT("the hill untouched 25 m out"), FMath::Abs(Far - FarNatural) < 0.3);
	return true;
}
#endif

#if WITH_DEV_AUTOMATION_TESTS
#include "World/OsdsTileDetail.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoofColourTest, "OSDS.World.Buildings.RoofColourFromAerial", OsdsCellContextTest::Flags)
bool FOsdsRoofColourTest::RunTest(const FString& Parameters)
{
	// A synthetic zoom-14 photograph (1024 px, about 2.1 m a pixel): grass, with a red roof
	// 40 m square in the middle of the tile. The roof's colour is read from inside its outline,
	// kept red, and clamped to a roof's saturation and albedo; a 3 m shed is too small to read.
	constexpr double Side = 550.0;
	FOsdsTileData Data;
	Data.Id = FIntPoint(400, 800); // the north-west cell of zoom-14 tile (100, 200)
	FOsdsTileBuild Build;
	FOsdsAerialImage Img;
	Img.Width = Img.Height = 1024;
	Img.Pixels.Init(FColor(70, 110, 45), 1024 * 1024);
	const double PxM = Side * 4.0 / 1024.0;
	for (int32 y = 0; y < 1024; ++y)
	for (int32 x = 0; x < 1024; ++x)
	{
		const double Mx = (x + 0.5) * PxM, My = (y + 0.5) * PxM; // metres in this tile (cell 0,0)
		if (Mx > 255.0 && Mx < 295.0 && My > 255.0 && My < 295.0) Img.Pixels[y * 1024 + x] = FColor(200, 60, 50);
	}
	const OsdsTileDetail::FContext X{ Data, Build, Side, 25.0, -80.0, {}, {}, {}, nullptr, &Img };
	const TArray<FVector2d> Roof = { FVector2d(255, 255), FVector2d(295, 255), FVector2d(295, 295), FVector2d(255, 295) };
	FLinearColor C;
	if (!TestTrue(TEXT("a roof colour is read"), OsdsTileDetail::RoofColourFromAerial(X, Roof, C))) return false;
	const float L = 0.2126f * C.R + 0.7152f * C.G + 0.0722f * C.B;
	const float Sat = (FMath::Max3(C.R, C.G, C.B) - FMath::Min3(C.R, C.G, C.B)) / FMath::Max3(C.R, C.G, C.B);
	AddInfo(FString::Printf(TEXT("roof %.3f %.3f %.3f, luminance %.3f, saturation %.2f"), C.R, C.G, C.B, L, Sat));
	TestTrue(TEXT("still red"), C.R > C.G && C.R > C.B);
	TestTrue(TEXT("saturation clamped"), Sat <= 0.451f);
	TestTrue(TEXT("albedo in the roof range"), L >= 0.039f && L <= 0.601f);
	const TArray<FVector2d> Shed = { FVector2d(100, 100), FVector2d(103, 100), FVector2d(103, 103), FVector2d(100, 103) };
	TestFalse(TEXT("a 3 m shed is too small to read"), OsdsTileDetail::RoofColourFromAerial(X, Shed, C));
	const OsdsTileDetail::FContext NoPhoto{ Data, Build, Side, 25.0, -80.0, {}, {}, {}, nullptr, nullptr };
	TestFalse(TEXT("no photograph: the rules"), OsdsTileDetail::RoofColourFromAerial(NoPhoto, Roof, C));
	// The sharp photograph of the tile alone wins over the blurred one: a grey roof, its south half under a tree, a
	// shaded strip, a red gutter round the edge. None of those colour it; a roof all under leaves is left to the rules.
	FOsdsAerialImage Own;
	Own.Width = Own.Height = 1024;
	Own.Pixels.Init(FColor(70, 110, 45), 1024 * 1024);
	for (int32 y = 0; y < 1024; ++y)
	for (int32 x = 0; x < 1024; ++x)
	{
		const double Mx = (x + 0.5) * Side / 1024.0, My = (y + 0.5) * Side / 1024.0;
		if (Mx < 255.0 || Mx > 295.0 || My < 255.0 || My > 295.0) continue;
		const double Edge = FMath::Min(FMath::Min(Mx - 255.0, 295.0 - Mx), FMath::Min(My - 255.0, 295.0 - My));
		Own.Pixels[y * 1024 + x] = Edge < 1.0 ? FColor(200, 40, 40) : My > 277.0 ? FColor(60, 95, 40) : Mx < 263.0 ? FColor(30, 30, 34) : FColor(150, 150, 150);
	}
	const OsdsTileDetail::FContext Both{ Data, Build, Side, 25.0, -80.0, {}, {}, {}, nullptr, &Img, &Own };
	FLinearColor Sharp;
	TestTrue(TEXT("the sharp photograph is read"), OsdsTileDetail::RoofColourFromAerial(Both, Roof, Sharp));
	TestTrue(*FString::Printf(TEXT("the open grey roof, not its edge, tree or shade (%.3f %.3f %.3f)"), Sharp.R, Sharp.G, Sharp.B), Sharp.Equals(FLinearColor::FromSRGBColor(FColor(150, 150, 150)), 0.01f));
	const TArray<FVector2d> Grove = { FVector2d(400, 400), FVector2d(420, 400), FVector2d(420, 420), FVector2d(400, 420) };
	TestFalse(TEXT("a roof under leaves gives no colour"), OsdsTileDetail::RoofColourFromAerial(Both, Grove, Sharp));
	const FLinearColor Fallback(0.1f, 0.2f, 0.3f);
	const FLinearColor Mapped(FColor::FromHex(TEXT("AABBCC")));
	TestTrue(TEXT("short mapped hex"), OsdsTileDetail::ResolveRoofColour(NoPhoto, Roof, TEXT("#abc"), true, Fallback).Equals(Mapped));
	TestTrue(TEXT("long mapped hex"), OsdsTileDetail::ResolveRoofColour(NoPhoto, Roof, TEXT("#AaBbCc"), true, Fallback).Equals(Mapped));
	TestTrue(TEXT("photo beats mapped"), OsdsTileDetail::ResolveRoofColour(X, Roof, TEXT("#00ff00"), true, Fallback).Equals(C));
	TestTrue(TEXT("no aerial for floating"), OsdsTileDetail::ResolveRoofColour(X, Roof, TEXT("#abc"), false, Fallback).Equals(Mapped));
	TestTrue(TEXT("small roof uses mapped"), OsdsTileDetail::ResolveRoofColour(X, Shed, TEXT("#abc"), true, Fallback).Equals(Mapped));
	TestTrue(TEXT("invalid hex uses palette"), OsdsTileDetail::ResolveRoofColour(NoPhoto, Roof, TEXT("#12g"), true, Fallback).Equals(Fallback));
	TestTrue(TEXT("missing uses palette"), OsdsTileDetail::ResolveRoofColour(NoPhoto, Roof, TEXT(""), true, Fallback).Equals(Fallback));
	TestTrue(TEXT("bad length uses palette"), OsdsTileDetail::ResolveRoofColour(NoPhoto, Roof, TEXT("#12345"), true, Fallback).Equals(Fallback));
	TestTrue(TEXT("named tag uses the building colour palette"), OsdsTileDetail::ResolveRoofColour(NoPhoto, Roof, TEXT("red"), true, Fallback).Equals(FLinearColor(FColor::FromHex(TEXT("9F4A3A")))));
	TestTrue(TEXT("unknown name uses fallback"), OsdsTileDetail::ResolveRoofColour(NoPhoto, Roof, TEXT("not-a-colour"), true, Fallback).Equals(Fallback));
	return true;
}
#endif

#if WITH_DEV_AUTOMATION_TESTS
#include "World/OsdsScan.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsScanRulesTest, "OSDS.World.Scan.RulesScan", OsdsCellContextTest::Flags)
bool FOsdsScanRulesTest::RunTest(const FString& Parameters)
{
	// The rules-only scan of the Ocean Drive tile: every cell has a class, two bakes are
	// byte-identical but for the build time, the file reads back the same, and the classes are
	// where the map puts them (carriageways, roofs, water, the beach).
	FOsdsTileData Data;
	double Side;
	if (!OsdsCellContextTest::LoadOceanDrive(*this, Data, Side)) return false;
	const TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, Side);
	FOsdsTileScan A, B;
	OsdsScan::BakeRules(Data, *Build, A);
	OsdsScan::BakeRules(Data, *Build, B);
	const TArray<uint8> Ba = A.SerializeWithoutTime(), Bb = B.SerializeWithoutTime();
	TestTrue(TEXT("two bakes byte-identical (but the time)"), Ba == Bb);
	int32 Unknown = 0, Counts[64] = { 0 };
	for (const FColor& C : A.Clas) { Unknown += C.R == 0; ++Counts[C.R & 63]; }
	int32 KerbCells = 0; // a 17 cm curb is a 1 m cell's second class, rarely its first
	for (const FColor& C : A.Clas) KerbCells += C.R == 23 || C.G == 23;
	TestEqual(TEXT("every cell classed"), Unknown, 0);
	const int32 N = OsdsScan::Stored * OsdsScan::Stored;
	using OsdsScan::EClass;
	auto Share = [&](EClass C) { return 100.0 * Counts[static_cast<int32>(C)] / N; };
	AddInfo(FString::Printf(TEXT("bake %.0f ms; asphalt %.1f %%, roof %.1f %%, water %.1f %%, sand %.1f %%, grass %.1f %%, kerb %.1f %%, concrete %.1f %%; file %.2f MB"),
		A.BuildSeconds * 1000.0, Share(EClass::Asphalt), Share(EClass::Roof), Share(EClass::Water), Share(EClass::Sand), Share(EClass::GrassShort) + Share(EClass::DryGrass),
		Share(EClass::Kerb), Share(EClass::Concrete), Ba.Num() / 1048576.0));
	TestTrue(TEXT("carriageways"), Share(EClass::Asphalt) > 3.0);
	TestTrue(TEXT("roofs"), Share(EClass::Roof) > 5.0);
	TestTrue(FString::Printf(TEXT("kerbs (%.2f %% of cells hold one)"), 100.0 * KerbCells / N), 100.0 * KerbCells / N > 0.03);
	FOsdsTileScan Back;
	FString Error;
	if (TestTrue(FString::Printf(TEXT("reads back (%s)"), *Error), Back.Deserialize(A.Serialize(), Error)))
	{
		TestTrue(TEXT("round trip identical"), Back.SerializeWithoutTime() == Ba);
		TestTrue(TEXT("meta kept"), Back.Meta == A.Meta && Back.Meta.Contains(TEXT("\"scan_version\":3")));
	}
	// A cell on Ocean Drive's carriageway is asphalt.
	const FOsdsRibbon* Ocean = Build->Roads.Ribbons.FindByPredicate([](const FOsdsRibbon& R) { return R.Name == TEXT("Ocean Drive") && R.St.Num() > 10; });
	if (TestNotNull(TEXT("Ocean Drive on the tile"), Ocean))
	{
		const FIntPoint Cell = A.CellOf(Ocean->St[Ocean->St.Num() / 2].C, Side);
		TestEqual(TEXT("Ocean Drive is asphalt"), static_cast<int32>(A.ClassAt(Cell.X, Cell.Y)), static_cast<int32>(EClass::Asphalt));
	}
	TestTrue(TEXT("a bake under 1 s (a worker; about 0.3 s on an idle PC)"), A.BuildSeconds < 1.0);
	return true;
}
#endif

#if WITH_DEV_AUTOMATION_TESTS
#include "Live/OsdsAerialEye.h"
#include "Scan/OsdsScanEye.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsAerialGrassMaskTest, "OSDS.World.Scan.AerialGrassMask", OsdsCellContextTest::Flags)
bool FOsdsAerialGrassMaskTest::RunTest(const FString&)
{
	using namespace OsdsScan;
	FOsdsTileScan Scan;
	Scan.Clas.Init(FColor(static_cast<uint8>(EClass::BareSoil), 0, 255, 96), Stored * Stored);
	Scan.Albd.Init(FColor::Black, Stored * Stored);
	const auto SetClass = [&](int32 X, int32 Y, EClass Kind)
	{
		Scan.Clas[Scan.Index(Guard + X, Guard + Y)].R = static_cast<uint8>(Kind);
	};
	const int32 Middle = Cells / 2;
	SetClass(Middle - 1, Middle, EClass::Asphalt);
	SetClass(Middle + 1, Middle, EClass::Water);
	FOsdsScanChannel Grass;
	Grass.Name = TEXT("surface_logits_grass_short");
	Grass.Size = Stored;
	Grass.Confidence = 1.0f;
	Grass.Data.Init(255, Stored * Stored);
	FuseEye(Scan, TEXT("test_eye"), { Grass }, {});

	TArray<FColor> Mask;
	Mask.Init(FColor(0, 0, 0, 0), Cells * Cells);
	const int32 Center = Middle * Cells + Middle;
	Mask[Center + 2].G = 70;
	Mask[Center + 3].B = 128;
	RefineAerialGrassMask(Scan, Mask, Cells);
	TestTrue(TEXT("classified grass adds a grass patch"), Mask[Center].R > 0);
	TestEqual(TEXT("roads stay unchanged"), Mask[Center - 1].R, uint8(0));
	TestEqual(TEXT("water stays unchanged"), Mask[Center + 1].R, uint8(0));
	TestEqual(TEXT("sand stays unchanged"), Mask[Center + 2], FColor(0, 70, 0, 0));
	TestEqual(TEXT("paving stays unchanged"), Mask[Center + 3], FColor(0, 0, 128, 0));
	TestEqual(TEXT("the Seam keeps baseline coverage"), Mask[Middle * Cells].R, uint8(0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsScanEyeFuseTest, "OSDS.World.Scan.EyeFusion", OsdsCellContextTest::Flags)
bool FOsdsScanEyeFuseTest::RunTest(const FString& Parameters)
{
	// Eye off: the rules scan is complete. Eye on (synthetic channels in the eye's own 528 x 528
	// grid): a sure grass channel turns rule ground into lawn, never a road or a roof; a weak
	// bare-ground channel changes nothing; the grass tint fills TINT; every cell keeps a class.
	FOsdsTileData Data;
	double Side;
	if (!OsdsCellContextTest::LoadOceanDrive(*this, Data, Side)) return false;
	const TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, Side);
	FOsdsTileScan Rules;
	OsdsScan::BakeRules(Data, *Build, Rules);
	const int32 N = OsdsScan::Stored * OsdsScan::Stored;
	int32 Unknown = 0;
	for (const FColor& C : Rules.Clas) Unknown += C.R == 0;
	TestEqual(TEXT("eye off: every cell classed"), Unknown, 0);

	using OsdsScan::EClass;
	TArray<FOsdsScanChannel> Channels;
	FOsdsScanChannel& Grass = Channels.AddDefaulted_GetRef();
	Grass.Name = TEXT("surface_logits_grass_short"); Grass.Size = OsdsScan::Stored; Grass.Confidence = 1.0f; Grass.Data.Init(250, N);
	FOsdsScanChannel& Bare = Channels.AddDefaulted_GetRef();
	Bare.Name = TEXT("surface_logits_bare_soil"); Bare.Size = OsdsScan::Stored; Bare.Confidence = 1.0f; Bare.Data.Init(100, N); // under 0.5: ignored
	TArray<FOsdsClassTint> Tints;
	FOsdsClassTint& T = Tints.AddDefaulted_GetRef();
	T.Channel = TEXT("surface_logits_grass_short"); T.Mean = FColor(90, 110, 60); T.Share = 0.2f; T.Confidence = 0.9f;

	FOsdsTileScan Fused = Rules;
	const int32 Changed = OsdsScan::FuseEye(Fused, TEXT("test_eye"), Channels, Tints);
	int32 RoadOrRoofChanged = 0, ParkingToGrass = 0, Unknown2 = 0;
	for (int32 k = 0; k < N; ++k)
	{
		const uint8 Before = Rules.Clas[k].R, After = Fused.Clas[k].R;
		Unknown2 += After == 0;
		if ((Before == static_cast<uint8>(EClass::Asphalt) || Before == static_cast<uint8>(EClass::Roof) || Before == static_cast<uint8>(EClass::Kerb)) && After != Before) ++RoadOrRoofChanged;
		if (Before == static_cast<uint8>(EClass::Parking) && After == static_cast<uint8>(EClass::GrassShort)) ++ParkingToGrass;
	}
	AddInfo(FString::Printf(TEXT("eye on: %d cells changed, %d rule lots to lawn; grass tint %d %d %d"), Changed, ParkingToGrass,
		Fused.Tint[static_cast<int32>(EClass::GrassShort)].R, Fused.Tint[static_cast<int32>(EClass::GrassShort)].G, Fused.Tint[static_cast<int32>(EClass::GrassShort)].B));
	TestEqual(TEXT("map geometry wins: no road, kerb or roof changed"), RoadOrRoofChanged, 0);
	TestTrue(TEXT("a sure eye changes rule ground"), ParkingToGrass > 0);
	TestEqual(TEXT("eye on: every cell classed"), Unknown2, 0);
	TestTrue(TEXT("the grass tint is filled"), Fused.Tint[static_cast<int32>(EClass::GrassShort)].Confidence > 200);
	TestTrue(TEXT("META names the eye"), Fused.Meta.Contains(TEXT("test_eye")));
	// The weak bare channel alone changes nothing.
	FOsdsTileScan WeakOnly = Rules;
	TArray<FOsdsScanChannel> Weak = { Bare };
	TestEqual(TEXT("bare ground under 0.5 is ignored"), OsdsScan::FuseEye(WeakOnly, TEXT("test_eye"), Weak, TArray<FOsdsClassTint>()), 0);
	return true;
}
#endif

#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsTrees.h"

#if WITH_DEV_AUTOMATION_TESTS
// Half way through a change of level the share of leaves drawn was half of one crown and half of another: see-through
// trees along every road (2026-12-22). One level must be whole at every distance, and both must stay inside the band
// the rings draw in.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTreeWholeFadeTest, "OSDS.World.Trees.WholeFade", OsdsCellContextTest::Flags)
bool FOsdsTreeWholeFadeTest::RunTest(const FString& Parameters)
{
	const FVector2f Changes[] = { FVector2f(1650.f, 200.f), FVector2f(4600.f, 400.f) }; // the two changes at osds.Trees.Detail 0.5
	for (const FVector2f& Change : Changes)
	{
		const AOsdsTrees::FLevelFade Whole = AOsdsTrees::LevelFade(Change.X, Change.Y, true), Old = AOsdsTrees::LevelFade(Change.X, Change.Y, false);
		float Least = 1.f, OldLeast = 1.f;
		for (float D = Change.X - 2.f * Change.Y; D <= Change.X + 2.f * Change.Y; D += 1.f)
		{
			Least = FMath::Min(Least, FMath::Max(Whole.InShare(D), Whole.OutShare(D)));
			OldLeast = FMath::Min(OldLeast, FMath::Max(Old.InShare(D), Old.OutShare(D)));
		}
		TestTrue(FString::Printf(TEXT("at %.0f cm one level is whole: %.3f"), Change.X, Least), Least > 0.999f);
		TestTrue(FString::Printf(TEXT("switched off, as before: down to %.2f"), OldLeast), OldLeast < 0.51f);
		TestEqual(TEXT("nothing of the next level before the band"), Whole.InShare(Change.X - Change.Y), 0.f, 0.001f);
		TestEqual(TEXT("nothing of the old one after it"), Whole.OutShare(Change.X + Change.Y), 0.f, 0.001f);
	}
	return true;
}

// The engine multiplies draw distances by the view distance setting and the fades did not: near models were cut off before
// the far trees had come, 42 m from the car, with the far tree's shadow left on the grass (Telluride, 2026-12-22). One
// tree must stand whole at every distance, at every setting, wherever the kept eye is.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTreeStickyTest, "OSDS.World.Trees.Sticky", OsdsCellContextTest::Flags)
bool FOsdsTreeStickyTest::RunTest(const FString& Parameters)
{
	auto Least = [](const AOsdsTrees::FLevels& L)
	{
		const AOsdsTrees::FLevelDraw Near = AOsdsTrees::LevelDraw(1, 2, L), Far = AOsdsTrees::LevelDraw(2, 0, L);
		float Worst = 1.f;
		for (float Camera = 100.f; Camera <= 15000.f; Camera += 10.f)
		{
			for (const float Off : { -L.SlackCm, 0.f, L.SlackCm })
			{
				const float Eye = FMath::Max(Camera + Off, 0.f);
				Worst = FMath::Min(Worst, FMath::Max(Near.Share(Eye, Camera, L.ViewScale), Far.Share(Eye, Camera, L.ViewScale)));
			}
		}
		return Worst;
	};
	for (const float Scale : { 1.f, 0.85f, 0.8f, 0.6f, 0.4f }) // the four presets' (Ultra 0.85), and none
	{
		const float New = Least(AOsdsTrees::MakeLevels(0.5f, Scale, 6.f, 5.f, true, true));
		TestTrue(FString::Printf(TEXT("view distance %.2f: a whole tree everywhere: %.2f"), Scale, New), New > 0.999f);
		const AOsdsTrees::FLevels L = AOsdsTrees::MakeLevels(0.5f, Scale, 6.f, 5.f, true, true);
		for (const AOsdsTrees::FLevelDraw& End : { AOsdsTrees::LevelDraw(2, 0, L), AOsdsTrees::ShrubDraw(L) })
			TestTrue(FString::Printf(TEXT("view distance %.2f: faded out before the engine cuts it off"), Scale), End.FadeOut + End.BandOut <= End.EngineTo * Scale);
	}
	const float OldHigh = Least(AOsdsTrees::MakeLevels(0.5f, 0.8f, 6.f, 5.f, true, false)), OldMedium = Least(AOsdsTrees::MakeLevels(0.5f, 0.6f, 6.f, 5.f, true, false));
	TestTrue(FString::Printf(TEXT("switched off, as before: a tenth of a tree at High (%.2f)"), OldHigh), OldHigh < 0.2f);
	TestTrue(FString::Printf(TEXT("switched off, as before: no tree at Medium (%.2f)"), OldMedium), OldMedium < 0.01f);

	// The kept eye: driven straight it trails by the slack; a sway and a step to another view of the same car change nothing
	// for a tree the camera goes back from; a cut keeps it.
	const double Slack = 600.0;
	FVector Kept = FVector::ZeroVector;
	for (int32 i = 0; i < 100; ++i) Kept = AOsdsTrees::FollowEye(Kept, FVector(50.0, 0.0, 0.0), Slack);
	TestEqual(TEXT("driving, the kept eye trails"), Kept.X, -Slack, 0.01);
	const FVector Back = AOsdsTrees::FollowEye(Kept, FVector(-500.0, 0.0, 0.0), Slack);
	TestEqual(TEXT("5 m back: the kept eye has not moved in the world"), Back.X - 500.0, Kept.X, 0.01);
	const FVector Turned = AOsdsTrees::FollowEye(Kept, FVector(-3000.0, 0.0, 0.0), Slack);
	TestEqual(TEXT("30 m back: it follows, on the other side"), Turned.X, Slack, 0.01);
	TestEqual(TEXT("a cut or a new origin keeps it"), AOsdsTrees::FollowEye(Kept, FVector(43000.0, 0.0, 0.0), Slack).X, Kept.X, 0.01);
	TestEqual(TEXT("no slack: the camera itself"), AOsdsTrees::FollowEye(Kept, FVector(50.0, 0.0, 0.0), 0.0).Size(), 0.0, 0.01);

	// A tile planted again with the same trees keeps the ones that stand.
	TArray<FTransform> A = { FTransform(FRotator(0.0, 30.0, 0.0), FVector(100.0, 200.0, 5.0), FVector(8.0, 7.0, 14.0)) }, B = A;
	TestTrue(TEXT("the same trees"), AOsdsTrees::SameTrees(A, B));
	B[0].AddToTranslation(FVector(0.0, 0.0, 10.0));
	TestFalse(TEXT("one stands 10 cm higher"), AOsdsTrees::SameTrees(A, B));
	return true;
}

// A change of shape shows however well it is faded, and some near models never came at all (Tail of the Dragon, 2026-12-23).
// With one shape the same tree is whole from the bumper to the far end, at every setting.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTreeOneTest, "OSDS.World.Trees.One", OsdsCellContextTest::Flags)
bool FOsdsTreeOneTest::RunTest(const FString& Parameters)
{
	// Up to where our far shape stands whole, in metres from the camera.
	auto WholeM = [](const AOsdsTrees::FLevelDraw& D, float Scale, int32& OutChanges)
	{
		OutChanges = 0;
		int32 LastM = -1;
		float Was = -1.f;
		for (int32 M = 0; M <= 600; ++M)
		{
			const float Share = M * 100.f < D.EngineFrom * Scale ? 0.f : D.Share(M * 100.f, M * 100.f, Scale);
			if (Share > 0.999f) LastM = M;
			if (Was >= 0.f && (Share > 0.5f) != (Was > 0.5f)) ++OutChanges;
			Was = Share;
		}
		return LastM;
	};
	for (const float Scale : { 1.f, 0.85f, 0.8f, 0.6f, 0.4f })
	for (const bool bSticky : { true, false }) // one shape does not lean on the other switch
	{
		const AOsdsTrees::FLevels L = AOsdsTrees::MakeLevels(0.5f, Scale, 6.f, 5.f, true, bSticky, true);
		const AOsdsTrees::FLevelDraw D = AOsdsTrees::LevelDraw(2, 0, L);
		int32 Changes = 0;
		const int32 Whole = WholeM(D, Scale, Changes);
		TestTrue(FString::Printf(TEXT("view distance %.2f: whole at the bumper"), Scale), D.EngineFrom == 0 && D.Share(0.f, 0.f, Scale) > 0.999f);
		TestEqual(FString::Printf(TEXT("view distance %.2f: it changes once, at the far end"), Scale), Changes, 1);
		TestTrue(FString::Printf(TEXT("view distance %.2f: whole to %d m, near its cut"), Scale, Whole), Whole >= FMath::FloorToInt(600.f * Scale) - 17);
		TestTrue(FString::Printf(TEXT("view distance %.2f: faded out before the engine cuts it off"), Scale), D.FadeOut + D.BandOut <= D.EngineTo * Scale);
		TestEqual(TEXT("no kept eye: nothing to change back to"), L.SlackCm, 0.f);
		const float ShadowM = AOsdsTrees::NearShadowTo(L) * Scale / 100.f;
		TestTrue(FString::Printf(TEXT("view distance %.2f: near shadows to %.0f m"), Scale, ShadowM), ShadowM > 30.f && ShadowM < 70.f);
	}
	// Switched off, as before: the far shape is gone at the bumper and comes on the way out.
	int32 Changes = 0;
	const AOsdsTrees::FLevelDraw Old = AOsdsTrees::LevelDraw(2, 0, AOsdsTrees::MakeLevels(0.5f, 0.85f, 6.f, 5.f, true, true));
	WholeM(Old, 0.85f, Changes);
	TestEqual(TEXT("switched off: two changes"), Changes, 2);
	TestTrue(TEXT("switched off: not there at the bumper"), Old.EngineFrom > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCrownShapeTest, "OSDS.World.Trees.CrownShapes", OsdsCellContextTest::Flags)
bool FOsdsCrownShapeTest::RunTest(const FString& Parameters)
{
	// The helper's `canopy --segment` answer: rows as before, and one shape per segmented crown
	// (8 reaches from the top, east first anticlockwise, then the crown base); a city inventory's
	// extra row after them has none, and a shape with a bad reach is dropped.
	const FString Text = TEXT("{\"trees\":[[0.5,0.5,20,9],[0.25,0.75,14,6],[0.1,0.1,2,3],[0.6,0.6,12,5]],")
		TEXT("\"shapes\":[[6,6,3,3,6,6,3,3,8],[5,4,3,4,1,4,3,4,6],[1,1,1,1,1,1,1,1,1]]}");
	TSharedPtr<FJsonValue> Json;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
	if (!TestTrue(TEXT("answer parses"), FJsonSerializer::Deserialize(Reader, Json))) return false;
	const TArray<FOsdsTreeRow> Rows = AOsdsTrees::ParseCanopy(Json);
	if (!TestEqual(TEXT("rows (the 2 m shrub left out)"), Rows.Num(), 3)) return false;
	TestTrue(TEXT("first crown has its shape"), Rows[0].bShape);
	TestEqual(TEXT("crown base"), Rows[0].CrownBaseM, 8.f);
	TestTrue(TEXT("second crown has its shape"), Rows[1].bShape);
	TestFalse(TEXT("the inventory's extra row is round"), Rows[2].bShape);

	auto Near = [this](const TCHAR* What, double A, double B, double Tol) { TestTrue(FString::Printf(TEXT("%s: %.3f vs %.3f"), What, A, B), FMath::Abs(A - B) <= Tol); };
	// Wide east-west (reach 6 m), narrow north-south (3 m): long 12 m along x, short 6 m.
	FOsdsTreeRow Ew = Rows[0];
	for (int32 k = 0; k < 8; ++k) Ew.RadiiM[k] = (k % 4 == 0) ? 6.f : (k % 4 == 2) ? 3.f : 6.f * 3.f / FMath::Sqrt(0.5f * (36.f + 9.f));
	FOsdsCrownFit F = AOsdsTrees::FitCrown(Ew);
	Near(TEXT("long width"), F.LongM, 12.0, 0.05);
	Near(TEXT("short width"), F.ShortM, 6.0, 0.05);
	Near(TEXT("long axis east-west"), FMath::Abs(FMath::Fmod(F.YawDeg + 360.0, 180.0)), 0.0, 0.5);
	Near(TEXT("no offset"), F.OffsetM.Size(), 0.0, 1e-6);
	// The same crown turned to run north-east: its long axis 45 degrees anticlockwise from east,
	// which in tile axes (y south) is a yaw of -45 (135 the same axis).
	FOsdsTreeRow Ne = Ew;
	for (int32 k = 0; k < 8; ++k) Ne.RadiiM[(k + 1) % 8] = Ew.RadiiM[k];
	F = AOsdsTrees::FitCrown(Ne);
	Near(TEXT("turned: long width"), F.LongM, 12.0, 0.05);
	Near(TEXT("turned: long axis north-east"), FMath::Fmod(F.YawDeg + 360.0, 180.0), 135.0, 0.5);
	// A round 5 m crown whose middle is 1 m east of its top (a one-sided crown): its reach from
	// the top at angle t is cos t + sqrt(25 - sin^2 t). The fit finds the middle and the width.
	FOsdsTreeRow Lop;
	Lop.bShape = true;
	Lop.CrownM = 10.0;
	for (int32 k = 0; k < 8; ++k)
	{
		const double T = k * UE_DOUBLE_PI / 4.0;
		Lop.RadiiM[k] = static_cast<float>(FMath::Cos(T) + FMath::Sqrt(25.0 - FMath::Square(FMath::Sin(T))));
	}
	F = AOsdsTrees::FitCrown(Lop);
	Near(TEXT("offset east"), F.OffsetM.X, 1.0, 0.01);
	Near(TEXT("offset north-south"), F.OffsetM.Y, 0.0, 0.01);
	Near(TEXT("one-sided crown: width"), F.LongM, 10.0, 0.4);
	// A round crown is its width each way; a row without a shape is its CrownM.
	FOsdsTreeRow Round;
	Round.bShape = true;
	for (int32 k = 0; k < 8; ++k) Round.RadiiM[k] = 4.f;
	F = AOsdsTrees::FitCrown(Round);
	Near(TEXT("round: long"), F.LongM, 8.0, 1e-6);
	Near(TEXT("round: short"), F.ShortM, 8.0, 1e-6);
	F = AOsdsTrees::FitCrown(Rows[2]);
	Near(TEXT("no shape: its width"), F.LongM, 5.0, 1e-9);
	return true;
}
#endif

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTintMatchTest, "OSDS.World.Scan.TintColourMatch", OsdsCellContextTest::Flags)
bool FOsdsTintMatchTest::RunTest(const FString& Parameters)
{
	using namespace OsdsScan;
	// A tile (column 1, row 2 of its zoom-14 photograph) whose west half is lawn and east half sand,
	// under a photograph whose grass is a yellower green and whose sand is redder than the classes'.
	const FIntPoint Tile(4 * 1000 + 1, 4 * 700 + 2);
	const int32 M = 256;
	TArray<FColor> Mask;
	Mask.SetNumZeroed(M * M);
	for (int32 y = 0; y < M; ++y) for (int32 x = 0; x < M; ++x) Mask[y * M + x] = x < M / 2 ? FColor(255, 0, 0, 0) : FColor(0, 255, 0, 0);
	FOsdsAerialImage Aerial;
	Aerial.Width = Aerial.Height = 512;
	Aerial.Pixels.Init(FColor(255, 255, 255, 255), 512 * 512); // glare elsewhere: never sampled
	const FColor Lawn = FLinearColor(0.09f, 0.11f, 0.03f).ToFColor(true), Beach = FLinearColor(0.42f, 0.30f, 0.20f).ToFColor(true);
	for (int32 y = 256; y < 384; ++y) for (int32 x = 128; x < 256; ++x) Aerial.Pixels[y * 512 + x] = x < 192 ? Lawn : Beach;
	FTint T[64];
	TestEqual(TEXT("grass and sand tinted"), MatchTints(Mask, M, Tile, Aerial, T), 2);
	auto Mul = [&T](EClass C) { const FTint& X = T[static_cast<int32>(C)]; return FLinearColor(X.R / 128.f, X.G / 128.f, X.B / 128.f); };
	auto Lum = [](const FLinearColor& X) { return 0.2126f * X.R + 0.7152f * X.G + 0.0722f * X.B; };
	const FLinearColor G = Mul(EClass::GrassShort), S = Mul(EClass::Sand);
	TestTrue(FString::Printf(TEXT("grass yellower (r %.2f > 1, b %.2f <= 1)"), G.R, G.B), G.R > 1.1f && G.B <= 1.0f);
	TestTrue(FString::Printf(TEXT("sand redder (r %.2f > b %.2f)"), S.R, S.B), S.R > S.B);
	for (const EClass C : { EClass::GrassShort, EClass::Sand })
	{
		const FLinearColor Ref = GroundClassColour(C), Tinted = Ref * Mul(C);
		TestTrue(FString::Printf(TEXT("%s keeps its luminance (%.4f vs %.4f)"), ClassName(static_cast<uint8>(C)), Lum(Tinted), Lum(Ref)), FMath::Abs(Lum(Tinted) / Lum(Ref) - 1.f) < 0.05f);
		const FTint& X = T[static_cast<int32>(C)];
		TestTrue(TEXT("held to x0.8-x1.25"), FMath::Min3(X.R, X.G, X.B) >= 102 && FMath::Max3(X.R, X.G, X.B) <= 160);
		TestTrue(TEXT("below an eye's confidence"), X.Confidence > 0 && X.Confidence <= 120);
	}
	const FTint& Soil = T[static_cast<int32>(EClass::BareSoil)];
	TestTrue(TEXT("no bare soil seen: x1.0"), Soil.R == 128 && Soil.G == 128 && Soil.B == 128 && Soil.Confidence == 0);
	// A grey photograph over the lawn says nothing about grass (it is not green there): x1.0.
	for (int32 y = 256; y < 384; ++y) for (int32 x = 128; x < 192; ++x) Aerial.Pixels[y * 512 + x] = FColor(90, 90, 90, 255);
	MatchTints(Mask, M, Tile, Aerial, T);
	TestEqual(TEXT("grey lawn photo: no grass tint"), T[static_cast<int32>(EClass::GrassShort)].Confidence, (uint8)0);
	// No photograph: nothing tinted.
	FOsdsAerialImage None;
	TestEqual(TEXT("no photograph"), MatchTints(Mask, M, Tile, None, T), 0);
	return true;
}
#endif

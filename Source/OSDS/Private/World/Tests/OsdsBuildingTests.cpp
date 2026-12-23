// Copyright OSDS contributors. All Rights Reserved.

#include "HAL/IConsoleManager.h"
#include "Misc/ScopeExit.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "MeshCardBuild.h"
#include "StaticMeshResources.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "HAL/IConsoleManager.h"
#include "World/OsdsFacade.h"
#include "World/OsdsWallMix.h"
#include "World/OsdsGeo.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"
#include "World/OsdsWorldSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsBuildingTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLumenCardsTest, "OSDS.World.Buildings.LumenCards", OsdsBuildingTest::Flags)
bool FOsdsLumenCardsTest::RunTest(const FString& Parameters)
{
	// A runtime tile mesh with no mesh cards is black to hardware Lumen (#164).
	FOsdsMeshData Ground;
	const FVector Up = FVector::UpVector;
	const int32 A = Ground.Add(FVector(0, 0, 0), Up, FLinearColor::White);
	const int32 B = Ground.Add(FVector(50000, 0, 0), Up, FLinearColor::White);
	const int32 C = Ground.Add(FVector(50000, 50000, 2000), Up, FLinearColor::White);
	Ground.Tri(A, B, C, Up);
	const TUniquePtr<FStaticMeshRenderData> Data = OsdsTileBuilder::MakeRenderData({ &Ground });
	const FCardRepresentationData* Cards = Data->LODResources[0].CardRepresentationData;
	if (!TestNotNull(TEXT("the tile mesh has Lumen cards"), Cards)) return false;
	const TArray<FLumenCardBuildData>& List = Cards->MeshCardsBuildData.CardBuildData;
	TestTrue(TEXT("no more than Lumen's 32 cards"), List.Num() > 6 && List.Num() <= 32);
	// Every direction but the underside, each reaching across the whole tile between them.
	FBox Covered[6];
	for (FBox& Box : Covered) Box.Init();
	for (const FLumenCardBuildData& Card : List) Covered[Card.AxisAlignedDirectionIndex] += FBox(Card.OBB.GetBox());
	const FBox Tile = Data->Bounds.GetBox();
	int32 Directions = 0;
	for (const FBox& Box : Covered)
	{
		if (!Box.IsValid) continue;
		++Directions;
		TestTrue(TEXT("a direction's cards cover the tile"), Box.ExpandBy(1.0).IsInside(Tile));
	}
	TestEqual(TEXT("directions with cards"), Directions, 5);
	// No gap between slices: all along the tile, each side direction has a card.
	for (const FLumenCardBuildData& Side : List)
	{
		if (Side.AxisAlignedDirectionIndex >= 4) continue;
		const int32 Axis = Side.AxisAlignedDirectionIndex / 2;
		for (double At = Tile.Min[Axis] + 1.0; At < Tile.Max[Axis]; At += 500.0)
		{
			const bool bSeen = List.ContainsByPredicate([&](const FLumenCardBuildData& Card)
			{
				const FBox Reach(Card.OBB.GetBox());
				return Card.AxisAlignedDirectionIndex == Side.AxisAlignedDirectionIndex && At >= Reach.Min[Axis] && At <= Reach.Max[Axis];
			});
			if (!bSeen) { AddError(FString::Printf(TEXT("no card at %.0f for direction %d"), At, Side.AxisAlignedDirectionIndex)); return false; }
		}
	}
	// The default for cars and small meshes: one card each way.
	Data->LODResources[0].CardRepresentationData = nullptr;
	delete Cards;
	OsdsTileBuilder::AddLumenCards(*Data);
	TestEqual(TEXT("six cards from bounds"), Data->LODResources[0].CardRepresentationData->MeshCardsBuildData.CardBuildData.Num(), 6);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSignTextTest, "OSDS.World.Buildings.SignText", OsdsBuildingTest::Flags)
bool FOsdsSignTextTest::RunTest(const FString& Parameters)
{
	using namespace OsdsTileDetail;
	// The names as the map has them on Ocean Drive, and the words on the real signs.
	TestEqual(TEXT("Cardozo"), SignText(TEXT("Cardozo Hotel South Beach"), true), FString(TEXT("CARDOZO")));
	TestEqual(TEXT("Leslie"), SignText(TEXT("Leslie Hotel"), true), FString(TEXT("LESLIE")));
	TestEqual(TEXT("The Carlyle"), SignText(TEXT("The Carlyle"), true), FString(TEXT("THE CARLYLE")));
	TestEqual(TEXT("Hotel Victor"), SignText(TEXT("Hotel Victor"), true), FString(TEXT("VICTOR")));
	TestEqual(TEXT("a branch tail"), SignText(TEXT("Mercato Di Mare - Ocean Drive"), false), FString(TEXT("Mercato Di Mare")));
	TestEqual(TEXT("a bar keeps its case"), SignText(TEXT("Finnegan's Way"), false), FString(TEXT("Finnegan's Way")));
	TestTrue(TEXT("long names are cut at a word"), SignText(TEXT("Courtyard Apartments Part of the Oasis Casita Collection"), true).Len() <= 22);

	TestTrue(TEXT("hotels get neon and rank first"), SignStyleFor(TEXT("lodging")).bNeon && SignStyleFor(TEXT("lodging")).Rank == 3);
	TestTrue(TEXT("restaurants get painted letters"), !SignStyleFor(TEXT("restaurant")).bNeon && SignStyleFor(TEXT("restaurant")).Rank == 1);
	TestTrue(TEXT("bus stops get none"), SignStyleFor(TEXT("bus")).Rank == 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoofFormTest, "OSDS.World.Buildings.RoofForm", OsdsBuildingTest::Flags)
bool FOsdsRoofFormTest::RunTest(const FString& Parameters)
{
	using OsdsTileDetail::BuildingRoofFormFromFact;
	using OsdsTileDetail::EBuildingRoofForm;
	TestTrue(TEXT("mapped flat roofs stay flat"), BuildingRoofFormFromFact(FName(TEXT("roof:flat"))) == EBuildingRoofForm::Flat);
	TestTrue(TEXT("mapped gables keep gable ends"), BuildingRoofFormFromFact(FName(TEXT("roof:gabled"))) == EBuildingRoofForm::Gabled);
	TestTrue(TEXT("mapped hip roofs keep their hip"), BuildingRoofFormFromFact(FName(TEXT("roof:hipped"))) == EBuildingRoofForm::Hipped);
	TestTrue(TEXT("unsupported facts retain the procedural fallback"), BuildingRoofFormFromFact(FName(TEXT("roof:mansard"))) == EBuildingRoofForm::Unspecified);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWallMaterialTest, "OSDS.World.Buildings.WallMaterial", OsdsBuildingTest::Flags)
bool FOsdsWallMaterialTest::RunTest(const FString& Parameters)
{
	using namespace OsdsTileDetail;
	namespace M = OsdsWallMaterial;
	// The 4.2 regional rules, what osds.World.WallMix 0 gives; the surveys' mix has its own test below.
	TGuardValue<bool> OldRules(OsdsWallMix::bEnabled, false);
	// Data wins: a mapped material is drawn as it is, whatever the region says.
	{
		FWallMaterialInput In;
		In.LatDeg = 33.45; In.LonDeg = -112.07; In.HeightM = 6.0; In.AreaM2 = 180.0; In.bHouse = true; // Phoenix
		In.MaterialFact = TEXT("material:brick");
		bool bData = false;
		TestEqual(TEXT("mapped brick in Phoenix"), WallMaterialFor(In, &bData), M::Brick);
		TestTrue(TEXT("... from data"), bData);
		In.MaterialFact = TEXT("material:vinyl_siding");
		TestEqual(TEXT("mapped vinyl siding"), WallMaterialFor(In), M::Siding);
		In.MaterialFact = TEXT("material:limestone");
		TestEqual(TEXT("mapped limestone"), WallMaterialFor(In), M::Stone);
	}
	// The Art Deco hotels, resort towers and curtain walls keep their own look.
	{
		FWallMaterialInput In;
		In.LatDeg = 25.78; In.LonDeg = -80.13; In.bDeco = true; In.MaterialFact = TEXT("material:brick");
		TestEqual(TEXT("deco stays render"), WallMaterialFor(In), M::Render);
	}
	// The rules, over 2,000 houses each: the US Census Survey of Construction's regional picture.
	auto Share = [](double Lat, double Lon, const TCHAR* Use, bool bHouse, double AreaM2, double HeightM, int32 Material)
	{
		int32 N = 0;
		for (uint32 i = 0; i < 2000; ++i)
		{
			FWallMaterialInput In;
			In.LatDeg = Lat; In.LonDeg = Lon; In.Use = Use; In.bHouse = bHouse; In.AreaM2 = AreaM2; In.HeightM = HeightM;
			In.Hash = HashCombine(i * 2654435761u, 0x9E3779B9u);
			N += WallMaterialFor(In) == Material ? 1 : 0;
		}
		return N / 2000.0;
	};
	TestTrue(TEXT("Columbus OH houses mostly siding"), Share(39.96, -83.0, TEXT("house"), true, 160.0, 7.0, M::Siding) > 0.45);
	TestTrue(TEXT("Atlanta houses mostly brick"), Share(33.75, -84.39, TEXT("house"), true, 160.0, 7.0, M::Brick) > 0.4);
	TestTrue(TEXT("Phoenix houses mostly stucco"), Share(33.45, -112.07, TEXT("house"), true, 160.0, 7.0, M::Render) > 0.7);
	TestTrue(TEXT("Portland OR houses mostly siding"), Share(45.52, -122.68, TEXT("house"), true, 160.0, 7.0, M::Siding) > 0.65);
	TestTrue(TEXT("warehouses metal or block"), Share(39.96, -83.0, TEXT("warehouse"), false, 4000.0, 9.0, M::Metal) + Share(39.96, -83.0, TEXT("warehouse"), false, 4000.0, 9.0, M::Block) > 0.8);
	TestTrue(TEXT("no siding on a big box"), Share(33.75, -84.39, TEXT("retail"), false, 6000.0, 8.0, M::Siding) < 0.01);
	// The inventory's construction class shifts the odds: a wood frame in Atlanta mostly siding, a masonry
	// house in Columbus mostly brick, a wood frame in Phoenix still stucco.
	auto Built = [](double Lat, double Lon, const TCHAR* Construction, int32 Material)
	{
		int32 N = 0;
		for (uint32 i = 0; i < 2000; ++i)
		{
			FWallMaterialInput In;
			In.LatDeg = Lat; In.LonDeg = Lon; In.Use = TEXT("single_family"); In.bHouse = true; In.AreaM2 = 160.0; In.HeightM = 7.0; In.Construction = Construction;
			In.Hash = HashCombine(i * 2654435761u, 0x9E3779B9u);
			N += WallMaterialFor(In) == Material ? 1 : 0;
		}
		return N / 2000.0;
	};
	TestTrue(TEXT("wood frame in Atlanta mostly siding"), Built(33.75, -84.39, TEXT("wood"), M::Siding) > 0.5);
	TestTrue(TEXT("masonry in Columbus mostly brick"), Built(39.96, -83.0, TEXT("masonry"), M::Brick) > 0.7);
	TestTrue(TEXT("wood frame in Phoenix stucco"), Built(33.45, -112.07, TEXT("wood"), M::Render) > 0.7);
	TestTrue(TEXT("manufactured home siding"), Built(39.96, -83.0, TEXT("manufactured"), M::Siding) > 0.9);
	// The same building always gets the same material.
	{
		FWallMaterialInput In;
		In.LatDeg = 42.33; In.LonDeg = -83.05; In.Use = TEXT("commercial"); In.HeightM = 9.0; In.AreaM2 = 600.0; In.Hash = 12345u;
		const int32 A = WallMaterialFor(In), B = WallMaterialFor(In);
		TestEqual(TEXT("deterministic"), A, B);
	}
	// A window role stays under half (the shaders round the kind) and decodes to its share and pairs.
	for (int32 q = 0; q <= 9; ++q)
	for (int32 p = 0; p <= 1; ++p)
	{
		const float F = OsdsWindowRole::Encode(q / 9.0, p == 1);
		TestTrue(TEXT("role under half a kind"), F > 0.005f && F < 0.5f);
		const int32 Code = FMath::FloorToInt(F * 48.f);
		TestEqual(TEXT("role share"), Code % 10, q);
		TestEqual(TEXT("role pairs"), Code >= 10, p == 1);
		TestEqual(TEXT("kind survives"), FMath::RoundToFloat(OsdsSurfaceKind::WallFront + F), OsdsSurfaceKind::WallFront);
	}
	// The packed seed keeps its material and its seed bin.
	for (int32 m = 0; m <= M::Metal; ++m)
	{
		const float P = M::Pack(m, 0.73f);
		TestEqual(TEXT("material from the integer part"), FMath::FloorToInt(P), m);
		TestTrue(TEXT("seed mid-bin"), FMath::Abs(FMath::Frac(P) * 4096.f - (FMath::FloorToFloat(0.73f * 4096.f) + 0.5f)) < 0.01f);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWallMixTest, "OSDS.World.Buildings.WallMix", OsdsBuildingTest::Flags)
bool FOsdsWallMixTest::RunTest(const FString& Parameters)
{
	using namespace OsdsWallMix;
	namespace M = OsdsWallMaterial;
	// The state under a place, and the two halves of California.
	const struct { const TCHAR* Area; double Lat, Lon; } Places[] = {
		{ TEXT("C1"), 37.802, -122.419 }, { TEXT("C1"), 36.27, -121.81 }, { TEXT("C2"), 38.58, -121.49 }, { TEXT("C2"), 34.05, -118.24 }, { TEXT("C2"), 32.72, -117.16 },
		{ TEXT("NY"), 40.73, -73.99 }, { TEXT("DC"), 38.9, -77.03 }, { TEXT("GA"), 33.75, -84.39 }, { TEXT("AZ"), 33.45, -112.07 }, { TEXT("AZ"), 36.98, -110.1 }, { TEXT("UT"), 40.76, -111.89 }, { TEXT("OH"), 39.96, -83.0 },
		{ TEXT("NE"), 40.81, -96.68 }, { TEXT("ME"), 45.25, -69.2 }, { TEXT("FL"), 25.78, -80.13 }, { TEXT("WA"), 47.61, -122.33 }, { TEXT("HI"), 21.31, -157.86 }, { TEXT("AK"), 61.2, -149.9 } };
	for (const auto& P : Places) TestEqual(*FString::Printf(TEXT("the state at %.2f, %.2f"), P.Lat, P.Lon), AreaAt(P.Lat, P.Lon), FString(P.Area));
	auto House = [](int32 Year, double HeightM = 7.0) { FBuilding B; B.Use = EUse::House; B.YearBuilt = Year; B.HeightM = HeightM; return B; };
	const FPlace Sf{ 37.802, -122.419 }, Sacramento{ 38.58, -121.49 }, Columbus{ 39.96, -83.0 }, Phoenix{ 33.45, -112.07 }, Atlanta{ 33.75, -84.39 }, Portland{ 45.52, -122.68 };
	// Every place, use and age gives whole, finite shares.
	for (const auto& P : Places)
	for (int32 U = 0; U <= static_cast<int32>(EUse::Other); ++U)
	for (const int32 Year : { 0, 1905, 1965, 2005 })
	for (const double HeightM : { 4.0, 12.0, 60.0 })
	for (const TCHAR* Construction : { TEXT(""), TEXT("wood"), TEXT("masonry"), TEXT("steel"), TEXT("concrete") })
	{
		FBuilding B; B.Use = static_cast<EUse>(U); B.YearBuilt = Year; B.HeightM = HeightM; B.Construction = Construction;
		const FShares S = SharesFor({ P.Lat, P.Lon }, B);
		float Sum = 0.f; bool bOk = true;
		for (const float V : S.P) { Sum += V; bOk &= V >= 0.f && FMath::IsFinite(V); }
		if (!bOk || !FMath::IsNearlyEqual(Sum, 1.f, 1e-3f) || S.WoodOfSiding < 0.f || S.WoodOfSiding > 1.f) AddError(FString::Printf(TEXT("bad shares at %s, use %d, %d, %.0f m, %s"), P.Area, U, Year, HeightM, Construction));
	}
	// What the survey counted: wood leads in San Francisco's old houses, stucco in the Sunset's and the valley's.
	const FShares SfOld = SharesFor(Sf, House(1905)), SfMid = SharesFor(Sf, House(1955)), Valley = SharesFor(Sacramento, House(2005));
	TestTrue(TEXT("old San Francisco mostly wood"), SfOld.P[M::Siding] > 0.45f && SfOld.WoodOfSiding > 0.8f);
	TestTrue(TEXT("... with stucco second"), SfOld.P[M::Render] > 0.25f);
	TestTrue(TEXT("mid-century San Francisco mostly stucco"), SfMid.P[M::Render] > SfMid.P[M::Siding]);
	TestTrue(TEXT("the new valley stucco"), Valley.P[M::Render] > 0.7f);
	TestTrue(TEXT("Columbus siding, mostly not wood"), SharesFor(Columbus, House(2000)).P[M::Siding] > 0.6f && SharesFor(Columbus, House(2000)).WoodOfSiding < 0.3f);
	TestTrue(TEXT("Columbus mid-century has brick"), SharesFor(Columbus, House(1960)).P[M::Brick] > 0.28f);
	TestTrue(TEXT("Atlanta mid-century brick"), SharesFor(Atlanta, House(1965)).P[M::Brick] > 0.45f);
	TestTrue(TEXT("Phoenix stucco"), SharesFor(Phoenix, House(2000)).P[M::Render] > 0.7f);
	TestTrue(TEXT("Portland siding"), SharesFor(Portland, House(0)).P[M::Siding] > 0.8f);
	FBuilding Shed; Shed.Use = EUse::Warehouse; Shed.YearBuilt = 2000; Shed.HeightM = 9.0;
	TestTrue(TEXT("new warehouses mostly metal"), SharesFor(Columbus, Shed).P[M::Metal] > 0.45f);
	FBuilding Tower; Tower.Use = EUse::Office; Tower.YearBuilt = 1930; Tower.HeightM = 60.0;
	TestTrue(TEXT("old towers in masonry, no siding"), SharesFor({ 40.75, -73.99 }, Tower).P[M::Brick] > 0.4f && SharesFor({ 40.75, -73.99 }, Tower).P[M::Siding] < 0.01f);
	FBuilding Tiled = House(1930); Tiled.bTileRoofSeen = true;
	TestTrue(TEXT("a tile roof makes stucco likelier"), SharesFor(Sf, Tiled).P[M::Render] > SharesFor(Sf, House(1930)).P[M::Render] + 0.15f);

	// Neighbours differ: a row of forty old houses, each told the two before it; and the paints are many.
	for (const FPlace& P : { Sf, Sacramento, Columbus, Phoenix })
	{
		TArray<FLinearColor> Row;
		int32 Alike = 0;
		TSet<int32> Tones;
		for (int32 k = 0; k < 40; ++k)
		{
			const int32 Near = FMath::Min(k, 2);
			const FLinearColor C = ColourFor(P, House(1925), M::Render, false, HashCombine(k * 7919u, 5u), nullptr, TConstArrayView<FLinearColor>(Row.GetData() + k - Near, Near));
			if (k > 0 && PaintDistance(C, Row.Last()) < 0.08f) ++Alike;
			const FColor S = C.ToFColorSRGB();
			Tones.Add((S.R / 24) * 256 + (S.G / 24) * 16 + S.B / 24);
			TestTrue(TEXT("a paint's albedo"), C.GetLuminance() > 0.02f && C.GetLuminance() < 1.0f);
			Row.Add(C);
		}
		TestTrue(*FString::Printf(TEXT("few neighbours alike (%d of 39)"), Alike), Alike <= 4);
		TestTrue(*FString::Printf(TEXT("many tones (%d)"), Tones.Num()), Tones.Num() >= 8);
	}
	TestTrue(TEXT("the climate's sand palette gives way"), IsClimateGuess(TEXT("palette:california_stucco")));
	TestFalse(TEXT("a style's palette stays"), IsClimateGuess(TEXT("palette:adobe_earth")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMappedWallTest, "OSDS.World.Buildings.MappedWallWins", OsdsBuildingTest::Flags)
bool FOsdsMappedWallTest::RunTest(const FString& Parameters)
{
	// A fact beats a guess: a building with a blue mapped wall keeps it where the region has a palette of its own
	// (San Francisco, Phoenix), on Ocean Drive among the deco hotels, and as a tower; with the wall mix on and off.
	const struct { const TCHAR* What; double Lat, Lon, HeightM; const TCHAR* Use; } Cases[] = {
		{ TEXT("San Francisco house"), 37.76, -122.49, 7.0, TEXT("house") }, { TEXT("Phoenix house"), 33.45, -112.07, 5.5, TEXT("house") },
		{ TEXT("Ocean Drive hotel"), 25.78, -80.131, 12.0, TEXT("hotel") }, { TEXT("Miami Beach tower"), 25.80, -80.126, 70.0, TEXT("apartments") } };
	for (const bool bMix : { true, false })
	for (const auto& Case : Cases)
	{
		TGuardValue<bool> Mix(OsdsWallMix::bEnabled, bMix);
		auto BlueWalls = [&Case](const TCHAR* Mapped)
		{
			constexpr double SideM = 500.0;
			FOsdsTileData Data;
			// The tile itself lies in the open Atlantic, so no shipped place record (a photograph's colour wins, rightly) stands on it.
			const FVector2d T = OsdsGeo::LonLatToTile(-70.0, 30.0);
			Data.Id = FIntPoint(FMath::FloorToInt(T.X), FMath::FloorToInt(T.Y));
			FOsdsBuildingRow& Row = Data.Buildings.AddDefaulted_GetRef();
			Row.Ring = { FVector2d(0.5, 0.5), FVector2d(0.53, 0.5), FVector2d(0.53, 0.525), FVector2d(0.5, 0.525) };
			Row.Centre = FVector2d(0.515, 0.5125);
			Row.HeightM = Case.HeightM; Row.Use = Case.Use; Row.WallColour = Mapped;
			FOsdsTileBuild Build;
			Build.TileSizeM = SideM;
			const OsdsTileDetail::FContext Context = { Data, Build, SideM, Case.Lat, Case.Lon,
				[](const FVector2d&) { return true; }, [](const FVector2d&) { return false; }, [](const FVector2d&) { return false; } };
			OsdsTileDetail::BuildBuildings(Context);
			const FOsdsMeshData& Mesh = Build.Layer(EOsdsTileLayer::Building);
			int32 Walls = 0, Blue = 0;
			for (int32 i = 0; i < Mesh.Positions.Num(); ++i)
			{
				const float Kind = FMath::RoundToFloat(Mesh.UV1[i].X);
				if (Kind != OsdsSurfaceKind::Wall && Kind != OsdsSurfaceKind::WallFront) continue;
				++Walls;
				Blue += Mesh.Colors[i].B > 1.8f * Mesh.Colors[i].R && Mesh.Colors[i].B > 1.2f * Mesh.Colors[i].G;
			}
			return Walls > 0 ? static_cast<double>(Blue) / Walls : -1.0;
		};
		const double Share = BlueWalls(TEXT("#3060c0")), Without = BlueWalls(TEXT(""));
		TestTrue(*FString::Printf(TEXT("%s, mix %d: the mapped blue stays (%.2f of the walls)"), Case.What, bMix ? 1 : 0, Share), Share > 0.9);
		TestTrue(*FString::Printf(TEXT("%s, mix %d: not blue by itself (%.2f)"), Case.What, bMix ? 1 : 0, Without), Without >= 0.0 && Without < 0.1);
	}
	return true;
}

// The Owner's picture, 2026-12-21 (#271): a house with a porch stood against a downtown shop, and towers were blue brick.
// Three real downtown tiles, one where the place graph knows a dense core and two where only the map can tell.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTownBuildingsTest, "OSDS.World.Buildings.TownBuildings", OsdsBuildingTest::Flags)
bool FOsdsTownBuildingsTest::RunTest(const FString& Parameters)
{
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.TownBuildings"));
	if (!TestNotNull(TEXT("the switch"), Switch)) return false;
	const int32 Was = Switch->GetInt();
	ON_SCOPE_EXIT { Switch->Set(Was, ECVF_SetByCode); };
	struct FSeen { TArray<int32> Homes; int32 Brick = 0; int32 OddBrick = 0; };
	auto Look = [](const FOsdsTileData& Data)
	{
		double Lon, Lat;
		OsdsGeo::TileToLonLat(FVector2d(Data.Id.X + 0.5, Data.Id.Y + 0.5), Lon, Lat);
		FOsdsTileBuild Build;
		Build.TileSizeM = OsdsGeo::TileSizeMetres(Lat);
		const OsdsTileDetail::FContext Context = { Data, Build, Build.TileSizeM, Lat, Lon,
			[](const FVector2d&) { return false; }, [](const FVector2d&) { return false; }, [](const FVector2d&) { return false; } };
		OsdsTileDetail::BuildBuildings(Context);
		FSeen Out;
		Out.Homes = Build.HomeBuildings;
		const FOsdsMeshData& Mesh = Build.Layer(EOsdsTileLayer::Building);
		for (int32 i = 0; i < Mesh.Positions.Num(); ++i)
		{
			const float Kind = FMath::RoundToFloat(Mesh.UV1[i].X);
			if (Kind != OsdsSurfaceKind::Wall && Kind != OsdsSurfaceKind::WallFront) continue;
			if (FMath::FloorToInt(Mesh.UV1[i].Y) % 8 != OsdsWallMaterial::Brick) continue;
			++Out.Brick;
			Out.OddBrick += !OsdsWallMix::IsBrickColour(Mesh.Colors[i]);
		}
		return Out;
	};
	int32 OddBefore = 0;
	for (const TCHAR* City : { TEXT("chicago"), TEXT("seattle"), TEXT("san-francisco") })
	{
		FOsdsTileData Data;
		FString Error;
		if (!OsdsTileData::LoadFile(FPaths::ProjectDir() / FString::Printf(TEXT("lab/fixtures/downtown-%s.json"), City), Data, Error)) { AddError(Error); return false; }
		Switch->Set(0, ECVF_SetByCode);
		const FSeen Before = Look(Data);
		Switch->Set(1, ECVF_SetByCode);
		const FSeen After = Look(Data);
		AddInfo(FString::Printf(TEXT("%s: %d toy houses before, %d after; odd brick corners %d of %d before, %d of %d after"), City,
			Before.Homes.Num(), After.Homes.Num(), Before.OddBrick, Before.Brick, After.OddBrick, After.Brick));
		if (!TestTrue(*FString::Printf(TEXT("%s: the old rule stood houses there"), City), Before.Homes.Num() > 0)) continue;
		TestEqual(*FString::Printf(TEXT("%s: no untyped building is a house"), City), After.Homes.Num(), 0);
		TestTrue(*FString::Printf(TEXT("%s: there is brick"), City), After.Brick > 0);
		TestEqual(*FString::Printf(TEXT("%s: brick only in brick's colours"), City), After.OddBrick, 0);
		OddBefore += Before.OddBrick;
		// The same building mapped as a house stays one, and one Microsoft's outlines added with no use does not become one.
		const int32 Row = Before.Homes[0];
		FOsdsTileData Mapped = Data;
		Mapped.Buildings[Row].Use = TEXT("house");
		TestTrue(*FString::Printf(TEXT("%s: a mapped house stays a house"), City), Look(Mapped).Homes.Contains(Row));
		FOsdsTileData Added = Data;
		Added.Buildings[Row].bAddedOutline = true;
		TestFalse(*FString::Printf(TEXT("%s: an added outline is no house"), City), Look(Added).Homes.Contains(Row));
	}
	TestTrue(TEXT("the old rule drew odd brick"), OddBefore > 0);

	// Away from town nothing changes: a street of small untyped buildings, one cafe among them, is all houses still.
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(15727, 24400); // central Iowa
		for (int32 k = 0; k < 12; ++k)
		{
			FOsdsBuildingRow& Row = Data.Buildings.AddDefaulted_GetRef();
			const double X0 = 60.0 + 30.0 * k;
			Row.Ring = { FVector2d(X0, 210.0) / 460.0, FVector2d(X0 + 12.0, 210.0) / 460.0, FVector2d(X0 + 12.0, 220.0) / 460.0, FVector2d(X0, 220.0) / 460.0 };
			Row.Centre = FVector2d(X0 + 6.0, 215.0) / 460.0;
			Row.HeightM = 5.0;
		}
		FOsdsPoi& Cafe = Data.Pois.AddDefaulted_GetRef();
		Cafe.Unit = Data.Buildings[5].Centre; Cafe.Name = TEXT("place"); Cafe.Kind = TEXT("cafe");
		const FSeen Street = Look(Data);
		TestEqual(TEXT("a street of homes keeps its houses, all but the cafe"), Street.Homes.Num(), 11);
		TestFalse(TEXT("the cafe is no house"), Street.Homes.Contains(5));
	}

	// By a tile's edge half the neighbourhood is on the next tile: two towers on this side count for the three it takes
	// in the middle. The same three buildings stand 10 m from the east edge, then 210 m further in.
	{
		auto TwoTowers = [&Look](double ShiftM)
		{
			FOsdsTileData Data;
			Data.Id = FIntPoint(15727, 24400); // central Iowa
			const double Side = OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Data.Id.Y));
			auto Add = [&Data, Side](double X, double Y, double Width, double Depth, double HeightM)
			{
				FOsdsBuildingRow& Row = Data.Buildings.AddDefaulted_GetRef();
				const double Hx = 0.5 * Width, Hy = 0.5 * Depth;
				Row.Ring = { FVector2d(X - Hx, Y - Hy) / Side, FVector2d(X + Hx, Y - Hy) / Side, FVector2d(X + Hx, Y + Hy) / Side, FVector2d(X - Hx, Y + Hy) / Side };
				Row.Centre = FVector2d(X, Y) / Side;
				Row.HeightM = HeightM;
			};
			const double X0 = Side - 10.0 - ShiftM, Y0 = 0.5 * Side;
			Add(X0, Y0, 12.0, 10.0, 5.0);
			Add(X0 - 60.0, Y0 - 60.0, 30.0, 30.0, 32.0);
			Add(X0 - 60.0, Y0 + 60.0, 30.0, 30.0, 32.0);
			return Look(Data);
		};
		Switch->Set(0, ECVF_SetByCode);
		TestTrue(TEXT("the edge: a house by the old rule"), TwoTowers(0.0).Homes.Contains(0));
		Switch->Set(1, ECVF_SetByCode);
		TestFalse(TEXT("the edge: two towers on this side make it town"), TwoTowers(0.0).Homes.Contains(0));
		TestTrue(TEXT("the middle: two towers do not"), TwoTowers(210.0).Homes.Contains(0));

		// The shops too: three within 50 m count for four by the edge, and two do not. No building is within 12 m of one.
		auto NearShops = [&Look](double ShiftM, int32 Shops)
		{
			FOsdsTileData Data;
			Data.Id = FIntPoint(15727, 24400); // central Iowa
			const double Side = OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Data.Id.Y));
			const double X0 = Side - 10.0 - ShiftM, Y0 = 0.5 * Side;
			FOsdsBuildingRow& Row = Data.Buildings.AddDefaulted_GetRef();
			Row.Ring = { FVector2d(X0 - 6.0, Y0 - 5.0) / Side, FVector2d(X0 + 6.0, Y0 - 5.0) / Side, FVector2d(X0 + 6.0, Y0 + 5.0) / Side, FVector2d(X0 - 6.0, Y0 + 5.0) / Side };
			Row.Centre = FVector2d(X0, Y0) / Side;
			Row.HeightM = 5.0;
			const FVector2d At[] = { FVector2d(-35.0, 0.0), FVector2d(-25.0, -25.0), FVector2d(-25.0, 25.0) };
			for (int32 k = 0; k < Shops; ++k)
			{
				FOsdsPoi& Poi = Data.Pois.AddDefaulted_GetRef();
				Poi.Unit = (FVector2d(X0, Y0) + At[k]) / Side; Poi.Name = TEXT("place"); Poi.Kind = TEXT("cafe");
			}
			return Look(Data);
		};
		TestFalse(TEXT("the edge: three shops on this side make it town"), NearShops(0.0, 3).Homes.Contains(0));
		TestTrue(TEXT("the edge: two shops do not"), NearShops(0.0, 2).Homes.Contains(0));
		TestTrue(TEXT("the middle: three shops do not"), NearShops(210.0, 3).Homes.Contains(0));
	}

	// A low-rise shopping street with no named shop: the map's land for shops, laid across a tile's east edge, decides on
	// both sides of it alike. A home mapped on that land stays one, and land mapped "commercial" (it covers homes) does nothing.
	{
		auto OnLand = [&Look](int32 TileStep, const TCHAR* Class, const TCHAR* Use)
		{
			FOsdsTileData Data;
			Data.Id = FIntPoint(15727 + TileStep, 24400); // central Iowa, and the tile to the east
			const double Side = OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Data.Id.Y));
			FOsdsLandPolygon& Land = Data.Land.AddDefaulted_GetRef();
			Land.Layer = TEXT("landuse"); Land.Class = Class;
			Land.Rings.Add({ FVector2d(0.9 - TileStep, 0.4), FVector2d(1.1 - TileStep, 0.4), FVector2d(1.1 - TileStep, 0.6), FVector2d(0.9 - TileStep, 0.6) });
			for (const double Y : { 0.5, 0.7 }) // on the land, and well off it
			{
				const FVector2d Mid(TileStep ? 10.0 / Side : 1.0 - 10.0 / Side, Y), H(6.0 / Side, 5.0 / Side);
				FOsdsBuildingRow& Row = Data.Buildings.AddDefaulted_GetRef();
				Row.Ring = { Mid - H, Mid + FVector2d(H.X, -H.Y), Mid + H, Mid + FVector2d(-H.X, H.Y) };
				Row.Centre = Mid;
				Row.HeightM = 5.0;
				Row.Use = Use;
			}
			return Look(Data).Homes;
		};
		for (const int32 Step : { 0, 1 })
		{
			const TCHAR* Which = Step ? TEXT("east of the edge") : TEXT("west of the edge");
			const TArray<int32> Homes = OnLand(Step, TEXT("retail"), TEXT(""));
			TestFalse(*FString::Printf(TEXT("%s: no guessed house on the shops' land"), Which), Homes.Contains(0));
			TestTrue(*FString::Printf(TEXT("%s: a house beside it stays"), Which), Homes.Contains(1));
			TestTrue(*FString::Printf(TEXT("%s: a mapped house on it stays"), Which), OnLand(Step, TEXT("retail"), TEXT("house")).Contains(0));
			TestTrue(*FString::Printf(TEXT("%s: commercial land changes nothing"), Which), OnLand(Step, TEXT("commercial"), TEXT("")).Contains(0));
		}
	}

	// Brick's colours: every brick palette passes, the glass palette's blues and common paints do not.
	auto Hex = [](const TCHAR* H) { return FLinearColor::FromSRGBColor(FColor::FromHex(H)); };
	for (const TCHAR* H : { TEXT("8B4838"), TEXT("76503F"), TEXT("9F5A42"), TEXT("7E3F31"), TEXT("A0634B"), TEXT("6C3C2E"), TEXT("A2634A"), TEXT("B57A5C"), TEXT("C4A27F"), TEXT("8F553F"),
		TEXT("9C5B44"), TEXT("B0705A"), TEXT("C9B79C"), TEXT("5C463D"), TEXT("E4DFD4"), TEXT("ECE9E1"), TEXT("C9CBC7"), TEXT("53575A") })
	{
		TestTrue(*FString::Printf(TEXT("brick can be %s"), H), OsdsWallMix::IsBrickColour(Hex(H)));
	}
	for (const TCHAR* H : { TEXT("6F8293"), TEXT("A8B3B9"), TEXT("A8BBC7"), TEXT("A8B29A"), TEXT("9DBFA4"), TEXT("D9A0A4"), TEXT("E8D27A"), TEXT("F1C8B8") })
	{
		TestFalse(*FString::Printf(TEXT("brick is not %s by itself"), H), OsdsWallMix::IsBrickColour(Hex(H)));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFacadeTest, "OSDS.World.Buildings.FacadeGrammar", OsdsBuildingTest::Flags)
bool FOsdsFacadeTest::RunTest(const FString& Parameters)
{
	using namespace OsdsFacade;
	FRandomStream R(43);
	int32 Walls = 0, Quads = 0, Most = 0, Bare = 0, Overlaps = 0;
	TSet<int32> Looks;
	for (int32 k = 0; k < 4000; ++k)
	{
		FWall W;
		W.LenM = R.FRandRange(1.0f, 90.0f);
		W.StoreyM = R.FRandRange(2.8f, 4.6f);
		const int32 Floors = R.RandRange(1, 20);
		W.SeedBin = R.RandRange(0, 4095);
		const double Seed = W.SeedBin / 4096.0;
		W.BayM = 2.5 + 0.8 * FMath::Frac(Seed * 7.13);
		W.WindowM = W.BayM * (0.46 + 0.16 * FMath::Frac(Seed * 3.71));
		W.bStreet = R.FRand() < 0.4f; W.bBack = !W.bStreet && R.FRand() < 0.4f; W.bParty = !W.bStreet && R.FRand() < 0.2f;
		W.bShopFront = W.bStreet && R.FRand() < 0.4f; W.bWorks = R.FRand() < 0.2f; W.bMasonry = R.FRand() < 0.4f; W.bSignAtTop = W.bShopFront && R.FRand() < 0.3f;
		W.Era = R.RandRange(0, 2); W.Hash = R.GetUnsignedInt();
		W.bDepth = (k & 1) != 0; // both looks of osds.World.WallDepth
		W.RiseM = Floors * W.StoreyM + R.FRandRange(0.0f, 1.2f);
		W.Rows = FMath::FloorToInt(OsdsTileDetail::FacadeGridTop(0.0, W.RiseM, W.StoreyM, W.bShopFront) / W.StoreyM + 0.01);
		W.Share = WindowShare(W.bStreet, W.bBack, W.bParty, W.RiseM);
		if (W.bStreet && !W.bShopFront && W.LenM > 6.0) { W.Door0 = 0.5 * W.LenM; W.Door1 = W.Door0 + 0.91; }
		TArray<FPart> Parts, Again;
		Plan(W, Parts);
		Plan(W, Again);
		TestEqual(TEXT("the same wall twice"), Parts.Num(), Again.Num());
		int32 Q = 0, Look = 0;
		for (const FPart& P : Parts)
		{
			Q += P.Quads();
			Look |= 1 << static_cast<int32>(P.Part);
			if (P.S0 < -1e-6 || P.S1 > W.LenM + 1e-6 || P.Z1 > W.RiseM + 1e-6 || P.S1 <= P.S0 || P.Z1 <= P.Z0 || P.OutM <= 0.0 || P.OutM > 0.4) AddError(TEXT("a part leaves its wall"));
			if (P.Part == EPart::DockDoor || P.Part == EPart::DockFrame || P.Part == EPart::Downspout || W.bWorks) continue;
			for (int32 Row = W.bShopFront ? 1 : 0; Row < W.Rows; ++Row)
			for (int32 Bay = -20; Bay <= 20; ++Bay)
			{
				if (!OsdsWindowRole::HasWindow(Bay, W.SeedBin, W.Share, false)) continue;
				const double S0 = Bay * W.BayM - 0.5 * W.WindowM + 0.5 * W.LenM, S1 = S0 + W.WindowM;
				if (S0 < 0.12 || S1 > W.LenM - 0.12) continue;
				const double Z0 = Row * W.StoreyM + 0.95, Z1 = (Row + 1) * W.StoreyM - 0.68;
				if (P.S0 < S1 - 0.01 && P.S1 > S0 + 0.01 && P.Z0 < Z1 - 0.01 && P.Z1 > Z0 + 0.01) ++Overlaps;
			}
			if (P.Part == EPart::Pier && W.Door1 > 0.0 && P.S0 < W.Door1 && P.S1 > W.Door0) AddError(TEXT("a pier across the door"));
		}
		TestTrue(TEXT("inside its budget"), Q <= W.MaxQuads);
		if (W.LenM >= 1.2 && W.RiseM >= 2.6 && Parts.Num() == 0) ++Bare;
		Looks.Add(Look);
		++Walls; Quads += Q; Most = FMath::Max(Most, Q);
	}
	TestEqual(TEXT("no big wall left bare"), Bare, 0);
	TestEqual(TEXT("no trim over a pane"), Overlaps, 0);
	TestTrue(TEXT("walls differ"), Looks.Num() >= 8);
	TestEqual(TEXT("a party wall has no windows"), WindowShare(false, false, true, 12.0), 0);
	AddInfo(FString::Printf(TEXT("facade grammar: %d walls, %.1f quads each on average, %d at most, %d looks"), Walls, static_cast<double>(Quads) / Walls, Most, Looks.Num()));

	// In a tile: a block of mid-rise buildings gains detail on the sides no street faces, within reason.
	FOsdsTileData Data;
	Data.Id = FIntPoint(10480, 25330);
	Data.Grid = 4;
	Data.Heights.Init(20.0f, 25);
	FOsdsRoadRow& Road = Data.Roads.AddDefaulted_GetRef();
	Road.Class = TEXT("secondary"); Road.WidthM = 10.0; Road.Points = { { 0.1, 0.5 }, { 0.9, 0.5 } };
	for (int32 k = 0; k < 12; ++k)
	{
		FOsdsBuildingRow& Row = Data.Buildings.AddDefaulted_GetRef();
		const double X0 = 60.0 + 30.0 * k;
		Row.Ring = { FVector2d(X0, 210.0) / 500.0, FVector2d(X0 + 22.0, 210.0) / 500.0, FVector2d(X0 + 22.0, 236.0) / 500.0, FVector2d(X0, 236.0) / 500.0 };
		Row.Centre = FVector2d(X0 + 11.0, 223.0) / 500.0;
		Row.HeightM = 13.0; Row.Use = TEXT("apartments"); Row.YearBuilt = 1925 + 8 * k;
	}
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.FacadeGrammar"));
	if (!TestNotNull(TEXT("the switch"), Switch)) return false;
	auto Triangles = [&Data](bool& bFinite)
	{
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, 500.0);
		const FOsdsMeshData& Mesh = B->Layer(EOsdsTileLayer::Building);
		for (const auto& P : Mesh.Positions) bFinite &= !P.ContainsNaN();
		return Mesh.Indices.Num() / 3;
	};
	bool bFinite = true;
	const int32 Was = Switch->GetInt();
	Switch->Set(0, ECVF_SetByCode);
	const int32 Off = Triangles(bFinite);
	Switch->Set(1, ECVF_SetByCode);
	const int32 On = Triangles(bFinite);
	Switch->Set(Was, ECVF_SetByCode);
	AddInfo(FString::Printf(TEXT("twelve apartment blocks: %d triangles without the grammar, %d with it"), Off, On));
	TestTrue(TEXT("sound vertices"), bFinite);
	TestTrue(TEXT("the grammar adds to the walls"), On > Off);
	TestTrue(TEXT("by no more than 900 triangles a building"), On - Off < 12 * 900);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWallAlbedoTest, "OSDS.World.Buildings.WallAlbedo", OsdsBuildingTest::Flags)
bool FOsdsWallAlbedoTest::RunTest(const FString& Parameters)
{
	using namespace OsdsTileDetail;
	// Weathered paint: a 0.88 white comes down to the cap with its hue; darker colours stay.
	const FLinearColor White = FLinearColor::FromSRGBColor(FColor::FromHex(TEXT("F5F1E6")));
	const FLinearColor Capped = WeatheredPaint(White);
	TestTrue(FString::Printf(TEXT("white capped at %.2f (%.3f)"), MaxWallAlbedo, Capped.GetLuminance()), FMath::IsNearlyEqual(Capped.GetLuminance(), MaxWallAlbedo, 0.005f));
	TestTrue(TEXT("hue kept"), FMath::IsNearlyEqual(Capped.R / Capped.B, White.R / White.B, 1e-3f));
	const FLinearColor Pink = FLinearColor::FromSRGBColor(FColor::FromHex(TEXT("F4B39A")));
	TestTrue(TEXT("a colour under the cap is unchanged"), WeatheredPaint(Pink).Equals(Pink));
	TestTrue(TEXT("trim cap"), WeatheredPaint(FLinearColor::White, MaxTrimAlbedo).GetLuminance() <= MaxTrimAlbedo + 1e-3f);
	TestTrue(TEXT("tower cap"), WeatheredPaint(FLinearColor::White, MaxTowerAlbedo).GetLuminance() <= MaxTowerAlbedo + 1e-3f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoundCornersTest, "OSDS.World.Buildings.RoundCorners", OsdsBuildingTest::Flags)
bool FOsdsRoundCornersTest::RunTest(const FString& Parameters)
{
	// A 20 x 12 m block, counter-clockwise in (x, y); only the first edge (y = 0) is a street front.
	const TArray<FVector2d> Ring = { FVector2d(0, 0), FVector2d(20, 0), FVector2d(20, 12), FVector2d(0, 12) };
	double Area = 0.0;
	for (int32 i = 0; i < 4; ++i) Area += Ring[i].X * Ring[(i + 1) % 4].Y - Ring[i].Y * Ring[(i + 1) % 4].X;
	const double Sign = Area >= 0.0 ? 1.0 : -1.0;
	const TArray<bool> Front = { true, false, false, false };
	const TArray<bool> Keep = { false, false, false, false };
	TArray<FVector2d> Out;
	TArray<int32> Source;
	OsdsTileDetail::RoundCorners(Ring, Sign, Front, Keep, 2.0, Out, Source);
	// The two corners of the front round (5 points each); the back two stay square.
	TestEqual(TEXT("points"), Out.Num(), 12);
	int32 Arcs = 0;
	for (const int32 S : Source) Arcs += S == INDEX_NONE ? 1 : 0;
	TestEqual(TEXT("arc chords"), Arcs, 8);
	// Every arc point keeps the radius from its centre and stays inside the footprint.
	for (const FVector2d& P : Out)
	{
		TestTrue(FString::Printf(TEXT("%s inside"), *P.ToString()), P.X >= -1e-6 && P.X <= 20.0 + 1e-6 && P.Y >= -1e-6 && P.Y <= 12.0 + 1e-6);
	}
	const FVector2d Mid = Out[2]; // the middle of the first corner's arc (centre (2, 2), radius 2)
	TestTrue(FString::Printf(TEXT("arc radius (%.3f)"), FVector2d::Distance(Mid, FVector2d(2, 2))), FMath::IsNearlyEqual(FVector2d::Distance(Mid, FVector2d(2, 2)), 2.0, 1e-6));

	// A kept edge (a porch) keeps its corners square.
	const TArray<bool> KeepFront = { true, false, false, false };
	OsdsTileDetail::RoundCorners(Ring, Sign, Front, KeepFront, 2.0, Out, Source);
	TestEqual(TEXT("porch front stays square"), Out.Num(), 4);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBuildingAcrossTileEdgeTest, "OSDS.World.Buildings.AcrossTileEdge", OsdsBuildingTest::Flags)
bool FOsdsBuildingAcrossTileEdgeTest::RunTest(const FString& Parameters)
{
	FOsdsTileData Data;
	Data.Id = FIntPoint(18231, 25591);
	Data.Grid = 4;
	Data.Heights.Init(220.0f, 25);

	// The source footprint that produced the Martinsville collision. Its centre is in this tile,
	// and its closing facade is 30.7 m beyond the south edge of the tile.
	FOsdsBuildingRow& Building = Data.Buildings.AddDefaulted_GetRef();
	Building.Centre = FVector2d(0.61261, 0.76878);
	Building.HeightM = 5.0;
	Building.Ring = {
		{ 0.48145, 1.06250 }, { 0.66895, 0.62109 }, { 0.67383, 0.60645 },
		{ 0.67676, 0.58789 }, { 0.67578, 0.54492 }, { 0.68457, 0.54395 },
		{ 0.68555, 0.59473 }, { 0.67871, 0.62695 }, { 0.55859, 0.90527 },
		{ 0.56934, 0.91016 }, { 0.54590, 0.96289 }, { 0.55273, 0.96484 },
		{ 0.51172, 1.06250 },
	};

	const double Side = OsdsGeo::TileSizeMetres(36.634382);
	const double EdgeCm = Side * 100.0;
	const double ContactX = 23865.3;
	// It is a mapped grandstand, which the race venue draws itself now (osds.Track.Stands): off here, so it is built as any building.
	IConsoleVariable* Stands = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Track.Stands"));
	const int32 StandsWere = Stands ? Stands->GetInt() : 0;
	if (Stands) Stands->Set(0, ECVF_SetByConsole);
	ON_SCOPE_EXIT { if (Stands) Stands->Set(StandsWere, ECVF_SetByConsole); };
	const TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, Side);
	TestEqual(TEXT("the building still exists"), Build->Buildings, 1);
	const FOsdsMeshData& Mesh = Build->Layer(EOsdsTileLayer::Building);
	bool bRoof = false;
	bool bInteriorWall = false;
	bool bExteriorFacade = false;
	bool bWallAtImpact = false;
	for (int32 Index = 0; Index + 2 < Mesh.Indices.Num(); Index += 3)
	{
		const int32 Ia = Mesh.Indices[Index];
		const FVector& A = Mesh.Positions[Ia];
		const FVector& B = Mesh.Positions[Mesh.Indices[Index + 1]];
		const FVector& C = Mesh.Positions[Mesh.Indices[Index + 2]];
		const FVector Normal = FVector::CrossProduct(C - A, B - A).GetSafeNormal();
		bRoof |= Normal.Z > 0.95 && Mesh.UV1[Ia].X == OsdsSurfaceKind::Roof;
		if (FMath::Abs(Normal.Z) >= 0.05) continue;
		bInteriorWall |= FMath::Max3(A.Y, B.Y, C.Y) < EdgeCm - 1.0;
		const bool bSpansContactX = FMath::Min3(A.X, B.X, C.X) < ContactX && FMath::Max3(A.X, B.X, C.X) > ContactX;
		if (!bSpansContactX) continue;
		auto LiesAtY = [&](double Y)
		{
			return FMath::IsNearlyEqual(A.Y, Y, 0.1) && FMath::IsNearlyEqual(B.Y, Y, 0.1) && FMath::IsNearlyEqual(C.Y, Y, 0.1);
		};
		bExteriorFacade |= LiesAtY(1.0625 * EdgeCm);
		bWallAtImpact |= LiesAtY(EdgeCm);
	}
	TestTrue(TEXT("the roof remains"), bRoof);
	TestTrue(TEXT("an original in-tile facade remains"), bInteriorWall);
	TestTrue(TEXT("the original closing facade stays beyond the seam"), bExteriorFacade);
	TestFalse(TEXT("no artificial facade crosses the recorded impact at the Seam"), bWallAtImpact);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsOceanDriveSignsTest, "OSDS.World.Buildings.OceanDriveSigns", OsdsBuildingTest::Flags)
bool FOsdsOceanDriveSignsTest::RunTest(const FString& Parameters)
{
	// The start tile: its hotels carry their names on their own fronts.
	FOsdsTileData Data;
	FString Error;
	if (!TestTrue(TEXT("tile loads"), OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(FIntPoint(18180, 27907)), Data, Error))) return false;
	TestTrue(TEXT("places read"), Data.Pois.Num() > 50);
	const double Side = FOsdsWorldFrame::ForPlace(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat).TileSizeM;
	const TSharedRef<FOsdsTileBuild> Build = OsdsTileBuilder::Build(Data, Side);
	AddInfo(FString::Printf(TEXT("%d signs on %d buildings"), Build->Signs.Num(), Build->Buildings));
	TestTrue(TEXT("dozens of signs"), Build->Signs.Num() > 30);
	for (const TCHAR* Hotel : { TEXT("CARDOZO"), TEXT("LESLIE"), TEXT("THE CARLYLE"), TEXT("CAVALIER") })
	{
		const FOsdsSign* Found = Build->Signs.FindByPredicate([&](const FOsdsSign& S) { return S.Text == Hotel; });
		if (!TestNotNull(FString::Printf(TEXT("%s is signed"), Hotel), Found)) continue;
		TestTrue(FString::Printf(TEXT("%s is neon"), Hotel), Found->bNeon);
		// Ocean Drive runs north-south with the hotels on its west side: their fronts face east (yaw ~0);
		// the letters on a blade standing out of that front face north and south.
		const float Yaw = FMath::Abs(FRotator::NormalizeAxis(Found->YawDeg));
		const bool bFacesOcean = Found->bStacked ? (Yaw < 30.f || FMath::Abs(Yaw - 90.f) < 30.f) : Yaw < 30.f;
		TestTrue(FString::Printf(TEXT("%s faces the ocean or stands on a blade out of its ocean front (yaw %.0f)"), Hotel, Found->YawDeg), bFacesOcean);
		TestTrue(FString::Printf(TEXT("%s is above head height (%.1f m)"), Hotel, Found->LocationCm.Z / 100.0), Found->LocationCm.Z / 100.0 > 2.5);
	}
	return true;
}


// The helper's `buildings` reply (measured heights, use and storeys, mapped finishes) lands on the rows it
// names by index and centre, and on no other: a record with a wrong centre or base height is dropped.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBuildingFactsTest, "OSDS.World.Buildings.Facts", OsdsBuildingTest::Flags)
bool FOsdsBuildingFactsTest::RunTest(const FString& Parameters)
{
	FOsdsTileData Data;
	Data.Id = FIntPoint(100, 200);
	for (int32 i = 0; i < 3; ++i)
	{
		FOsdsBuildingRow Row;
		Row.Ring = { FVector2d(0.1 * i, 0.1), FVector2d(0.1 * i + 0.05, 0.1), FVector2d(0.1 * i + 0.05, 0.15) };
		Row.HeightM = 5.0;
		Row.Centre = FVector2d(0.1 * i + 0.03, 0.12);
		Data.Buildings.Add(Row);
	}
	const FString Json = TEXT("{\"id\":[100,200],\"status\":\"available\",")
		TEXT("\"updates\":[{\"baseIndex\":0,\"center\":[0.03,0.12],\"baseHeightM\":5,\"heightM\":11.4},")
		TEXT("{\"baseIndex\":1,\"center\":[0.5,0.5],\"baseHeightM\":5,\"heightM\":30},")
		TEXT("{\"baseIndex\":2,\"center\":[0.23,0.12],\"baseHeightM\":9,\"heightM\":30}],")
		TEXT("\"uses\":[{\"baseIndex\":1,\"center\":[0.13,0.12],\"use\":\"single_family\",\"stories\":2},{\"baseIndex\":2,\"center\":[0.23,0.12],\"use\":\"castle\",\"stories\":9}],")
		TEXT("\"finishes\":[{\"baseIndex\":1,\"center\":[0.13,0.12],\"style\":{\"shape\":\"gabled\",\"wall_material\":\"brick\",\"wall_color\":\"#aa5533\",\"roof_height\":2.5}}]}");
	TSharedPtr<FJsonObject> Reply;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	if (!TestTrue(TEXT("reply parses"), FJsonSerializer::Deserialize(Reader, Reply) && Reply.IsValid())) return false;

	const FOsdsBuildingFactsCount Count = OsdsTileData::ApplyBuildingFacts(Data, Reply);
	TestEqual(TEXT("one height lands (wrong centre and wrong base height are dropped)"), Count.Heights, 1);
	TestEqual(TEXT("measured height"), Data.Buildings[0].HeightM, 11.4);
	TestTrue(TEXT("flagged measured"), Data.Buildings[0].bHeightMeasured);
	TestEqual(TEXT("row 1 keeps its height (the update named another centre)"), Data.Buildings[1].HeightM, 5.0);
	TestEqual(TEXT("row 2 keeps its height (the base height did not match)"), Data.Buildings[2].HeightM, 5.0);
	TestEqual(TEXT("one use lands (an unknown class is dropped)"), Count.Uses, 1);
	TestEqual(TEXT("use"), Data.Buildings[1].Use, FString(TEXT("single_family")));
	TestEqual(TEXT("storeys"), Data.Buildings[1].Stories, 2);
	TestEqual(TEXT("unknown use leaves the storeys"), Data.Buildings[2].Stories, 0);
	TestEqual(TEXT("finish"), Count.Finishes, 1);
	TestEqual(TEXT("roof shape"), Data.Buildings[1].RoofShape, FString(TEXT("gabled")));
	TestEqual(TEXT("wall material"), Data.Buildings[1].WallMaterial, FString(TEXT("brick")));
	TestEqual(TEXT("wall colour"), Data.Buildings[1].WallColour, FString(TEXT("#aa5533")));
	TestEqual(TEXT("roof height"), Data.Buildings[1].RoofHeightM, 2.5);

	FOsdsTileData Other = Data;
	Other.Id = FIntPoint(101, 200);
	TestEqual(TEXT("a reply for another tile changes nothing"), OsdsTileData::ApplyBuildingFacts(Other, Reply).Heights, 0);
	return true;
}

namespace OsdsBuildingTest
{
	/** A ring given in the frame (U, V), in tile metres. */
	static TArray<FVector2d> RingInFrame(std::initializer_list<FVector2d> Pts, const FVector2d& U, const FVector2d& V)
	{
		TArray<FVector2d> Out;
		for (const FVector2d& P : Pts) Out.Add(U * P.X + V * P.Y);
		return Out;
	}

	/** Even-odd test in the frame's own coordinates. */
	static bool InsideFrameRing(const TArray<FVector2d>& R, const FVector2d& P)
	{
		bool bIn = false;
		for (int32 i = 0, j = R.Num() - 1; i < R.Num(); j = i++)
		{
			if ((R[i].Y > P.Y) != (R[j].Y > P.Y) && P.X < (R[j].X - R[i].X) * (P.Y - R[i].Y) / (R[j].Y - R[i].Y) + R[i].X) bIn = !bIn;
		}
		return bIn;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoofWingsRectangleTest, "OSDS.World.Buildings.RoofWings.Rectangle", OsdsBuildingTest::Flags)
bool FOsdsRoofWingsRectangleTest::RunTest(const FString& Parameters)
{
	using namespace OsdsTileDetail;
	const FVector2d U(1.0, 0.0), V(0.0, 1.0);
	const TArray<FVector2d> Ring = { FVector2d(3, 4), FVector2d(13, 4), FVector2d(13, 11), FVector2d(3, 11) };
	TArray<FRoofWing> Wings;
	RoofWings(Ring, U, V, Wings);
	if (!TestEqual(TEXT("a rectangle is one wing"), Wings.Num(), 1)) return false;
	TestEqual(TEXT("U0"), Wings[0].U0, 3.0, 1e-6);
	TestEqual(TEXT("U1"), Wings[0].U1, 13.0, 1e-6);
	TestEqual(TEXT("V0"), Wings[0].V0, 4.0, 1e-6);
	TestEqual(TEXT("V1"), Wings[0].V1, 11.0, 1e-6);
	// Too narrow for a roof (2 m under the 3 m short side): no wing.
	const TArray<FVector2d> Strip = { FVector2d(0, 0), FVector2d(20, 0), FVector2d(20, 2), FVector2d(0, 2) };
	RoofWings(Strip, U, V, Wings);
	TestEqual(TEXT("a 2 m strip has no wing"), Wings.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoofWingsLShapeTest, "OSDS.World.Buildings.RoofWings.LShape", OsdsBuildingTest::Flags)
bool FOsdsRoofWingsLShapeTest::RunTest(const FString& Parameters)
{
	using namespace OsdsTileDetail;
	// An L house turned 30 degrees: a 12 x 8 m main block and a 6 x 6 m wing on it (132 m2).
	const double A = FMath::DegreesToRadians(30.0);
	const FVector2d U(FMath::Cos(A), FMath::Sin(A)), V(-FMath::Sin(A), FMath::Cos(A));
	const TArray<FVector2d> Frame = { FVector2d(0, 0), FVector2d(12, 0), FVector2d(12, 8), FVector2d(6, 8), FVector2d(6, 14), FVector2d(0, 14) };
	const TArray<FVector2d> Ring = OsdsBuildingTest::RingInFrame({ Frame[0], Frame[1], Frame[2], Frame[3], Frame[4], Frame[5] }, U, V);
	TArray<FRoofWing> Wings;
	RoofWings(Ring, U, V, Wings);
	if (!TestEqual(TEXT("an L is two wings"), Wings.Num(), 2)) return false;
	TestEqual(TEXT("the main wing is the 12 x 8 block"), (Wings[0].U1 - Wings[0].U0) * (Wings[0].V1 - Wings[0].V0), 96.0, 0.5);
	// Covered share of the outline and what lies outside it, on a 0.1 m sample grid.
	int32 Inside = 0, Covered = 0;
	for (double Su = 0.05; Su < 12.0; Su += 0.1)
	for (double Sv = 0.05; Sv < 14.0; Sv += 0.1)
	{
		const FVector2d P(Su, Sv);
		if (!OsdsBuildingTest::InsideFrameRing(Frame, P)) continue;
		++Inside;
		for (const FRoofWing& W : Wings)
		{
			if (Su >= W.U0 && Su <= W.U1 && Sv >= W.V0 && Sv <= W.V1) { ++Covered; break; }
		}
	}
	TestTrue(FString::Printf(TEXT("the wings cover 90 %% of the outline (%d of %d samples)"), Covered, Inside), Inside > 0 && Covered >= 0.9 * Inside);
	for (const FRoofWing& W : Wings)
	{
		const double Width = FMath::Min(W.U1 - W.U0, W.V1 - W.V0);
		TestTrue(TEXT("a wing has a 3 m short side"), Width >= 3.0 - 1e-6);
		// The wing's ground outside the outline: no point further out than half the wing's width.
		double Worst = 0.0;
		for (double Su = W.U0 + 0.05; Su < W.U1; Su += 0.1)
		for (double Sv = W.V0 + 0.05; Sv < W.V1; Sv += 0.1)
		{
			const FVector2d P(Su, Sv);
			if (OsdsBuildingTest::InsideFrameRing(Frame, P)) continue;
			double D = 1e9;
			for (int32 i = 0; i < Frame.Num(); ++i) D = FMath::Min(D, FVector2d::Distance(P, FMath::ClosestPointOnSegment2D(P, Frame[i], Frame[(i + 1) % Frame.Num()])));
			Worst = FMath::Max(Worst, D);
		}
		TestTrue(FString::Printf(TEXT("a wing stays within half its width of the outline (%.2f m out)"), Worst), Worst <= 0.5 * Width);
	}
	// The wing runs on into the main block by half its width (3 m), for the valley.
	TestEqual(TEXT("the wing's end inside the main block"), Wings[1].V0, 5.0, 0.3);
	TestEqual(TEXT("the wing's far end"), Wings[1].V1, 14.0, 0.3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoofWingsNotchTest, "OSDS.World.Buildings.RoofWings.Notch", OsdsBuildingTest::Flags)
bool FOsdsRoofWingsNotchTest::RunTest(const FString& Parameters)
{
	using namespace OsdsTileDetail;
	// A 12 x 8 m house with a 1 x 1 m notch at a corner: the notch is no wing.
	const FVector2d U(1.0, 0.0), V(0.0, 1.0);
	const TArray<FVector2d> Ring = { FVector2d(0, 0), FVector2d(11, 0), FVector2d(11, 1), FVector2d(12, 1), FVector2d(12, 8), FVector2d(0, 8) };
	TArray<FRoofWing> Wings;
	RoofWings(Ring, U, V, Wings);
	if (!TestEqual(TEXT("a notch adds no wing"), Wings.Num(), 1)) return false;
	const double Share = (Wings[0].U1 - Wings[0].U0) * (Wings[0].V1 - Wings[0].V0) / 95.0;
	TestTrue(FString::Printf(TEXT("the one wing is over 0.9 of the outline (%.3f): the box roof stays"), Share), Share > 0.9);
	return true;
}

// Buildings OpenStreetMap lacks (helper `additions`) join the tile after its mapped rows: the source
// model's height when plausible, a centre inside the tile, at most 96 points; anything else is dropped.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBuildingAdditionsTest, "OSDS.World.Buildings.Additions", OsdsBuildingTest::Flags)
bool FOsdsBuildingAdditionsTest::RunTest(const FString& Parameters)
{
	FOsdsTileData Data;
	Data.Id = FIntPoint(100, 200);
	FOsdsBuildingRow Mapped;
	Mapped.Ring = { FVector2d(0.1, 0.1), FVector2d(0.15, 0.1), FVector2d(0.15, 0.15) };
	Mapped.HeightM = 5.0;
	Data.Buildings.Add(Mapped);
	const FString Json = TEXT("{\"id\":[100,200],\"status\":\"available\",\"additions\":[")
		TEXT("{\"ring\":[[0.5,0.5],[0.52,0.5],[0.52,0.52],[0.5,0.52]],\"displayHeightM\":5.4,\"use\":\"castle\",\"stories\":3},")
		TEXT("{\"ring\":[[0.7,0.7],[0.72,0.7],[0.72,0.72]],\"displayHeightM\":5.6,\"use\":\"single_family\",\"stories\":2,\"construction\":\"wood\",\"yearBuilt\":1987},")
		TEXT("{\"ring\":[[0.6,0.6],[0.62,0.6],[0.62,0.62]],\"heightM\":7.5},")
		TEXT("{\"ring\":[[0.99,0.5],[1.04,0.5],[1.04,0.52]],\"displayHeightM\":5},")
		TEXT("{\"ring\":[[0.3,0.3],[0.32,0.3],[0.32,0.32]],\"displayHeightM\":400},")
		TEXT("{\"ring\":[[0.3,0.3],[0.32,0.3]],\"displayHeightM\":5}]}");
	TSharedPtr<FJsonObject> Reply;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	if (!TestTrue(TEXT("reply parses"), FJsonSerializer::Deserialize(Reader, Reply) && Reply.IsValid())) return false;

	const FOsdsBuildingFactsCount Count = OsdsTileData::ApplyBuildingFacts(Data, Reply);
	TestEqual(TEXT("three outlines join (outside the tile, too tall and two points are dropped)"), Count.Additions, 3);
	if (!TestEqual(TEXT("rows"), Data.Buildings.Num(), 4)) return false;
	TestFalse(TEXT("the mapped row stays first and unflagged"), Data.Buildings[0].bAddedOutline);
	TestTrue(TEXT("added row flagged"), Data.Buildings[1].bAddedOutline);
	TestEqual(TEXT("model height"), Data.Buildings[1].HeightM, 5.4);
	TestFalse(TEXT("a model height is not a measured one"), Data.Buildings[1].bHeightMeasured);
	TestTrue(TEXT("an unknown use is dropped"), Data.Buildings[1].Use.IsEmpty() && Data.Buildings[1].Stories == 0);
	TestEqual(TEXT("inventory use"), Data.Buildings[2].Use, FString(TEXT("single_family")));
	TestEqual(TEXT("inventory storeys"), Data.Buildings[2].Stories, 2);
	TestEqual(TEXT("storeys known: the model height gives way (unknown 5 m)"), Data.Buildings[2].HeightM, 5.0);
	TestEqual(TEXT("inventory construction"), Data.Buildings[2].Construction, FString(TEXT("wood")));
	TestEqual(TEXT("block median year built"), Data.Buildings[2].YearBuilt, 1987);
	TestTrue(TEXT("a surveyed height is measured"), Data.Buildings[3].bHeightMeasured);
	TestEqual(TEXT("footprints for the built-up rule"), Data.BuildingFootprints.Num(), 3);
	TestEqual(TEXT("centres for the built-up rule"), Data.BuildingCentres.Num(), 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetFrontTest, "OSDS.World.Buildings.StreetFrontsArePaved", OsdsBuildingTest::Flags)
bool FOsdsStreetFrontTest::RunTest(const FString& Parameters)
{
	// One straight street, no mapped sidewalk. Shops 8 m from its centre line on the north side, and on the south side
	// either nothing or houses behind 9 m front yards.
	const double Side = 500.0;
	auto Town = [&](double SizeM, double GapM, double HeightM, double SetbackM)
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(18231, 25591);
		Data.Grid = 4;
		Data.Heights.Init(20.0f, 25);
		FOsdsRoadRow& Road = Data.Roads.AddDefaulted_GetRef();
		Road.Class = TEXT("secondary");
		Road.WidthM = 10.0;
		Road.Points = { { 0.1, 0.5 }, { 0.9, 0.5 } };
		for (double X = 60.0; X + SizeM < 440.0; X += SizeM + GapM)
		{
			FOsdsBuildingRow& Row = Data.Buildings.AddDefaulted_GetRef();
			const double Y1 = 250.0 - SetbackM, Y0 = Y1 - SizeM;
			Row.Ring = { FVector2d(X, Y0) / Side, FVector2d(X + SizeM, Y0) / Side, FVector2d(X + SizeM, Y1) / Side, FVector2d(X, Y1) / Side };
			Row.Centre = FVector2d(X + 0.5 * SizeM, 0.5 * (Y0 + Y1)) / Side;
			Row.HeightM = HeightM;
			// The back lots' buildings too: a town by the road network's count of centres.
			for (int32 Lot = 0; Lot < 4; ++Lot) Data.BuildingCentres.Add(Row.Centre - FVector2d(0.0, 30.0 * Lot / Side));
		}
		return OsdsTileBuilder::Build(Data, Side);
	};
	auto PavedAt = [&](const FOsdsTileBuild& B, double X, double Y)
	{
		const int32 N = OsdsGroundMask::Size;
		return B.Mask[FMath::FloorToInt(Y / Side * N) * N + FMath::FloorToInt(X / Side * N)].B > 200;
	};
	const TSharedRef<FOsdsTileBuild> Shops = Town(20.0, 4.0, 9.0, 13.0);
	TestTrue(FString::Printf(TEXT("a shop street's side is paved (%.0f m)"), Shops->StreetFrontM), Shops->StreetFrontM > 300.0);
	TestTrue(TEXT("pavement in front of a shop"), PavedAt(*Shops, 250.0, 239.0));
	TestFalse(TEXT("the empty side stays as it was"), PavedAt(*Shops, 250.0, 261.0));
	const TSharedRef<FOsdsTileBuild> Houses = Town(12.0, 8.0, 6.0, 14.0);
	TestEqual(TEXT("front lawns stay lawns"), Houses->StreetFrontM, 0.0);
	TestFalse(TEXT("a lawn in front of a house"), PavedAt(*Houses, 250.0, 239.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFuelStationTest, "OSDS.World.Buildings.FuelStationHasACanopy", OsdsBuildingTest::Flags)
bool FOsdsFuelStationTest::RunTest(const FString& Parameters)
{
	// A street, a 30 x 10 m canopy 25 m south of it with the station's point on it, and a shop behind.
	const double Side = 500.0;
	auto Station = [&](double LongM, double DeepM, bool bPoint, bool bShop)
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(18231, 25591);
		Data.Grid = 4;
		Data.Heights.Init(20.0f, 25);
		FOsdsRoadRow& Road = Data.Roads.AddDefaulted_GetRef();
		Road.Class = TEXT("secondary");
		Road.WidthM = 10.0;
		Road.Points = { { 0.1, 0.5 }, { 0.9, 0.5 } };
		auto Add = [&](double Cx, double Cy, double Wx, double Wy)
		{
			FOsdsBuildingRow& Row = Data.Buildings.AddDefaulted_GetRef();
			Row.Ring = { FVector2d(Cx - 0.5 * Wx, Cy - 0.5 * Wy) / Side, FVector2d(Cx + 0.5 * Wx, Cy - 0.5 * Wy) / Side,
				FVector2d(Cx + 0.5 * Wx, Cy + 0.5 * Wy) / Side, FVector2d(Cx - 0.5 * Wx, Cy + 0.5 * Wy) / Side };
			Row.Centre = FVector2d(Cx, Cy) / Side;
			Row.HeightM = 5.0;
			Data.BuildingCentres.Add(Row.Centre);
		};
		Add(250.0, 275.0, LongM, DeepM);
		if (bShop) Add(250.0, 305.0, 22.0, 14.0);
		if (bPoint)
		{
			Data.FuelStations.Add(FVector2d(250.0, 275.0) / Side);
			FOsdsPoi& Poi = Data.Pois.AddDefaulted_GetRef();
			Poi.Unit = Data.FuelStations[0];
			Poi.Name = TEXT("Corner Fuel");
			Poi.Kind = TEXT("fuel");
		}
		return OsdsTileBuilder::Build(Data, Side);
	};
	const TSharedRef<FOsdsTileBuild> Real = Station(30.0, 10.0, true, true);
	TestEqual(TEXT("one canopy"), Real->FuelCanopies, 1);
	const FVector2d Forecourt(250.0, 275.0);
	double RoofGround = Real->TerrainHeightAt(Forecourt);
	for (const double X : { 235.0, 265.0 })
	{
		for (const double Y : { 270.0, 280.0 }) RoofGround = FMath::Max(RoofGround, Real->TerrainHeightAt({ X, Y }));
	}
	const double Pavement = Real->TerrainHeightAt(Forecourt);
	TestFalse(TEXT("a car fits under it"), Real->IntersectsBuilding(Forecourt, 1.0, Pavement + 0.2, Pavement + 2.0));
	TestTrue(TEXT("the roof is there"), Real->IntersectsBuilding(Forecourt, 1.0, RoofGround + 4.6, RoofGround + 5.55));
	int32 Named = 0, Priced = 0;
	for (const FOsdsSign& S : Real->Signs) { Named += S.Text.Contains(TEXT("Corner Fuel"), ESearchCase::IgnoreCase); Priced += S.Text == TEXT("3.19"); }
	TestTrue(TEXT("its name is on the canopy and the road sign"), Named >= 4);
	TestEqual(TEXT("a price on both faces"), Priced, 2);
	TestEqual(TEXT("a long narrow roof alone is a canopy"), Station(30.0, 10.0, true, false)->FuelCanopies, 1);
	TestEqual(TEXT("a square building alone is the shop"), Station(18.0, 16.0, true, false)->FuelCanopies, 0);
	TestEqual(TEXT("no station, no canopy"), Station(30.0, 10.0, false, true)->FuelCanopies, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsBuildingOffRoadTest, "OSDS.World.Buildings.NoneInTheLane", OsdsBuildingTest::Flags)
bool FOsdsBuildingOffRoadTest::RunTest(const FString& Parameters)
{
	// A street along y = 250 and one 14 x 12 m house whose near wall (or corner) stands InM inside the carriageway
	// as the game builds it; a negative InM is clear of it.
	const double Side = 500.0;
	double HalfW = 0.0;
	auto House = [&](double InM, double TurnDeg)
	{
		const double NearY = 250.0 + HalfW - InM;
		FOsdsTileData Data;
		Data.Id = FIntPoint(18231, 25591);
		Data.Grid = 4;
		Data.Heights.Init(20.0f, 25);
		FOsdsRoadRow& Road = Data.Roads.AddDefaulted_GetRef();
		Road.Class = TEXT("secondary");
		Road.WidthM = 10.0;
		Road.Points = { { 0.1, 0.5 }, { 0.9, 0.5 } };
		FOsdsBuildingRow& Row = Data.Buildings.AddDefaulted_GetRef();
		const FVector2d Near(250.0, NearY);
		const double C = FMath::Cos(FMath::DegreesToRadians(TurnDeg)), S = FMath::Sin(FMath::DegreesToRadians(TurnDeg));
		for (const FVector2d& P : { FVector2d(0, 0), FVector2d(14, 0), FVector2d(14, 12), FVector2d(0, 12) })
			Row.Ring.Add((Near + FVector2d(P.X * C - P.Y * S, P.X * S + P.Y * C)) / Side);
		Row.HeightM = 6.0;
		return OsdsTileBuilder::Build(Data, Side);
	};
	auto InLane = [&](const FOsdsTileBuild& B)
	{
		FOsdsRoadHit Hit;
		for (double X = 235.0; X < 275.0; X += 0.5) for (double Y = 240.0; Y < 260.0; Y += 0.25)
			if (B.Roads.FindCarriageway(FVector2d(X, Y), Hit, INDEX_NONE, -0.1) && B.IntersectsBuilding(FVector2d(X, Y), 0.1, 20.5, 22.0)) return true;
		return false;
	};
	const TSharedRef<FOsdsTileBuild> Empty = House(-40.0, 0.0);
	FOsdsRoadHit Middle;
	if (!TestTrue(*FString::Printf(TEXT("the street is there (%d ribbons)"), Empty->Roads.Ribbons.Num()), Empty->Roads.FindCarriageway(FVector2d(252.0, 250.1), Middle))) return false;
	HalfW = Middle.HalfW;
	AddInfo(FString::Printf(TEXT("carriageway half width %.2f m"), HalfW));
	TestFalse(TEXT("a wall 1.5 m in the lane is pulled to the kerb"), InLane(*House(1.5, 0.0)));
	TestFalse(TEXT("a corner 2 m in the lane is pulled to the kerb"), InLane(*House(2.0, 30.0)));
	TestTrue(TEXT("a house clear of the road stands where it is mapped"), House(-6.0, 0.0)->IntersectsBuilding(FVector2d(257.0, 250.0 + HalfW + 6.3), 0.4, 20.5, 22.0));
	TestTrue(TEXT("a pulled house still stands"), House(1.5, 0.0)->IntersectsBuilding(FVector2d(257.0, 250.0 + HalfW + 1.0), 0.8, 20.5, 22.0));
	return true;
}

#endif

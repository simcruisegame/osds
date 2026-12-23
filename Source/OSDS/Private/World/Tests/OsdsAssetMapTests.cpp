// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Knowledge/OsdsPlaceGraph.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "HAL/IConsoleManager.h"
#include "Dom/JsonObject.h"
#include "Engine/StaticMesh.h"
#include "PhysicsEngine/BodySetup.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsAssetDressing.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"

// A check of the data: every placed CARLA model a car is meant to hit has a shape of its own, but for the two that get a box when a tile
// is installed (OsdsWorldTile.cpp, MakePropComponent). It does not check that box; a drive into a dumpster would.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsAssetMapCollisionTest, "OSDS.World.AssetMap.Collision",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOsdsAssetMapCollisionTest::RunTest(const FString& Parameters)
{
	if (OsdsCarlaCatalog::MapEntries() == 0) { AddWarning(TEXT("the CARLA art is not in this checkout: not checked")); return true; }
	const TArray<FOsdsCarlaEntry>& All = OsdsCarlaCatalog::Entries();
	int32 Checked = 0;
	for (int32 i = 0; i < All.Num(); ++i)
	{
		if (!All[i].bCollide || All[i].bFurniture || All[i].Where.IsEmpty()) continue;
		UStaticMesh* Mesh = OsdsCarlaCatalog::Mesh(i);
		if (!TestNotNull(FString::Printf(TEXT("%s loads"), *All[i].Key), Mesh)) continue;
		const UBodySetup* Body = Mesh->GetBodySetup();
		const bool bShape = Body && Body->AggGeom.GetElementCount() > 0;
		TestTrue(FString::Printf(TEXT("%s: has a shape, or is known to need the box"), *All[i].Key), bShape || All[i].Key == TEXT("SM_Dumpster") || All[i].Key == TEXT("SM_DebrisContainer"));
		++Checked;
	}
	TestTrue(FString::Printf(TEXT("models checked (%d)"), Checked), Checked > 40);
	return true;
}

// The asset map's rows: the "place" block and the tier are read, and the place type of a road side follows its
// class, edge and land use (docs/asset-map.md).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsAssetMapParseTest, "OSDS.World.AssetMap.Parse",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOsdsAssetMapParseTest::RunTest(const FString& Parameters)
{
	// A model every install has (the bench of the street furniture), with a map block.
	const FString Json = TEXT("{\"entries\": [{\"key\": \"b\", \"path\": \"/Game/Carla/Static/Static/SM_Bench01.SM_Bench01\", \"kind\": \"test_kind\",")
		TEXT("\"tier\": \"full\", \"place\": {\"where\": \"sidewalk\", \"places\": [\"downtown\"], \"per_100m\": 1.5, \"spacing_m\": 8,")
		TEXT("\"setback_m\": 0.4, \"cluster_min\": 2, \"cluster_max\": 4, \"cluster_r_m\": 1.2, \"facing\": \"road\", \"seasons\": [\"summer\"],")
		TEXT("\"radius_m\": 0.6, \"length_m\": 3, \"z_offset_m\": -0.1, \"facts\": {\"region:northeast\": 2.0}}}]}");
	const TArray<FOsdsCarlaEntry> Parsed = OsdsCarlaCatalog::Parse(Json);
	if (Parsed.Num() != 1)
	{
		AddWarning(TEXT("the CARLA bench is not in this checkout: the parse checks are skipped"));
	}
	else
	{
		const FOsdsCarlaEntry& E = Parsed[0];
		TestEqual(TEXT("where"), E.Where, FString(TEXT("sidewalk")));
		TestEqual(TEXT("places"), E.Places.Num(), 1);
		TestEqual(TEXT("per 100 m"), E.Per100m, 1.5);
		TestEqual(TEXT("spacing"), E.SpacingM, 8.0);
		TestEqual(TEXT("cluster"), E.ClusterMax, 4);
		TestEqual(TEXT("tier"), E.Tier, FString(TEXT("full")));
		TestEqual(TEXT("z offset"), E.ZOffsetM, -0.1);
		TestEqual(TEXT("fact factor"), E.Facts.FindRef(TEXT("region:northeast")), 2.0);

		FOsdsFactSet Facts;
		TestEqual(TEXT("no fact: the map's own density"), OsdsAssetDressing::FactFactor(E, Facts), 1.0);
		Facts.Add(TEXT("region:northeast"), 1.0f, TEXT("test"));
		TestEqual(TEXT("a sure fact: its factor"), OsdsAssetDressing::FactFactor(E, Facts), 2.0);
		TestTrue(TEXT("in season"), OsdsAssetDressing::InSeason(E, TEXT("season:summer")));
		TestFalse(TEXT("out of season"), OsdsAssetDressing::InSeason(E, TEXT("season:winter")));
	}

	FOsdsRibbon Rb;
	Rb.Class = TEXT("residential");
	FOsdsCellContext Cell;
	Cell.Sides[0].LandUse = TEXT("commercial");
	Cell.Sides[1].LandUse = TEXT("residential");
	TestEqual(TEXT("curbed street through shops"), OsdsAssetDressing::PlaceType(Rb, &Cell, 0, true), FString(TEXT("main_street")));
	TestEqual(TEXT("curbed street through homes"), OsdsAssetDressing::PlaceType(Rb, &Cell, 1, true), FString(TEXT("suburb")));
	TestEqual(TEXT("shops without a kerb"), OsdsAssetDressing::PlaceType(Rb, &Cell, 0, false), FString(TEXT("strip")));
	Rb.bMajor = true;
	TestEqual(TEXT("a major curbed street through shops"), OsdsAssetDressing::PlaceType(Rb, &Cell, 0, true), FString(TEXT("downtown")));
	Cell.RoadClass = TEXT("motorway");
	TestEqual(TEXT("a motorway"), OsdsAssetDressing::PlaceType(Rb, &Cell, 0, false), FString(TEXT("highway")));
	Rb.bTrack = true;
	TestEqual(TEXT("a race track"), OsdsAssetDressing::PlaceType(Rb, &Cell, 0, false), FString(TEXT("race_venue")));
	FOsdsRibbon Lane;
	Lane.Class = TEXT("unclassified");
	FOsdsCellContext Farm;
	Farm.Sides[0].LandUse = TEXT("open");
	Farm.Sides[0].Edge = static_cast<uint8>(EOsdsRoadEdge::Rural);
	TestEqual(TEXT("a country lane"), OsdsAssetDressing::PlaceType(Lane, &Farm, 0, false), FString(TEXT("rural")));
	return true;
}

// The park side of a downtown holds as few buildings as a hamlet: Chicago's 16817,24357 (19 outlines) read as open country
// and got 7 hay bales and 6 boulders (2026-12-21). What lies round the tile tells the two apart.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsUrbanAreaTest, "OSDS.World.AssetMap.UrbanArea",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOsdsUrbanAreaTest::RunTest(const FString& Parameters)
{
	auto Around = [](double Buildings, double Built, double Paths, double Streets) { FOsdsSurroundings A; A.Buildings = Buildings; A.BuiltShare = Built; A.PathsKm = Paths; A.StreetsKm = Streets; return A; };
	// helper/around.mjs on the map tiles of these places (2026-12-21).
	const FOsdsSurroundings GrantPark = Around(227, 0.182, 34.4, 11.2);
	TestTrue(TEXT("Chicago, Grant Park"), OsdsTileData::IsUrban(GrantPark));
	TestTrue(TEXT("Chicago, the lakefront drive"), OsdsTileData::IsUrban(Around(65, 0.025, 18.3, 6.0)));
	TestFalse(TEXT("Oatman, Arizona"), OsdsTileData::IsUrban(Around(26, 0.003, 1.1, 1.3)));
	TestFalse(TEXT("homes among fields, Braselton, Georgia"), OsdsTileData::IsUrban(Around(183, 0.041, 0.1, 5.2)));
	TestFalse(TEXT("a helper that does not say"), OsdsTileData::IsUrban(FOsdsSurroundings()));

	FOsdsTileData Parsed;
	FString Error;
	OsdsTileData::Parse(TEXT("{\"id\":[16817,24357],\"grid\":1,\"h\":[1,1,1,1],\"roads\":[],\"around\":{\"buildings\":227,\"built\":0.182,\"paths\":34.4,\"streets\":11.2}}"), Parsed, Error);
	TestTrue(TEXT("read from the tile"), Error.IsEmpty() && OsdsTileData::IsUrban(Parsed.Around));

	FOsdsRibbon Rb;
	Rb.Class = TEXT("secondary");
	FOsdsCellContext Cell;
	Cell.bUrbanArea = true;
	Cell.Sides[0].Edge = Cell.Sides[1].Edge = static_cast<uint8>(EOsdsRoadEdge::Rural);
	Cell.Sides[0].LandUse = TEXT("green");
	Cell.Sides[1].LandUse = TEXT("open");
	TestEqual(TEXT("grass beside a city road without a kerb"), OsdsAssetDressing::PlaceType(Rb, &Cell, 0, false), FString(TEXT("park")));
	TestEqual(TEXT("bare ground beside one"), OsdsAssetDressing::PlaceType(Rb, &Cell, 1, false), FString(TEXT("suburb")));

	if (OsdsCarlaCatalog::MapEntries() == 0) { AddWarning(TEXT("the CARLA art is not in this checkout: the tiles are not checked")); return true; }
	IConsoleVariable* Density = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.AssetDressingScale"));
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.UrbanArea"));
	if (!TestNotNull(TEXT("the density knob"), Density) || !TestNotNull(TEXT("the switch"), Switch)) return false;
	const float WasDensity = Density->GetFloat();
	const int32 Was = Switch->GetInt();
	ON_SCOPE_EXIT { Density->Set(WasDensity, ECVF_SetByCode); Switch->Set(Was, ECVF_SetByCode); };
	Density->Set(2.0f, ECVF_SetByCode);
	Switch->Set(1, ECVF_SetByCode);

	// Five roads without a building or a sidewalk, one of them a trunk road: farm country, or a lakefront.
	FOsdsTileData Data;
	Data.Id = FIntPoint(15145, 24709);
	Data.Grid = 4;
	Data.Heights.Init(400.0f, 25);
	for (int32 k = 0; k < 5; ++k)
	{
		FOsdsRoadRow& Road = Data.Roads.AddDefaulted_GetRef();
		Road.Class = k == 2 ? TEXT("trunk") : TEXT("secondary");
		Road.Name = FString::Printf(TEXT("Test Road %d"), k);
		Road.WidthM = 8.0;
		Road.Points = { FVector2d(0.02, 0.1 + 0.2 * k), FVector2d(0.98, 0.1 + 0.2 * k) };
	}
	auto Country = [&Data]()
	{
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, 470.0);
		int32 N = 0;
		for (const FOsdsPropInstance& I : B->PropInstances)
		{
			const FString& Kind = OsdsCarlaCatalog::Entries()[I.Entry].Kind;
			N += Kind == TEXT("hay_bale") || Kind == TEXT("boulder");
		}
		return N;
	};
	TestTrue(TEXT("farm country keeps its bales and boulders"), Country() > 0);
	Data.Around = GrantPark;
	TestEqual(TEXT("bales and boulders in a city, the trunk road's among them"), Country(), 0);
	Switch->Set(0, ECVF_SetByCode);
	TestTrue(TEXT("0: as before"), Country() > 0);
	return true;
}

// The map file itself: every placeable row says where it goes and is a tier, every asset row has a role, a status
// and (if unusable) a reason, and the map stays inside the game's budget of kinds and models.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsAssetMapFileTest, "OSDS.World.AssetMap.File",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOsdsAssetMapFileTest::RunTest(const FString& Parameters)
{
	FString Text;
	const FString File = FPaths::Combine(FPaths::ProjectDir(), TEXT("data/knowledge/assets/carla.json"));
	if (!TestTrue(TEXT("the asset map is there"), FFileHelper::LoadFileToString(Text, *File))) return false;
	TSharedPtr<FJsonObject> Root;
	if (!TestTrue(TEXT("it parses"), FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) && Root.IsValid())) return false;

	static const TSet<FString> Wheres = { TEXT("sidewalk"), TEXT("frontage"), TEXT("verge"), TEXT("roadside"), TEXT("paddock"),
		TEXT("gutter"), TEXT("fence_line"), TEXT("work_zone"), TEXT("back_lot") };
	static const TSet<FString> Places = { TEXT("downtown"), TEXT("main_street"), TEXT("strip"), TEXT("suburb"), TEXT("park"),
		TEXT("rural"), TEXT("highway"), TEXT("race_venue") };
	const TArray<TSharedPtr<FJsonValue>>* Entries = nullptr;
	if (!TestTrue(TEXT("entries"), Root->TryGetArrayField(TEXT("entries"), Entries))) return false;
	int32 Bad = 0;
	for (const TSharedPtr<FJsonValue>& V : *Entries)
	{
		const TSharedPtr<FJsonObject>* O = nullptr;
		if (!V->TryGetObject(O)) { ++Bad; continue; }
		const FString Key = (*O)->GetStringField(TEXT("key"));
		const FString Tier = (*O)->GetStringField(TEXT("tier"));
		if (Tier != TEXT("light") && Tier != TEXT("full")) { AddError(FString::Printf(TEXT("%s: tier '%s'"), *Key, *Tier)); ++Bad; }
		const TSharedPtr<FJsonObject>* P = nullptr;
		if ((*O)->HasField(TEXT("furniture"))) continue;
		// A pool row joins a kind an older builder draws from (grass, bush): no place block, but it needs bands.
		if ((*O)->HasField(TEXT("pool")))
		{
			const FString Kind = (*O)->GetStringField(TEXT("kind"));
			const TArray<TSharedPtr<FJsonValue>>* Bands = nullptr;
			if ((Kind != TEXT("grass") && Kind != TEXT("bush")) || !(*O)->TryGetArrayField(TEXT("bands"), Bands) || Bands->Num() == 0)
			{
				AddError(FString::Printf(TEXT("%s: pool row of kind '%s' needs kind grass or bush and bands"), *Key, *Kind)); ++Bad;
			}
			continue;
		}
		if (!(*O)->TryGetObjectField(TEXT("place"), P)) { AddError(FString::Printf(TEXT("%s: no place block"), *Key)); ++Bad; continue; }
		const FString Where = (*P)->GetStringField(TEXT("where"));
		if (!Wheres.Contains(Where)) { AddError(FString::Printf(TEXT("%s: unknown where '%s'"), *Key, *Where)); ++Bad; }
		const TArray<TSharedPtr<FJsonValue>>* Ps = nullptr;
		if ((*P)->TryGetArrayField(TEXT("places"), Ps))
		{
			for (const TSharedPtr<FJsonValue>& Pl : *Ps) if (!Places.Contains(Pl->AsString())) { AddError(FString::Printf(TEXT("%s: unknown place '%s'"), *Key, *Pl->AsString())); ++Bad; }
		}
		// Upright pieces on a sidewalk stand in the sun beside racks that throw a shadow: without one they seem to hang in
		// the air. Near the car only: a far shadow costs and is not seen. Litter and bags lie flat and go without.
		static const TSet<FString> Flat = { TEXT("litter"), TEXT("kerb_bags") };
		if ((Where == TEXT("sidewalk") || Where == TEXT("frontage")) && !Flat.Contains((*O)->GetStringField(TEXT("kind"))))
		{
			double ShadowM = 0.0;
			(*O)->TryGetNumberField(TEXT("shadow_m"), ShadowM);
			if (!(*O)->GetBoolField(TEXT("shadow")) || ShadowM <= 0.0 || ShadowM > 30.0)
			{
				AddError(FString::Printf(TEXT("%s: an upright street piece without a near shadow"), *Key)); ++Bad;
			}
		}
		double Length = 0.0, Radius = 0.0;
		if (Where == TEXT("fence_line") && (!(*P)->TryGetNumberField(TEXT("length_m"), Length) || Length < 0.5)) { AddError(FString::Printf(TEXT("%s: a fence piece needs its length"), *Key)); ++Bad; }
		if (!(*P)->TryGetNumberField(TEXT("radius_m"), Radius) || Radius <= 0.0) { AddError(FString::Printf(TEXT("%s: no footprint"), *Key)); ++Bad; }
	}
	const TArray<TSharedPtr<FJsonValue>>* Assets = nullptr;
	if (!TestTrue(TEXT("assets"), Root->TryGetArrayField(TEXT("assets"), Assets))) return false;
	for (const TSharedPtr<FJsonValue>& V : *Assets)
	{
		const TSharedPtr<FJsonObject>& O = V->AsObject();
		const FString Status = O->GetStringField(TEXT("status"));
		if (Status == TEXT("unusable") && O->GetStringField(TEXT("why")).IsEmpty()) { AddError(FString::Printf(TEXT("%s: unusable with no reason"), *O->GetStringField(TEXT("path")))); ++Bad; }
		if (Status == TEXT("unusable") && O->GetStringField(TEXT("tier")) != TEXT("none")) { AddError(FString::Printf(TEXT("%s: unusable but cooked"), *O->GetStringField(TEXT("path")))); ++Bad; }
	}
	TestEqual(TEXT("problems in the asset map"), Bad, 0);
	TestTrue(TEXT("every asset of the content is in the map (4,404 when this was written)"), Assets->Num() >= 4000);
	// The rows kept by hand beside it (4.4): all of them are models of this build, each with a place and a footprint, and the switch hides them.
	if (OsdsCarlaCatalog::MapEntries() > 0)
	{
		int32 More = 0, NoPlace = 0;
		for (const FOsdsCarlaEntry& E : OsdsCarlaCatalog::Entries())
		{
			if (!E.bMore) continue;
			++More;
			NoPlace += E.Where.IsEmpty() || E.Places.IsEmpty() || E.RadiusM <= 0.0 || (E.Where == TEXT("wall_line") && E.LengthM < 0.5);
		}
		TestTrue(FString::Printf(TEXT("the rows of more.json are in the catalogue (%d)"), More), More >= 30);
		TestEqual(TEXT("rows of more.json without a place, a footprint or a wall's length"), NoPlace, 0);
		IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.AssetDressing.More"));
		if (TestNotNull(TEXT("the switch"), Switch))
		{
			const int32 Was = Switch->GetInt();
			ON_SCOPE_EXIT { Switch->Set(Was, ECVF_SetByCode); };
			Switch->Set(0, ECVF_SetByCode);
			TestEqual(TEXT("0: nothing behind the walks"), OsdsCarlaCatalog::FindWhere(TEXT("behind_walk"), TEXT("suburb"), TEXT("north")).Num(), 0);
			Switch->Set(1, ECVF_SetByCode);
			TestTrue(TEXT("1: things behind the walks of a suburb"), OsdsCarlaCatalog::FindWhere(TEXT("behind_walk"), TEXT("suburb"), TEXT("north")).Num() > 0);
		}
	}
	AddInfo(FString::Printf(TEXT("asset map: %d assets, %d placeable rows; catalogue: %d rows from the map in this build"),
		Assets->Num(), Entries->Num(), OsdsCarlaCatalog::MapEntries()));
	return true;
}

#endif

// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Engine/StaticMesh.h"
#include "HAL/IConsoleManager.h"
#include "Misc/ScopeExit.h"
#include "PhysicsEngine/BodySetup.h"
#include "StaticMeshResources.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsStreetProps.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsWorldProps.h"

// What is a pasture and what is not.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWorldPropsRulesTest, "OSDS.World.WorldProps.Rules",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOsdsWorldPropsRulesTest::RunTest(const FString& Parameters)
{
	using namespace OsdsWorldProps;
	const FString Cover = TEXT("landcover");
	const FString Grass = TEXT("grass"), Farm = TEXT("farmland"), Meadow = TEXT("meadow"), None;
	TestTrue(TEXT("a big meadow in the country"), IsPasture(Cover, Grass, Meadow, 40000.0, false, false));
	TestTrue(TEXT("fenced farmland"), IsPasture(Cover, Farm, None, 40000.0, false, true));
	TestTrue(TEXT("fenced grassland"), IsPasture(Cover, Grass, TEXT("grassland"), 40000.0, false, true));
	TestFalse(TEXT("farmland with no fence may be a crop"), IsPasture(Cover, Farm, None, 40000.0, false, false));
	TestFalse(TEXT("an orchard"), IsPasture(Cover, Farm, TEXT("orchard"), 40000.0, false, true));
	TestFalse(TEXT("a meadow in a town"), IsPasture(Cover, Grass, Meadow, 40000.0, true, true));
	TestFalse(TEXT("a small meadow"), IsPasture(Cover, Grass, Meadow, 2000.0, false, true));
	for (const TCHAR* Kept : { TEXT(""), TEXT("golf_course"), TEXT("park"), TEXT("recreation_ground"), TEXT("scrub"), TEXT("garden") })
	{
		TestFalse(FString::Printf(TEXT("grass that is \"%s\""), Kept), IsPasture(Cover, Grass, Kept, 40000.0, false, true));
	}
	TestFalse(TEXT("a wood"), IsPasture(Cover, TEXT("wood"), None, 40000.0, false, true));
	TestFalse(TEXT("a park"), IsPasture(TEXT("park"), TEXT("nature_reserve"), None, 40000.0, false, true));
	TestTrue(TEXT("a golf course is kept grass"), IsKeptGrass(TEXT("golf_course")));
	TestFalse(TEXT("a farm shop is not"), IsKeptGrass(TEXT("farm")));
	return true;
}

// Herds stand in the pasture only, on the ground, away from the road, within the caps, and the switch takes them away.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWorldPropsCowsTest, "OSDS.World.WorldProps.Cows",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOsdsWorldPropsCowsTest::RunTest(const FString& Parameters)
{
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.WorldProps"));
	if (!TestNotNull(TEXT("the switch"), Switch)) return false;
	const int32 Was = Switch->GetInt();
	ON_SCOPE_EXIT { Switch->Set(Was, ECVF_SetByCode); };
	Switch->Set(1, ECVF_SetByCode);
	OsdsStreetProps::Warm();
	if (OsdsStreetProps::EntryFor(TEXT("pasture_cow"), 0u) == INDEX_NONE) { AddWarning(TEXT("no cow model in this build")); return true; }

	constexpr double SideM = 470.0;
	auto Tile = [](int32 Dx, const TCHAR* Kind)
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(15145 + Dx, 24709);
		Data.Grid = 4;
		Data.Heights.Init(400.0f, 25);
		FOsdsRoadRow& Road = Data.Roads.AddDefaulted_GetRef();
		Road.Class = TEXT("secondary");
		Road.Name = TEXT("Test Road");
		Road.WidthM = 8.0;
		Road.Points = { FVector2d(0.02, 0.5), FVector2d(0.98, 0.5) };
		FOsdsLandPolygon& Land = Data.Land.AddDefaulted_GetRef();
		Land.Layer = TEXT("landcover");
		Land.Class = TEXT("grass");
		Land.Tags = Kind;
		Land.Rings.Add({ FVector2d(0.0, 0.0), FVector2d(0.6, 0.0), FVector2d(0.6, 1.0), FVector2d(0.0, 1.0) });
		return Data;
	};
	auto Cows = [](const FOsdsTileBuild& B)
	{
		TArray<FVector> Out;
		for (const FOsdsPropInstance& I : B.PropInstances) if (OsdsCarlaCatalog::Entries()[I.Entry].Kind == TEXT("pasture_cow")) Out.Add(I.LocationCm / 100.0);
		return Out;
	};
	int32 All = 0, Golf = 0;
	for (int32 d = 0; d < 6; ++d)
	{
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Tile(d, TEXT("meadow")), SideM);
		const TArray<FVector> Here = Cows(*B);
		All += Here.Num();
		TestTrue(TEXT("within the cap"), Here.Num() <= OsdsWorldProps::MaxCowsPerTile);
		for (const FVector& C : Here)
		{
			const FVector2d P(C.X, C.Y);
			FOsdsRoadHit Hit;
			TestTrue(TEXT("in the pasture"), P.X < 0.6 * SideM);
			TestFalse(TEXT("away from the road"), B->Roads.FindCarriageway(P, Hit, INDEX_NONE, OsdsWorldProps::RoadClearM - 0.1));
			const double Over = C.Z - B->TerrainHeightAt(P);
			TestTrue(FString::Printf(TEXT("on the ground (%.2f m)"), Over), Over < 0.01 && Over > -0.3);
		}
		TestEqual(TEXT("every cow has its free ground"), B->Animals.Num(), Here.Num());
		for (const FOsdsAnimalSpot& A : B->Animals)
		{
			int32 Free = 0;
			for (int32 i = 0; i < 24; ++i)
			{
				for (double M = 1.0; M < 21.0; M += 1.0)
				{
					const OsdsBeings::Vec Q = A.Room.Room.Home + OsdsBeings::Heading(UE_DOUBLE_TWO_PI * i / 24.0) * M;
					if (!A.Room.Room.Has(Q)) break;
					FOsdsRoadHit Hit;
					++Free;
					TestFalse(TEXT("a cow never walks onto the road"), B->Roads.FindCarriageway(FVector2d(Q.X, Q.Y), Hit, INDEX_NONE, 3.0));
				}
			}
			TestTrue(FString::Printf(TEXT("a cow has somewhere to go (%d)"), Free), Free > 20);
		}
		Golf += Cows(*OsdsTileBuilder::Build(Tile(d, TEXT("golf_course")), SideM)).Num();
	}
	TestTrue(FString::Printf(TEXT("six meadows have cows (%d)"), All), All > 0);
	TestEqual(TEXT("no cow on a golf course"), Golf, 0);
	Switch->Set(0, ECVF_SetByCode);
	int32 Off = 0;
	for (int32 d = 0; d < 6; ++d) Off += Cows(*OsdsTileBuilder::Build(Tile(d, TEXT("meadow")), SideM)).Num();
	TestEqual(TEXT("0: none"), Off, 0);
	return true;
}

// Every row of world-props.json: it loads, its coarser meshes start one after the other, a car hits what it should, a boulder is sunk.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWorldPropsModelsTest, "OSDS.World.WorldProps.Models",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOsdsWorldPropsModelsTest::RunTest(const FString& Parameters)
{
	OsdsStreetProps::Warm();
	const TArray<FOsdsCarlaEntry>& All = OsdsCarlaCatalog::Entries();
	int32 Late = 0;
	for (int32 i = 0; i < All.Num(); ++i)
	{
		const FOsdsCarlaEntry& E = All[i];
		if (!E.bLate) continue;
		++Late;
		if (E.Kind == TEXT("roadside_boulder")) TestTrue(FString::Printf(TEXT("%s: sunk in the ground"), *E.Key), E.ZOffsetM < 0.0);
		UStaticMesh* Mesh = OsdsStreetProps::LateMesh(i);
		if (!TestNotNull(FString::Printf(TEXT("%s: mesh"), *E.Key), Mesh)) continue;
		TestEqual(FString::Printf(TEXT("%s: levels"), *E.Key), Mesh->GetNumLODs(), E.Lods.Num() + 1);
		TestNotNull(FString::Printf(TEXT("%s: material"), *E.Key), OsdsStreetProps::Material(i, 0));
		if (const FStaticMeshRenderData* Data = Mesh->GetRenderData())
		{
			for (int32 L = 1; L <= E.Lods.Num(); ++L) TestTrue(FString::Printf(TEXT("%s: level %d starts farther away"), *E.Key, L), Data->ScreenSize[L].Default < Data->ScreenSize[L - 1].Default);
		}
		const UBodySetup* Body = Mesh->GetBodySetup();
		TestEqual(FString::Printf(TEXT("%s: a car stops at it"), *E.Key), Body && Body->AggGeom.GetElementCount() > 0, E.bCollide);
	}
	TestEqual(TEXT("the 29 props"), Late, 29);
	return true;
}

#endif

// Copyright OSDS contributors. All Rights Reserved.

#include "Knowledge/OsdsRoadsideData.h"
#include "Misc/AutomationTest.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTileDetail.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStreetLightRecipeTest, "OSDS.World.StreetLights.PlaceRecipe",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FOsdsStreetLightRecipeTest::RunTest(const FString& Parameters)
{
	constexpr double Side = 320.0;
	FOsdsTileData Data;
	Data.Id = FIntPoint(16380, 26000);
	Data.Roads.Add({ TEXT("minor"), 0, TEXT("Oak Lane"), { { 0.05, 0.5 }, { 0.95, 0.5 } }, 8.0 });
	auto BuildLamps = [&](const FOsdsRoadside* Roadside, bool bTown)
	{
		FOsdsTileData Fixture = Data;
		if (bTown)
		{
			for (const FOsdsRoadRow& Road : Fixture.Roads)
			{
				const FVector2d T = (Road.Points.Last() - Road.Points[0]).GetSafeNormal();
				const FVector2d Right(-T.Y, T.X);
				for (const double Sign : { -1.0, 1.0 })
				{
					const FVector2d Offset = Right * (Sign * 6.0 / Side);
					Fixture.Pedestrian.Add({ TEXT("sidewalk"), 2.0, { Road.Points[0] + Offset, Road.Points.Last() + Offset } });
				}
			}
		}
		FOsdsTileBuild Build;
		Build.Roads.Build(Fixture, Side);
		FOsdsTileContext Cells;
		OsdsCellContext::Bake({ Fixture, Build.Roads, Side, 40.0, -90.0, 1, Roadside }, Cells);
		OsdsTileDetail::BuildStreetLights({ Fixture, Build, Side, 40.0, -90.0, {}, {}, {}, &Cells });
		TestEqual(TEXT("every rendered street light has a night light point"), Build.StreetLights, Build.LampPointsCm.Num());
		TestEqual(TEXT("lamp points and visible prop geometry agree"),
			Build.Layer(EOsdsTileLayer::Props).IsEmpty(), Build.LampPointsCm.IsEmpty());
		return MoveTemp(Build.LampPointsCm);
	};

	TestEqual(TEXT("an unmapped suburban block has no mid-block lamps"), BuildLamps(nullptr, true).Num(), 0);
	Data.Roads.Add({ TEXT("minor"), 0, TEXT("Elm Lane"), { { 0.5, 0.15 }, { 0.5, 0.85 } }, 8.0 });
	const TArray<FVector> Suburb = BuildLamps(nullptr, true);
	TestEqual(TEXT("one inferred lamp serves the suburban intersection"), Suburb.Num(), 1);
	for (const FVector& Lamp : Suburb)
	{
		TestTrue(TEXT("the suburban lamp is at the junction"), FVector2d::Distance(FVector2d(Lamp.X, Lamp.Y) / 100.0, FVector2d(160.0, 160.0)) < 18.0);
	}
	Data.Roads.Pop();

	FOsdsRoadside Roadside;
	FOsdsRoadsideWay& Way = Roadside.Roads.AddDefaulted_GetRef();
	Way.Id = 1;
	Way.Kind = TEXT("residential");
	Way.Name = TEXT("Oak Lane");
	Way.Lit = TEXT("no");
	for (const FVector2d& Unit : Data.Roads[0].Points)
	{
		FVector2d& LonLat = Way.LonLat.AddDefaulted_GetRef();
		OsdsGeo::TileToLonLat(FVector2d(Data.Id.X, Data.Id.Y) + Unit, LonLat.X, LonLat.Y);
	}
	FOsdsRoadsidePoint& Lamp = Roadside.Points.AddDefaulted_GetRef();
	Lamp.Id = 2;
	Lamp.Kind = TEXT("street_lamp");
	OsdsGeo::TileToLonLat(FVector2d(Data.Id.X + 0.5, Data.Id.Y + 0.5 + 8.0 / Side), Lamp.Lon, Lamp.Lat);
	const TArray<FVector> Mapped = BuildLamps(&Roadside, true);
	TestEqual(TEXT("the mapped lamp takes priority even on lit=no"), Mapped.Num(), 1);
	for (const FVector& Head : Mapped)
	{
		TestTrue(TEXT("the mapped lamp stays on its mapped side and station"),
			FMath::IsNearlyEqual(Head.X, 16000.0, 2.0) && Head.Y > 16400.0 && Head.Y <= 16800.0);
	}
	Roadside.Points.Reset();
	Way.Lit = TEXT("yes");
	TestTrue(TEXT("lit=yes lights the local road"), BuildLamps(&Roadside, true).Num() > 1);
	Way.Lit = TEXT("no");
	Data.Roads[0].Class = TEXT("primary");
	Way.Kind = TEXT("primary");
	TestTrue(TEXT("a city arterial gets repeated lighting"), BuildLamps(nullptr, true).Num() > 1);
	TestEqual(TEXT("lit=no overrides the city recipe"), BuildLamps(&Roadside, true).Num(), 0);
	TestEqual(TEXT("an unmapped rural arterial stays dark"), BuildLamps(nullptr, false).Num(), 0);
	Way.Lit = TEXT("yes");
	TestTrue(TEXT("lit=yes lights an uncurbed road"), BuildLamps(&Roadside, false).Num() > 1);
	return true;
}

#endif

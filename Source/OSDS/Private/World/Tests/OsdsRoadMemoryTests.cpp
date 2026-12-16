// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadMemory.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadMemoryTest, "OSDS.World.RoadMemory",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsRoadMemoryTest::RunTest(const FString& Parameters)
{
	using namespace OsdsRoadMemory;
	// A road across the middle of a tile at Delta, Utah, with the values the service gives for US 6/50 there.
	const FVector2d T = OsdsGeo::LonLatToTile(-112.577, 39.352);
	const FIntPoint Tile(FMath::FloorToInt32(T.X), FMath::FloorToInt32(T.Y));
	double Lon0, Lon1, Lat0, Lat1;
	OsdsGeo::TileToLonLat(FVector2d(Tile.X - 0.1, Tile.Y + 0.5), Lon0, Lat0);
	OsdsGeo::TileToLonLat(FVector2d(Tile.X + 1.1, Tile.Y + 0.5), Lon1, Lat1);
	const FString Body = FString::Printf(TEXT("{\"features\":[{\"attributes\":{\"F_SYSTEM\":3,\"AADT\":7085,\"AADT_SINGLE_UNIT\":948,\"AADT_COMBINATION\":981,\"IRI\":125,")
		TEXT("\"CRACKING_PERCENT\":9,\"YEAR_LAST_IMPROVEMENT\":1483228800000,\"YEAR_LAST_CONSTRUCTION\":410227200000},\"geometry\":{\"paths\":[[[%.7f,%.7f],[%.7f,%.7f]]]}},")
		TEXT("{\"attributes\":{\"F_SYSTEM\":7,\"AADT\":null,\"IRI\":null},\"geometry\":{\"paths\":[]}},{\"attributes\":{}}]}"), Lon0, Lat0, Lon1, Lat1);
	TArray<FRecord> Records;
	FString Error;
	TestTrue(TEXT("parses"), Parse(Body, Tile, Records, Error));
	if (!TestEqual(TEXT("one usable piece"), Records.Num(), 1)) return false;
	TestEqual(TEXT("the year it was last repaved"), Records[0].Surfaced, 2017);
	TestEqual(TEXT("lorries"), Records[0].Trucks, 1929.0);
	TestFalse(TEXT("not JSON"), Parse(TEXT("<html>"), Tile, Records, Error));
	Parse(Body, Tile, Records, Error);

	const FWear W = WearOf(Records[0], 2026);
	TestEqual(TEXT("nine years of fifteen"), W.Age, 0.6f, 0.01f);
	TestEqual(TEXT("9 % cracked of 20"), W.Cracks, 0.45f, 0.01f);
	TestTrue(TEXT("a busy road"), W.Traffic > 0.7f && W.Traffic < 0.85f);
	// A quiet lane with nothing measured but its class: worn, hardly driven; and more traffic always shows more.
	FRecord Lane;
	Lane.FunctionalClass = 7;
	TestTrue(TEXT("a lane is quieter"), WearOf(Lane, 2026).Traffic < 0.3f && WearOf(Lane, 2026).Age > 0.5f);

	TArray<FColor> Map;
	TestTrue(TEXT("draws"), Draw(Records, 470.0, 2026, Map));
	if (!TestEqual(TEXT("the map's size"), Map.Num(), Size * Size)) return false;
	TestEqual(TEXT("surveyed on the road"), Map[(Size / 2) * Size + Size / 2].A, static_cast<uint8>(255));
	TestEqual(TEXT("to both edges of the tile"), FMath::Min(Map[(Size / 2) * Size].A, Map[(Size / 2) * Size + Size - 1].A), static_cast<uint8>(255));
	TestEqual(TEXT("nothing far from it"), Map[10 * Size + Size / 2].A, static_cast<uint8>(0));
	TestFalse(TEXT("no records, no map"), Draw({}, 470.0, 2026, Map));
	TestTrue(TEXT("the request names the tile's box only"), Url(Tile).Contains(TEXT("geometry=-112.")) && !Url(Tile).Contains(TEXT("%")));
	return true;
}

#endif

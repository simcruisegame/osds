// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInterface.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Presentation/OsdsCarClock.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "Presentation/OsdsLowBeamPattern.h"
#include "World/OsdsGroundRecipe.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileDetail.h"

namespace
{
	constexpr EAutomationTestFlags WorldDetailTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLowBeamPatternTest, "OSDS.Presentation.LowBeamPattern", WorldDetailTestFlags)
bool FOsdsLowBeamPatternTest::RunTest(const FString& Parameters)
{
	using OsdsLowBeamPattern::Relative;
	// The hot spot sits just under the cut-off, slightly to the curb side.
	TestTrue(TEXT("hot spot near full"), Relative(-1.4, 2.5) > 0.95);
	// Oncoming side: a sharp horizontal cut-off 0.57 degrees down.
	TestTrue(TEXT("oncoming side lit under the cut-off"), Relative(-1.0, -5.0) > 0.5);
	TestTrue(TEXT("oncoming side dark above it (glare under 2 %)"), Relative(0.0, -5.0) < 0.02 && Relative(1.0, -5.0) < 0.02);
	// Curb side: the cut-off rises at 15 degrees, so signs at the right are lit.
	TestTrue(TEXT("curb side lit above the horizon past the kink"), Relative(0.5, 6.0) > 0.4);
	TestTrue(TEXT("under 1 % high above the road"), Relative(5.0, 0.0) < 0.01 && Relative(5.0, 10.0) < 0.01);
	// The foreground is dimmer than the throw, so the near road does not dazzle the driver.
	TestTrue(TEXT("foreground dimmer than the hot spot"), Relative(-15.0, 0.0) < 0.5 * Relative(-1.4, 2.5));
	// On a flat road 0.6 m under the lamp, lux = I sin^3 / h^2: 3.4 m ahead against 11.4 m ahead.
	auto RoadLux = [](double DownDeg, bool bEven) { return 15000.0 * Relative(-DownDeg, 0.0, bEven) * FMath::Pow(FMath::Sin(FMath::DegreesToRadians(DownDeg)), 3.0) / 0.36; };
	TestTrue(TEXT("the near road does not burn out: under 5 times the road 11 m ahead"), RoadLux(10.0, true) < 5.0 * RoadLux(3.0, true));
	TestTrue(TEXT("... which it did before"), RoadLux(10.0, false) > 5.0 * RoadLux(3.0, false));
	TestTrue(TEXT("the far road keeps its light"), Relative(-2.0, 0.0, true) == Relative(-2.0, 0.0, false));
	TestNotNull(TEXT("osds.Lamps.EvenRoad exists"), IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Lamps.EvenRoad")));
	// The switch sets this parameter on the lamp's material. A packaged game loads a saved copy (OsdsBuildWorldMaterials):
	// one saved before 4.4 has no such parameter, and the old beam stays. None is made where nothing can be drawn.
	if (const UMaterialInterface* Beam = OsdsLowBeamPattern::Get())
	{
		float Even = -1.f;
		TestTrue(TEXT("the beam's material has EvenRoad, on"), Beam->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("EvenRoad")), Even) && Even == 1.f);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsParkingLayoutTest, "OSDS.World.ParkingLayout", WorldDetailTestFlags)
bool FOsdsParkingLayoutTest::RunTest(const FString& Parameters)
{
	using namespace OsdsLanes;
	// Ocean Drive: a 10 m one-way tertiary street with built-up edges parks on both sides.
	const FParking Ocean = Parking(TEXT("tertiary"), 5.0, 1, true, true);
	TestEqual(TEXT("Ocean Drive parks left"), Ocean.Left, 2.4);
	TestEqual(TEXT("Ocean Drive parks right"), Ocean.Right, 2.4);
	// Its single lane is centred between the parking lanes.
	TestEqual(TEXT("one lane, centred"), RightLaneCentreM(TEXT("tertiary"), 5.0, 1, Ocean), 0.0, 1e-9);
	// Narrow one-way: one side, the driver's right first, else the other curb.
	const FParking NarrowRight = Parking(TEXT("residential"), 3.0, 1, true, true);
	TestTrue(TEXT("6 m one-way parks on the driver's right"), NarrowRight.Right == 2.4 && NarrowRight.Left == 0.0);
	const FParking NarrowLeft = Parking(TEXT("residential"), 3.0, 1, true, false);
	TestTrue(TEXT("6 m one-way with only a left curb parks there"), NarrowLeft.Left == 2.4 && NarrowLeft.Right == 0.0);
	// Two-way: both sides or none.
	TestEqual(TEXT("11 m two-way parks both sides"), Parking(TEXT("residential"), 5.5, 0, true, true).Left, 2.4);
	TestEqual(TEXT("9 m two-way has no room"), Parking(TEXT("residential"), 4.5, 0, true, true).Left, 0.0);
	// Arterials and rural roads never.
	TestEqual(TEXT("primary never"), Parking(TEXT("primary"), 8.0, 0, true, true).Right, 0.0);
	TestEqual(TEXT("rural never"), Parking(TEXT("residential"), 6.0, 0, false, false).Right, 0.0);
	// The map's own lanes come first: the cars on the driver's left go, then those on the right.
	const FParking Two = Parking(TEXT("tertiary"), 5.0, 1, true, true, 2);
	TestTrue(TEXT("two mapped lanes on 10 m: cars on the driver's right only"), Two.Left == 0.0 && Two.Right == 2.4);
	const FParking Against = Parking(TEXT("tertiary"), 5.0, -1, true, true, 2);
	TestTrue(TEXT("... and the driver's right it is when the traffic runs against the stations"), Against.Right == 0.0 && Against.Left == 2.4);
	const FParking Three = Parking(TEXT("secondary"), 4.65, 1, true, true, 3);
	TestTrue(TEXT("three mapped lanes on 9.3 m: no cars"), Three.Left == 0.0 && Three.Right == 0.0);
	int32 Lanes = 0;
	double LaneM = 0.0;
	TravelLanes(TEXT("secondary"), 4.65, 1, Three, Lanes, LaneM);
	TestEqual(TEXT("and three lanes"), Lanes, 3);
	TestTrue(TEXT("that lie on the road"), RightLaneCentreM(TEXT("secondary"), 4.65, 1, Three) + 0.5 * LaneM < 4.65 && Lanes * LaneM < 9.3);
	TestEqual(TEXT("four on 10 m do not fit anyhow: the count says nothing"), Parking(TEXT("tertiary"), 5.0, 1, true, true, 4).Left, 2.4);
	TestEqual(TEXT("two mapped lanes leave an 11 m two-way street its cars"), Parking(TEXT("residential"), 5.5, 0, true, true, 2).Left, 2.4);
	// Two-way lanes are drawn and driven by the width alone, so a count must not empty the kerbs and leave bare asphalt.
	TestEqual(TEXT("and so do three"), Parking(TEXT("residential"), 5.5, 0, true, true, 3).Left, 2.4);
	TestEqual(TEXT("no count: two lanes at most on a one-way road"), OneWayLanes(9.3, 0), 2);
	// Without parking the lane layout is the old one.
	TestEqual(TEXT("unchanged without parking"), RightLaneCentreM(TEXT("residential"), 5.0, 0), RightLaneCentreM(TEXT("residential"), 5.0, 0, FParking()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRegionalDetailTest, "OSDS.World.RegionalDetail", WorldDetailTestFlags)
bool FOsdsRegionalDetailTest::RunTest(const FString& Parameters)
{
	using namespace OsdsTileDetail;
	TestTrue(TEXT("Ocean Drive at 8th Street is Art Deco"), StyleForPlace(25.7780, -80.1312) == EBuildingStyle::MiamiBeachDeco);
	TestTrue(TEXT("Downtown Miami is not"), StyleForPlace(25.7743, -80.1937) == EBuildingStyle::Generic);
	TestTrue(TEXT("Telluride is not"), StyleForPlace(37.9374, -107.8119) == EBuildingStyle::Generic);
	TestTrue(TEXT("coconut palms in Miami Beach"), IsCoconutPalmRegion(25.78, -80.13));
	TestTrue(TEXT("and Key West"), IsCoconutPalmRegion(24.555, -81.78));
	TestTrue(TEXT("and Honolulu"), IsCoconutPalmRegion(21.28, -157.83));
	TestFalse(TEXT("not Orlando"), IsCoconutPalmRegion(28.54, -81.38));
	TestFalse(TEXT("not Oatman"), IsCoconutPalmRegion(35.04, -114.37));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCarClockTest, "OSDS.Presentation.CarClock", WorldDetailTestFlags)
bool FOsdsCarClockTest::RunTest(const FString& Parameters)
{
	using namespace OsdsCarClock;
	auto At = [](const TCHAR* Iso) { FDateTime T; FDateTime::ParseIso8601(Iso, T); return T; };
	TestEqual(TEXT("Miami Beach, November: EST"), Format12(LocalMinutes(At(TEXT("2026-11-11T16:00:00Z")), 25.78, -80.13)), FString(TEXT("11:00")));
	TestEqual(TEXT("Miami Beach, July: EDT"), Format12(LocalMinutes(At(TEXT("2026-07-01T16:00:00Z")), 25.78, -80.13)), FString(TEXT("12:00")));
	TestEqual(TEXT("Chicago, January: CST"), Format12(LocalMinutes(At(TEXT("2026-01-15T18:30:00Z")), 41.88, -87.63)), FString(TEXT("12:30")));
	TestEqual(TEXT("Phoenix keeps MST in summer"), Format12(LocalMinutes(At(TEXT("2026-07-01T19:05:00Z")), 33.45, -112.07)), FString(TEXT("12:05")));
	TestEqual(TEXT("Los Angeles, July: PDT"), Format12(LocalMinutes(At(TEXT("2026-07-01T19:05:00Z")), 34.05, -118.24)), FString(TEXT("12:05")));
	TestEqual(TEXT("Honolulu: HST, no DST"), Format12(LocalMinutes(At(TEXT("2026-07-01T22:00:00Z")), 21.31, -157.86)), FString(TEXT("12:00")));
	TestEqual(TEXT("Telluride in winter: MST"), Format12(LocalMinutes(At(TEXT("2026-02-01T07:00:00Z")), 37.94, -107.81)), FString(TEXT("12:00")));
	TestEqual(TEXT("DST starts on the second Sunday of March"), Format12(LocalMinutes(At(TEXT("2026-03-08T07:30:00Z")), 25.78, -80.13)), FString(TEXT("3:30")));
	TestEqual(TEXT("midnight shows 12"), Format12(0), FString(TEXT("12:00")));
	// The NB's radio display shares the clock's texture and shows its station.
	FOsdsCarPresentationProfile Nb;
	FString Error;
	if (TestTrue(TEXT("nb2001 profile loads"), OsdsPresentationProfiles::Load(TEXT("nb2001"), Nb, Error)) && TestTrue(TEXT("nb2001 has a clock"), Nb.Clock.IsSet()))
	{
		TestNearlyEqual(TEXT("the radio is tuned to 91.3 FM"), Nb.Clock->RadioMHz, 91.3, 1e-6);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsGroundRecipeDistanceTest, "OSDS.World.GroundRecipeDistance", WorldDetailTestFlags)
bool FOsdsGroundRecipeDistanceTest::RunTest(const FString& Parameters)
{
	// One source cell in the middle of a 33-cell grid: the chamfer distance is near the true distance.
	constexpr int32 N = 33;
	TArray<uint8> Source;
	Source.Init(0, N * N);
	Source[16 * N + 16] = 1;
	TArray<float> D;
	OsdsGroundRecipe::Distance(Source, N, D);
	TestEqual(TEXT("zero on the source"), D[16 * N + 16], 0.f);
	TestEqual(TEXT("straight: 10 cells"), D[16 * N + 26], 10.f, 0.01f);
	const float Diag = D[26 * N + 26]; // true 14.14
	TestTrue(TEXT("diagonal within 8 %"), FMath::Abs(Diag - 14.142f) / 14.142f < 0.08f);
	const float Knight = D[21 * N + 26]; // (10, 5): true 11.18
	TestTrue(TEXT("oblique within 8 %"), FMath::Abs(Knight - 11.18f) / 11.18f < 0.08f);
	// No source: every cell is far.
	Source.Init(0, N * N);
	OsdsGroundRecipe::Distance(Source, N, D);
	TestTrue(TEXT("no source: far"), D[0] > 1.0e5f);
	return true;
}

#endif

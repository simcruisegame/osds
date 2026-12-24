// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsDriveHud.h"
#include "Tests/RealLaps.h"
#include "Tests/VehicleBenchWorld.h"

namespace
{
	constexpr EAutomationTestFlags HudReadableTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTyreCardReadableTest, "OSDS.UI.TyreCardReadable", HudReadableTestFlags)
bool FOsdsTyreCardReadableTest::RunTest(const FString&)
{
	// Every figure on the tyre card is 26 px or more at 1080p.
	TestTrue(TEXT("the temperature is 26 px or more"), FOsdsDriveHud::TyreTempPx >= 26.f);
	TestTrue(TEXT("the pressure, state and brake text is 26 px or more"), FOsdsDriveHud::TyreTextPx >= 26.f);
	// The state is a word, not a colour alone. Grip is the share of full grip the tyre gives at its temperature.
	TestEqual(TEXT("a tyre in its window"), FString(FOsdsDriveHud::TyreStateWord(1.0, 85.0, 85.0)), FString(TEXT("OK")));
	TestEqual(TEXT("within 2 % of full grip is still OK"), FString(FOsdsDriveHud::TyreStateWord(0.985, 70.0, 85.0)), FString(TEXT("OK")));
	TestEqual(TEXT("a cold tyre"), FString(FOsdsDriveHud::TyreStateWord(0.9, 30.0, 85.0)), FString(TEXT("COLD")));
	TestEqual(TEXT("a hot tyre"), FString(FOsdsDriveHud::TyreStateWord(0.9, 130.0, 85.0)), FString(TEXT("HOT")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRacingLineBandsByShapeTest, "OSDS.UI.RacingLineBandsByShape", HudReadableTestFlags)
bool FOsdsRacingLineBandsByShapeTest::RunTest(const FString&)
{
	TestEqual(TEXT("no braking asked: go"), FOsdsDriveHud::TrackLineBand(0.0), 0);
	TestEqual(TEXT("a third of the brakes: ease off"), FOsdsDriveHud::TrackLineBand(0.4), 1);
	TestEqual(TEXT("three quarters of the brakes: brake"), FOsdsDriveHud::TrackLineBand(0.8), 2);
	// Over 100 line points (400 m): go is solid, ease off has one gap in four, brake is half gaps.
	int32 Drawn[3] = { 0, 0, 0 };
	for (int32 Band = 0; Band < 3; ++Band)
	{
		for (int32 i = 0; i < 100; ++i) Drawn[Band] += FOsdsDriveHud::TrackLineQuadDrawn(Band, i) ? 1 : 0;
	}
	TestEqual(TEXT("the go band is solid"), Drawn[0], 100);
	TestEqual(TEXT("the ease-off band has one gap in four"), Drawn[1], 75);
	TestEqual(TEXT("the brake band is dashes"), Drawn[2], 50);
	// The dashes are fixed to the road (the line point), so they do not crawl as the car moves; and never two gaps running.
	for (int32 i = 0; i < 100; ++i)
	{
		TestTrue(TEXT("a brake dash or the next one is drawn"), FOsdsDriveHud::TrackLineQuadDrawn(2, i) || FOsdsDriveHud::TrackLineQuadDrawn(2, i + 1));
	}
	TestTrue(TEXT("the brake dashes are wider than the line"), FOsdsDriveHud::TrackLineBrakeWiden > 1.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRacingLineBrakeBandTest, "OSDS.UI.RacingLineBrakesWhereThePlanDoes", HudReadableTestFlags)
bool FOsdsRacingLineBrakeBandTest::RunTest(const FString&)
{
	// A car driven on its plan toward the biggest stop of COTA: the line ahead turns red near where the plan brakes, for a car
	// with wings (its brakes hold three times as much at speed) as for one without.
	const FOsdsTrack* Track = OsdsTracks::All().FindByPredicate([](const FOsdsTrack& X) { return X.Id == TEXT("austin"); });
	TArray<FVector2d> Loop;
	FVector2d Dir;
	if (!TestNotNull(TEXT("COTA"), Track) || !TestTrue(TEXT("a course"), OsdsCourseM(*Track, Loop, Dir))) return false;
	for (const TCHAR* Id : { TEXT("formulacar"), TEXT("meridian_z") })
	{
		FOsdsCarDefinition Def;
		if (!OsdsLoadBenchCar(*this, Id, Def)) continue;
		const FOsdsLineCar Car = FOsdsLineCar::FromCar(Def);
		TestTrue(FString::Printf(TEXT("%s: no road needed to go faster"), Id), Car.StopDistance(20.0, 30.0) == 0.0);
		TestTrue(FString::Printf(TEXT("%s: a stop in two parts is as long as in one"), Id), FMath::IsNearlyEqual(Car.StopDistance(70.0, 45.0) + Car.StopDistance(45.0, 20.0), Car.StopDistance(70.0, 20.0), 1.0));
		FOsdsRacingLine Line;
		if (!TestTrue(TEXT("a line"), Line.Build(Loop, Track->WidthM, FVector2d::ZeroVector, Dir, Car))) return false;
		const FOsdsLineCorner* Big = nullptr;
		for (const FOsdsLineCorner& Corner : Line.Corners) if (!Big || Corner.EntrySpeedMps - Corner.ApexSpeedMps > Big->EntrySpeedMps - Big->ApexSpeedMps) Big = &Corner;
		if (!TestNotNull(TEXT("a corner"), Big)) return false;
		// The strip as FOsdsDriveHud::DrawTrackLine lays it: 4 to 220 m ahead.
		double RedBeforeM = -1000.0;
		int32 From = 0;
		while (From + 1 < Line.S.Num() && Line.S[From] < Big->BrakeS) ++From;
		for (int32 k = -60; k <= 20 && RedBeforeM < -500.0; ++k)
		{
			const int32 Here = Line.Wrap(From + k);
			for (int32 j = 1; j <= 55; ++j)
			{
				const int32 There = Line.Wrap(Here + j);
				const double Road = Line.Ahead(Line.S[Here], Line.S[There]);
				if (Road < 4.0 || Road > 220.0) continue;
				if (FOsdsDriveHud::TrackLineBand(FOsdsDriveHud::TrackLineNeed(Car, Line.Speed[Here], Line.Speed[There], Road)) != 2) continue;
				RedBeforeM = -k * FOsdsRacingLine::StepM;
				break;
			}
		}
		AddInfo(FString::Printf(TEXT("%s, turn %d, %.0f to %.0f m/s: red from %.0f m before the plan brakes"), Id, Big->Number, Big->EntrySpeedMps, Big->ApexSpeedMps, RedBeforeM));
		TestTrue(FString::Printf(TEXT("%s: red near the plan's braking point (%.0f m before it)"), Id, RedBeforeM), RedBeforeM >= -20.0 && RedBeforeM <= 70.0);
	}
	return true;
}

#endif

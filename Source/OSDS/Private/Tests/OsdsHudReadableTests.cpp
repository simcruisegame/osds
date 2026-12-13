// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsDriveHud.h"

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

#endif

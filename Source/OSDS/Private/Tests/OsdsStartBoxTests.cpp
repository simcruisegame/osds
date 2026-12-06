// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsStartBox.h"

namespace
{
	constexpr EAutomationTestFlags StartBoxTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/** Feeds the box a car at one place and speed for Seconds, at 60 frames a second: how many times the menu opened. */
	int32 Hold(FOsdsStartBox& Box, double AlongM, double AcrossM, double SpeedMps, double Seconds, bool bBlocked = false)
	{
		int32 Opened = 0;
		for (double T = 0.0; T < Seconds; T += 1.0 / 60.0) Opened += Box.Update(AlongM, AcrossM, SpeedMps, 1.0 / 60.0, bBlocked) ? 1 : 0;
		return Opened;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStartBoxStopOpensTest, "OSDS.Gameplay.StartBox.StopOpensTheMenuOnce", StartBoxTestFlags)
bool FOsdsStartBoxStopOpensTest::RunTest(const FString&)
{
	FOsdsStartBox Box;
	Box.Set(14.0);
	const double C = -FOsdsStartBox::BehindLineM;

	// Driving through the box at 20 m/s opens nothing; nor does a stop beside it, or ahead of it on the line.
	TestEqual(TEXT("driving through"), Hold(Box, C, 0.0, 20.0, 3.0), 0);
	TestEqual(TEXT("stopped beside the box"), Hold(Box, C, Box.GetHalfWidthM() + 0.5, 0.0, 3.0), 0);
	TestEqual(TEXT("stopped on the line"), Hold(Box, 0.0, 0.0, 0.0, 3.0), 0);

	// A stop in the box opens the menu once, after the hold time and not before.
	TestEqual(TEXT("a short stop"), Hold(Box, C, 0.0, 0.0, 0.5 * FOsdsStartBox::StopForS), 0);
	TestEqual(TEXT("the stop goes on"), Hold(Box, C, 0.0, 0.0, 3.0), 1);
	// Still standing there (the menu was closed): not again.
	TestEqual(TEXT("still in the box"), Hold(Box, C, 0.0, 0.0, 10.0), 0);
	// Out of the box and back: again.
	TestEqual(TEXT("left the box"), Hold(Box, C + 30.0, 0.0, 8.0, 1.0), 0);
	TestEqual(TEXT("back in the box"), Hold(Box, C + 2.0, -1.0, 0.2, 3.0), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStartBoxBlockedTest, "OSDS.Gameplay.StartBox.NotDuringARace", StartBoxTestFlags)
bool FOsdsStartBoxBlockedTest::RunTest(const FString&)
{
	FOsdsStartBox Box;
	Box.Set(14.0);
	const double C = -FOsdsStartBox::BehindLineM;

	// On the grid of a race, in the box: nothing, and nothing when the race ends with the car still there.
	TestEqual(TEXT("on the grid"), Hold(Box, C, 1.0, 0.0, 6.0, true), 0);
	TestEqual(TEXT("the race ended, the car still there"), Hold(Box, C, 1.0, 0.0, 6.0, false), 0);
	// A lap later the driver stops in the box.
	Hold(Box, 200.0, 0.0, 30.0, 1.0);
	TestEqual(TEXT("stops in the box after the race"), Hold(Box, C, 0.0, 0.0, 3.0), 1);

	// A narrow track's box stays inside the track; a wide track's box has the most width.
	FOsdsStartBox Narrow, Wide;
	Narrow.Set(8.0);
	Wide.Set(24.0);
	TestTrue(TEXT("narrow box inside the track"), Narrow.GetHalfWidthM() <= 3.0);
	TestTrue(TEXT("a usual track's box is 1 m inside each edge"), FMath::IsNearlyEqual(Box.GetHalfWidthM(), 6.0));
	TestEqual(TEXT("wide box"), Wide.GetHalfWidthM(), FOsdsStartBox::MaxHalfWidthM);
	// A rolling car (a creep above the stop speed) does not count as stopped.
	TestEqual(TEXT("creeping"), Hold(Wide, C, 0.0, 1.0, 5.0), 0);
	return true;
}

#endif

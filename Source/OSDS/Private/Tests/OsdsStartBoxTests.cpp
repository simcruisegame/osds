// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Algo/Reverse.h"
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
	const double C = 0.0;  // the box's own frame: its centre

	// Driving through the box at 20 m/s opens nothing; nor does a stop beside it, or ahead of it on the line.
	TestEqual(TEXT("driving through"), Hold(Box, C, 0.0, 20.0, 3.0), 0);
	TestEqual(TEXT("stopped beside the box"), Hold(Box, C, Box.GetHalfWidthM() + 0.5, 0.0, 3.0), 0);
	TestEqual(TEXT("stopped on the line"), Hold(Box, FOsdsStartBox::BehindLineM, 0.0, 0.0, 3.0), 0);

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
	const double C = 0.0;  // the box's own frame: its centre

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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStartBoxRestartTest, "OSDS.Gameplay.StartBox.RestartPutsTheCarInIt", StartBoxTestFlags)
bool FOsdsStartBoxRestartTest::RunTest(const FString&)
{
	FOsdsStartBox Box;
	Box.Set(14.0);
	// Restart puts the car in the box, stopped: the menu does not open however long it stands there.
	Hold(Box, 200.0, 0.0, 30.0, 1.0);
	Box.Disarm();
	TestEqual(TEXT("stands in the box after Restart"), Hold(Box, 0.0, 0.0, 0.0, 10.0), 0);
	// It drives a lap and stops in the box: the menu opens.
	Hold(Box, 200.0, 0.0, 30.0, 1.0);
	TestEqual(TEXT("stops in the box a lap later"), Hold(Box, 0.0, 0.0, 0.0, 3.0), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStartBoxPlaceTest, "OSDS.Gameplay.StartBox.PlacedAlongTheCourse", StartBoxTestFlags)
bool FOsdsStartBoxPlaceTest::RunTest(const FString&)
{
	// A course with few points, as the track data has them: a 1000 m straight east through the line (its ends
	// 700 m behind and 300 m past it), a bend back, and a return leg that passes 40 m north of the line with a
	// point right there (nearer to the line than either end of the line's own segment).
	const TArray<FVector2d> Course = { FVector2d(-700, 0), FVector2d(300, 0), FVector2d(340, 20), FVector2d(300, 40), FVector2d(0, 40),
		FVector2d(-700, 40), FVector2d(-740, 20) };
	const FVector2d East(1.0, 0.0);
	FVector2d Centre, Dir;
	TestTrue(TEXT("placed"), FOsdsStartBox::Place(Course, East, -60.0, Centre, Dir));
	TestTrue(FString::Printf(TEXT("60 m behind the line on the line's own straight (%s)"), *Centre.ToString()), Centre.Equals(FVector2d(-60.0, 0.0), 0.01));
	TestTrue(TEXT("facing the racing direction"), Dir.Equals(East, 0.001));
	// The same course in the other order (the data does not say which way the points run): the same box.
	TArray<FVector2d> Reversed = Course;
	Algo::Reverse(Reversed);
	TestTrue(TEXT("placed, course reversed"), FOsdsStartBox::Place(Reversed, East, -60.0, Centre, Dir));
	TestTrue(FString::Printf(TEXT("the same box with the course reversed (%s)"), *Centre.ToString()), Centre.Equals(FVector2d(-60.0, 0.0), 0.01) && Dir.Equals(East, 0.001));
	// Past the line, round the bend: 300 m of straight, then 30 m into the 44.7 m bend segment.
	TestTrue(TEXT("placed past the bend"), FOsdsStartBox::Place(Course, East, 330.0, Centre, Dir));
	const FVector2d Bend = (FVector2d(340, 20) - FVector2d(300, 0)).GetSafeNormal();
	TestTrue(FString::Printf(TEXT("round the bend (%s)"), *Centre.ToString()), Centre.Equals(FVector2d(300, 0) + Bend * 30.0, 0.01) && Dir.Equals(Bend, 0.001));
	// Behind the first point: back round the closing segment and the far leg.
	TestTrue(TEXT("placed behind the first point"), FOsdsStartBox::Place(Course, East, -720.0, Centre, Dir));
	TestTrue(FString::Printf(TEXT("on the closing segment (%s)"), *Centre.ToString()), FMath::IsNearlyEqual(FVector2d::Distance(Centre, FVector2d(-700, 0)), 20.0, 0.01) && Centre.X < -700.0);
	// A line that is not on the course (200 m from it): no place from the course, the bearing's point instead.
	TArray<FVector2d> Far = Course;
	for (FVector2d& P : Far) P.Y += 200.0;
	TestFalse(TEXT("a line off the course"), FOsdsStartBox::Place(Far, East, -60.0, Centre, Dir));
	TestTrue(TEXT("falls back to the bearing"), Centre.Equals(FVector2d(-60.0, 0.0), 0.01) && Dir.Equals(East, 0.001));
	return true;
}

#endif

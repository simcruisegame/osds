// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsRacingLine.h"
#include "Gameplay/OsdsTrackRubber.h"

namespace
{
	/** Two 200 m straights joined by half circles of radius R, counter-clockwise (as OsdsRacingLineTests). */
	TArray<FVector2d> RubberStadium(double R)
	{
		TArray<FVector2d> P;
		for (double x = -100.0; x < 100.0; x += 5.0) P.Add(FVector2d(x, -R));
		for (int32 k = 0; k < 36; ++k) { const double a = -UE_DOUBLE_HALF_PI + UE_DOUBLE_PI * k / 36.0; P.Add(FVector2d(100.0 + R * FMath::Cos(a), R * FMath::Sin(a))); }
		for (double x = 100.0; x > -100.0; x -= 5.0) P.Add(FVector2d(x, R));
		for (int32 k = 0; k < 36; ++k) { const double a = UE_DOUBLE_HALF_PI + UE_DOUBLE_PI * k / 36.0; P.Add(FVector2d(-100.0 + R * FMath::Cos(a), R * FMath::Sin(a))); }
		return P;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackRubberTest, "OSDS.Gameplay.TrackRubber.WhereTyresWork",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsTrackRubberTest::RunTest(const FString&)
{
	FOsdsLineCar Car;
	Car.GripG = 0.9;
	FOsdsRacingLine Line;
	if (!TestTrue(TEXT("builds"), Line.Build(RubberStadium(40.0), 12.0, FVector2d(0.0, -40.0), FVector2d(1.0, 0.0), Car))) return true;
	TArray<double> Rubber;
	OsdsTrackRubber::Along(Line, Line.Speed, Car.GripG, Rubber);
	if (!TestEqual(TEXT("one value a line point"), Rubber.Num(), Line.Line.Num())) return true;
	double Max = 0.0, Straight = 1.0, Bend = 0.0;
	for (int32 i = 0; i < Rubber.Num(); ++i)
	{
		Max = FMath::Max(Max, Rubber[i]);
		TestTrue(TEXT("between 0 and 1"), Rubber[i] >= 0.0 && Rubber[i] <= 1.0 + 1e-9);
		// Mid-straight (|x| < 30 m, far from both bends) against mid-bend.
		const FVector2d P = Line.Line[i];
		if (FMath::Abs(P.X) < 30.0) Straight = FMath::Min(Straight, Rubber[i]);
		if (P.X > 130.0) Bend = FMath::Max(Bend, Rubber[i]);
	}
	TestTrue(TEXT("the most is 1"), FMath::IsNearlyEqual(Max, 1.0, 1e-6));
	TestTrue(FString::Printf(TEXT("more in the bend (%.2f) than mid-straight (%.2f)"), Bend, Straight), Bend > Straight + 0.2);
	TestTrue(TEXT("on the line, all of it"), FMath::IsNearlyEqual(OsdsTrackRubber::Across(0.0), 1.0));
	TestTrue(TEXT("a car's width off, little"), OsdsTrackRubber::Across(3.0) < 0.1);
	// Marbles only outside a corner exit: a left-hander's outside is to the right (negative offset).
	double Outside = 0.0, Inside = 0.0;
	for (int32 i = 0; i < Rubber.Num(); ++i)
	{
		Outside = FMath::Max(Outside, OsdsTrackRubber::Marbles(Line, Rubber, i, -OsdsTrackRubber::MarbleOffsetM));
		Inside = FMath::Max(Inside, OsdsTrackRubber::Marbles(Line, Rubber, i, OsdsTrackRubber::MarbleOffsetM));
	}
	TestTrue(FString::Printf(TEXT("marbles outside the exits (%.2f), none inside (%.2f)"), Outside, Inside), Outside > 0.2 && Inside < 0.01);
	return true;
}

#endif

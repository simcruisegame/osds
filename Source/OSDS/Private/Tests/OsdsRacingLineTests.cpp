// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsRacingLine.h"
#include "Vehicle/CarDefinition.h"
#include "World/OsdsTracks.h"

namespace
{
	constexpr EAutomationTestFlags LineTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/** A stadium: two 200 m straights joined by half circles of radius R, counter-clockwise, start mid-way along the bottom straight. */
	TArray<FVector2d> Stadium(double R)
	{
		TArray<FVector2d> P;
		for (double x = -100.0; x < 100.0; x += 5.0) P.Add(FVector2d(x, -R));
		for (int32 k = 0; k < 36; ++k) { const double a = -UE_DOUBLE_HALF_PI + UE_DOUBLE_PI * k / 36.0; P.Add(FVector2d(100.0 + R * FMath::Cos(a), R * FMath::Sin(a))); }
		for (double x = 100.0; x > -100.0; x -= 5.0) P.Add(FVector2d(x, R));
		for (int32 k = 0; k < 36; ++k) { const double a = UE_DOUBLE_HALF_PI + UE_DOUBLE_PI * k / 36.0; P.Add(FVector2d(-100.0 + R * FMath::Cos(a), R * FMath::Sin(a))); }
		return P;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRacingLineStadiumTest, "OSDS.Gameplay.RacingLine.Stadium", LineTestFlags)
bool FOsdsRacingLineStadiumTest::RunTest(const FString&)
{
	const double R = 40.0, W = 12.0;
	FOsdsLineCar Car;
	Car.GripG = 0.9;
	FOsdsRacingLine Line;
	TestTrue(TEXT("builds"), Line.Build(Stadium(R), W, FVector2d(0.0, -R), FVector2d(1.0, 0.0), Car));
	if (!Line.IsValid()) return false;

	// Point 0 is at the start, and the line runs the given way.
	TestTrue(TEXT("starts at the start"), FVector2d::Distance(Line.Centre[0], FVector2d(0.0, -R)) < 5.0);
	TestTrue(TEXT("runs east first"), Line.Centre[1].X > Line.Centre[0].X);
	const double Expect = 400.0 + UE_DOUBLE_TWO_PI * R;
	TestTrue(FString::Printf(TEXT("centre length about %.0f m"), Expect), FMath::Abs(Line.LengthM - Expect) < 60.0);

	// Inside the paved width (half width less the car's margin), everywhere.
	double Worst = 0.0;
	for (const double O : Line.Offset) Worst = FMath::Max(Worst, FMath::Abs(O));
	TestTrue(FString::Printf(TEXT("line inside the edges (worst offset %.2f m)"), Worst), Worst <= 0.5 * W - 1.39);

	// Two corners, both left-handers, slower than the straights, at the grip limit of their radius.
	TestEqual(TEXT("two corners"), Line.Corners.Num(), 2);
	for (const FOsdsLineCorner& C : Line.Corners)
	{
		const double Lo = FMath::Sqrt(0.9 * 9.80665 * (R - 0.5 * W)), Hi = FMath::Sqrt(0.9 * 9.80665 * (R + 0.5 * W));
		TestTrue(FString::Printf(TEXT("T%d apex %.1f m/s within the grip limit of the corridor (%.1f-%.1f)"), C.Number, C.ApexSpeedMps, Lo, Hi),
			C.ApexSpeedMps >= Lo - 0.5 && C.ApexSpeedMps <= Hi + 0.5);
		TestEqual(FString::Printf(TEXT("T%d turns left"), C.Number), C.Direction, 1);
		TestTrue(FString::Printf(TEXT("T%d braking (%.0f) comes before the apex (%.0f)"), C.Number, C.BrakeS, C.ApexS),
			Line.Ahead(C.BrakeS, C.ApexS) > 10.0 && Line.Ahead(C.BrakeS, C.ApexS) < 200.0);
		TestTrue(FString::Printf(TEXT("T%d entry %.1f m/s faster than the apex"), C.Number, C.EntrySpeedMps), C.EntrySpeedMps > C.ApexSpeedMps + 3.0);
		TestTrue(FString::Printf(TEXT("T%d turns %.0f degrees (a half circle)"), C.Number, C.AngleDeg), C.AngleDeg > 140.0 && C.AngleDeg < 220.0);
	}
	// The first corner is the far end of the first straight.
	if (Line.Corners.Num() == 2)
	{
		TestTrue(TEXT("T1 at the east end"), Line.Line[Line.Nearest(FVector2d(140.0, 0.0))].X > 100.0 && Line.Corners[0].ApexS < Line.Corners[1].ApexS);
	}

	// The straights: faster than the corners, never faster than the car's top speed.
	const int32 Mid = Line.Nearest(FVector2d(0.0, R));
	TestTrue(FString::Printf(TEXT("back straight %.1f m/s faster than T1"), Line.Speed[Mid]), Line.Corners.Num() > 0 && Line.Speed[Mid] > Line.Corners[0].ApexSpeedMps + 5.0);
	for (const double V : Line.Speed) if (V > Car.TopSpeedMps + 1e-6) { AddError(TEXT("faster than the top speed")); break; }

	// The lap's time: between the whole lap at the top speed and at the corner speed.
	const double Lap = Line.LapTimeS();
	TestTrue(FString::Printf(TEXT("lap %.1f s"), Lap), Lap > Line.LengthM / Car.TopSpeedMps && Lap < Line.LengthM / FMath::Sqrt(0.9 * 9.80665 * (R - 0.5 * W)));
	// A point beside the line projects to its distance along it.
	const double At = Line.ProjectS(Line.Line[10] + 0.5 * (Line.Line[11] - Line.Line[10]) + Line.Left[10] * 2.0, 10);
	TestTrue(FString::Printf(TEXT("projected %.2f m between points 10 and 11"), At), At > Line.S[10] && At < Line.S[11]);

	// Distance round the lap wraps.
	TestTrue(TEXT("ahead wraps"), FMath::IsNearlyEqual(Line.Ahead(Line.LengthM - 10.0, 5.0), 15.0, 1e-6));
	const FOsdsLineCorner* Next = Line.NextCorner(Line.LengthM - 1.0);
	TestTrue(TEXT("next corner after the end of the lap is T1"), Next && Next->Number == 1);

	// Reversed start direction: the line runs the other way round.
	FOsdsRacingLine Back;
	Back.Build(Stadium(R), W, FVector2d(0.0, -R), FVector2d(-1.0, 0.0), Car);
	TestTrue(TEXT("reversed runs west first"), Back.IsValid() && Back.Centre[1].X < Back.Centre[0].X);
	FString BackTurns;
	for (const FOsdsLineCorner& C : Back.Corners) BackTurns += FString::Printf(TEXT(" T%d dir %d at %.0f m, %.1f m/s;"), C.Number, C.Direction, C.ApexS, C.ApexSpeedMps);
	TestTrue(FString::Printf(TEXT("reversed: two right-handers (%d:%s)"), Back.Corners.Num(), *BackTurns), Back.Corners.Num() == 2 && Back.Corners[0].Direction == -1 && Back.Corners[1].Direction == -1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRacingLineCarTest, "OSDS.Gameplay.RacingLine.Car", LineTestFlags)
bool FOsdsRacingLineCarTest::RunTest(const FString&)
{
	// The default car data is the 2001 Miata: about 105 kW at the crank, a published top speed near 200 km/h.
	const FOsdsLineCar Car = FOsdsLineCar::FromCar(FOsdsCarDefinition());
	TestTrue(FString::Printf(TEXT("wheel power %.0f kW"), Car.WheelPowerW / 1000.0), Car.WheelPowerW > 60000.0 && Car.WheelPowerW < 110000.0);
	TestTrue(FString::Printf(TEXT("top speed %.1f m/s"), Car.TopSpeedMps), Car.TopSpeedMps > 48.0 && Car.TopSpeedMps < 62.0);
	TestTrue(FString::Printf(TEXT("grip %.2f g"), Car.GripG), Car.GripG > 0.8 && Car.GripG < 1.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRacingLineTracksTest, "OSDS.Gameplay.RacingLine.Tracks", LineTestFlags)
bool FOsdsRacingLineTracksTest::RunTest(const FString&)
{
	// Every track with a course: a line inside its width, and for a road course its corners and a lap at a
	// believable pace for the default car (a 2001 Miata: about 20 to 40 m/s on average, estimate).
	const FOsdsLineCar Car = FOsdsLineCar::FromCar(FOsdsCarDefinition());
	int32 Built = 0;
	for (const FOsdsTrack& T : OsdsTracks::All())
	{
		if (T.CourseLonLat.Num() < 8 || !T.bHasBearing) continue;
		const double Kx = 111320.0 * FMath::Cos(FMath::DegreesToRadians(T.StartLat)), Ky = 110574.0;
		TArray<FVector2d> Loop;
		for (const FVector2d& LL : T.CourseLonLat) Loop.Add(FVector2d((LL.X - T.StartLon) * Kx, (LL.Y - T.StartLat) * Ky));
		const double B = FMath::DegreesToRadians(T.BearingDeg);
		FOsdsRacingLine Line;
		if (!TestTrue(FString::Printf(TEXT("%s: builds"), *T.Id), Line.Build(Loop, T.WidthM, FVector2d::ZeroVector, FVector2d(FMath::Sin(B), FMath::Cos(B)), Car))) continue;
		++Built;
		const double Lap = Line.LapTimeS();
		FString Turns;
		for (const FOsdsLineCorner& C : Line.Corners) Turns += FString::Printf(TEXT(" T%d %s %.0f deg %.0f mph;"), C.Number, C.Direction > 0 ? TEXT("L") : TEXT("R"), C.AngleDeg, C.ApexSpeedMps * 2.23694);
		AddInfo(FString::Printf(TEXT("%s: %.0f m, %d corners, lap %d:%04.1f, top %.0f mph.%s"), *T.Id, Line.LengthM, Line.Corners.Num(),
			FMath::FloorToInt(Lap / 60.0), FMath::Fmod(Lap, 60.0), FMath::Max(Line.Speed) * 2.23694, *Turns));
		TestTrue(FString::Printf(TEXT("%s: starts at its line"), *T.Id), Line.Centre[0].Size() < 30.0);
		// A short oval's two ends both slow the car (Bristol, Martinsville, Richmond).
		if (T.Kind == EOsdsTrackKind::Oval && T.LengthMi < 1.0) TestTrue(FString::Printf(TEXT("%s: both ends (%d corners)"), *T.Id, Line.Corners.Num()), Line.Corners.Num() >= 2);
		if (T.Kind == EOsdsTrackKind::Road)
		{
			TestTrue(FString::Printf(TEXT("%s: %d corners"), *T.Id, Line.Corners.Num()), Line.Corners.Num() >= 5);
			const double Mean = Line.LengthM / FMath::Max(Lap, 1.0);
			TestTrue(FString::Printf(TEXT("%s: average %.1f m/s"), *T.Id, Mean), Mean > 20.0 && Mean < 40.0);
		}
	}
	TestTrue(FString::Printf(TEXT("%d lines (22 ovals and 11 road courses)"), Built), Built >= 33);
	return true;
}

#endif

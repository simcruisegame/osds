// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsRacingLine.h"
#include "Tests/RealLaps.h"
#include "Tests/VehicleBenchWorld.h"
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
		// The centre stays on the mapped course, where the road and its walls are drawn. A spline through
		// Daytona's 976 m back straight swung 4.8 m out and put the outside grid row in the wall.
		double Off = 0.0;
		for (const FVector2d& C : Line.Centre)
		{
			double Near = TNumericLimits<double>::Max();
			for (int32 i = 0; i < Loop.Num(); ++i)
			{
				const FVector2d A = Loop[i], AB = Loop[(i + 1) % Loop.Num()] - A;
				const double U = FMath::Clamp(FVector2d::DotProduct(C - A, AB) / FMath::Max(AB.SizeSquared(), 1.0e-9), 0.0, 1.0);
				Near = FMath::Min(Near, FVector2d::Distance(C, A + AB * U));
			}
			Off = FMath::Max(Off, Near);
		}
		TestTrue(FString::Printf(TEXT("%s: the centre is %.1f m off the mapped course at most"), *T.Id, Off), Off <= 1.05);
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

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRacingLineBankTest, "OSDS.Gameplay.RacingLine.BankAndSlope", LineTestFlags)
bool FOsdsRacingLineBankTest::RunTest(const FString&)
{
	// A stadium with 300 m ends banked 31 degrees: Daytona's turns (31 degrees, 1000 ft = 305 m radius, the
	// track's media guide in data/tracks/tracks.json). A car with power to spare, so grip sets the corner speed.
	const double R = 300.0, W = 12.0, Bank = FMath::DegreesToRadians(31.0), Mu = 0.9, G0 = 9.80665;
	FOsdsLineCar Car;
	Car.GripG = Mu;
	Car.WheelPowerW = 600000.0;
	Car.TopSpeedMps = 150.0;
	FOsdsLineSurface Banked, Level;
	Banked.At = [Bank](const FVector2d&, const FVector2d&, double& B, double& Z) { B = Bank; Z = 0.0; return true; };
	Level.At = [](const FVector2d&, const FVector2d&, double& B, double& Z) { B = 0.0; Z = 0.0; return true; };
	FOsdsRacingLine Flat, OnLevel, OnBank;
	const TArray<FVector2d> Loop = Stadium(R);
	TestTrue(TEXT("flat builds"), Flat.Build(Loop, W, FVector2d(0.0, -R), FVector2d(1.0, 0.0), Car));
	TestTrue(TEXT("level road builds"), OnLevel.Build(Loop, W, FVector2d(0.0, -R), FVector2d(1.0, 0.0), Car, &Level));
	TestTrue(TEXT("banked builds"), OnBank.Build(Loop, W, FVector2d(0.0, -R), FVector2d(1.0, 0.0), Car, &Banked));
	if (!Flat.IsValid() || !OnLevel.IsValid() || !OnBank.IsValid() || Flat.Speed.Num() != OnBank.Speed.Num() || Flat.Speed.Num() != OnLevel.Speed.Num()) return false;

	// A level road with heights changes nothing (within 1 %).
	double WorstLevel = 0.0;
	for (int32 i = 0; i < Flat.Speed.Num(); ++i) WorstLevel = FMath::Max(WorstLevel, FMath::Abs(OnLevel.Speed[i] / Flat.Speed[i] - 1.0));
	TestTrue(FString::Printf(TEXT("level road: plan as the flat plan (worst %.3f %%)"), WorstLevel * 100.0), WorstLevel < 0.01);

	// In the turns: the flat plan holds sqrt(mu g r); the banked plan holds the banked-turn speed,
	// v^2 = g r (sin B + mu cos B) / (cos B - mu sin B), for the radius of the line there.
	int32 Tightest = 0;
	for (int32 i = 0; i < Flat.Kappa.Num(); ++i) if (Flat.Kappa[i] > Flat.Kappa[Tightest]) Tightest = i;
	const double Radius = 1.0 / Flat.Kappa[Tightest];
	TestTrue(FString::Printf(TEXT("the line's tightest radius %.0f m is the turn's"), Radius), Radius > R - W && Radius < R + 2.0 * W);
	const double FlatV = FMath::Sqrt(Mu * G0 * Radius);
	const double BankV = FMath::Sqrt(G0 * Radius * (FMath::Sin(Bank) + Mu * FMath::Cos(Bank)) / (FMath::Cos(Bank) - Mu * FMath::Sin(Bank)));
	TestTrue(FString::Printf(TEXT("flat: %.1f m/s at the tightest point, formula %.1f"), Flat.Speed[Tightest], FlatV), FMath::Abs(Flat.Speed[Tightest] / FlatV - 1.0) < 0.01);
	TestTrue(FString::Printf(TEXT("banked 31 deg: grip limit %.1f m/s at the tightest point, formula %.1f"), OnBank.GripLimitSpeed(Mu, Tightest), BankV),
		FMath::Abs(OnBank.GripLimitSpeed(Mu, Tightest) / BankV - 1.0) < 0.01);
	// The plan is under that limit there: with the grip nearly all used by the turn, little is left to
	// gain speed on the way in.
	TestTrue(FString::Printf(TEXT("banked 31 deg: plan %.1f m/s, not over the limit %.1f"), OnBank.Speed[Tightest], BankV), OnBank.Speed[Tightest] <= BankV * 1.001);
	TestTrue(FString::Printf(TEXT("banked faster than flat (%.1f > %.1f m/s)"), OnBank.Speed[Tightest], Flat.Speed[Tightest]), OnBank.Speed[Tightest] > 1.5 * Flat.Speed[Tightest]);
	// At that speed the tyres are at their limit and carry more than the car's weight.
	TestTrue(TEXT("grip all used at the limit"), FMath::Abs(OnBank.GripUse(Mu, Tightest, BankV) - 1.0) < 0.01);
	TestTrue(TEXT("the banking presses the car down"), OnBank.NormalAccel(Tightest, BankV) > 1.5 * G0);
	TestTrue(FString::Printf(TEXT("banked lap %.1f s quicker than flat %.1f s"), OnBank.LapTimeS(), Flat.LapTimeS()), OnBank.LapTimeS() < Flat.LapTimeS());

	// A hill: the road climbs 6 % along the bottom straight and falls along the top one. Part way up, where
	// the car is still gaining speed, it is slower than on the flat.
	FOsdsLineSurface Hill;
	Hill.At = [](const FVector2d& P, const FVector2d&, double& B, double& Z) { B = 0.0; Z = 0.06 * FMath::Clamp(P.X, -100.0, 100.0); return true; };
	FOsdsLineCar Small;   // the default street car
	FOsdsRacingLine FlatSmall, OnHill;
	TestTrue(TEXT("hill builds"), FlatSmall.Build(Stadium(40.0), W, FVector2d(-90.0, -40.0), FVector2d(1.0, 0.0), Small)
		&& OnHill.Build(Stadium(40.0), W, FVector2d(-90.0, -40.0), FVector2d(1.0, 0.0), Small, &Hill));
	if (FlatSmall.IsValid() && OnHill.IsValid())
	{
		const int32 A = FlatSmall.Nearest(FVector2d(30.0, -40.0)), B2 = OnHill.Nearest(FVector2d(30.0, -40.0));
		TestTrue(FString::Printf(TEXT("uphill %.1f m/s, flat %.1f m/s part way up the climb"), OnHill.Speed[B2], FlatSmall.Speed[A]), OnHill.Speed[B2] < FlatSmall.Speed[A] - 0.3);
	}

	// The track data: Daytona's line is banked toward the inside of its turns, about 31 degrees at most,
	// and its plan is quicker than on a flat road.
	for (const FOsdsTrack& T : OsdsTracks::All())
	{
		if (T.Id != TEXT("daytona")) continue;
		const double Kx = 111320.0 * FMath::Cos(FMath::DegreesToRadians(T.StartLat)), Ky = 110574.0;
		TArray<FVector2d> Course;
		for (const FVector2d& LL : T.CourseLonLat) Course.Add(FVector2d((LL.X - T.StartLon) * Kx, (LL.Y - T.StartLat) * Ky));
		const double Bear = FMath::DegreesToRadians(T.BearingDeg);
		const FVector2d Dir(FMath::Sin(Bear), FMath::Cos(Bear));
		FOsdsLineSurface Road;
		if (!TestTrue(TEXT("daytona: has a banked road in the data"), FOsdsLineSurface::ForTrack(T, Road))) break;
		const FOsdsLineCar Miata = FOsdsLineCar::FromCar(FOsdsCarDefinition());
		FOsdsRacingLine DFlat, DBank;
		if (!TestTrue(TEXT("daytona: builds"), DFlat.Build(Course, T.WidthM, FVector2d::ZeroVector, Dir, Miata) && DBank.Build(Course, T.WidthM, FVector2d::ZeroVector, Dir, Miata, &Road))) break;
		if (!TestEqual(TEXT("daytona: a bank at every point"), DBank.BankRad.Num(), DBank.Kappa.Num())) break;
		double Most = 0.0, Inward = 0.0, Turned = 0.0, MaxGrade = 0.0;
		for (int32 i = 0; i < DBank.Kappa.Num(); ++i)
		{
			const double Toward = DBank.BankRad[i] * (DBank.Kappa[i] >= 0.0 ? 1.0 : -1.0);
			Most = FMath::Max(Most, FMath::RadiansToDegrees(Toward));
			if (FMath::Abs(DBank.Kappa[i]) > 1.0 / 600.0) { Turned += 1.0; if (Toward > FMath::DegreesToRadians(10.0)) Inward += 1.0; }
			if (DBank.GradeRad.IsValidIndex(i)) MaxGrade = FMath::Max(MaxGrade, FMath::Abs(FMath::RadiansToDegrees(DBank.GradeRad[i])));
		}
		TestTrue(FString::Printf(TEXT("daytona: steepest bank toward the inside %.1f deg (31 published)"), Most), Most > 26.0 && Most < 33.0);
		TestTrue(FString::Printf(TEXT("daytona: %.0f of %.0f turning points banked toward the inside"), Inward, Turned), Turned > 10.0 && Inward > 0.8 * Turned);
		TestTrue(FString::Printf(TEXT("daytona: slopes along the line stay small (%.1f deg at most)"), MaxGrade), MaxGrade < 6.0);
		TestTrue(FString::Printf(TEXT("daytona: banked lap %.1f s, flat %.1f s"), DBank.LapTimeS(), DFlat.LapTimeS()), DBank.LapTimeS() <= DFlat.LapTimeS());
		AddInfo(FString::Printf(TEXT("daytona: banked lap %.1f s, flat lap %.1f s, slowest %.1f against %.1f m/s"), DBank.LapTimeS(), DFlat.LapTimeS(), FMath::Min(DBank.Speed), FMath::Min(DFlat.Speed)));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRacingLineRealLapsTest, "OSDS.Gameplay.RacingLine.RealLaps", LineTestFlags)
bool FOsdsRacingLineRealLapsTest::RunTest(const FString&)
{
	// The plan's lap against published ones (RealLaps.h). The plan is the car's own tyres, downforce, brakes and power: one
	// rule for every car and track, so a miss here is the car file's, the map's or the rule's, never to be tuned away.
	for (const FOsdsRealLap& Real : OsdsRealLaps())
	{
		const FOsdsTrack* T = OsdsTracks::All().FindByPredicate([&Real](const FOsdsTrack& X) { return X.Id == Real.Track; });
		FOsdsCarDefinition Car;
		TArray<FVector2d> Loop;
		FVector2d Dir;
		if (!TestNotNull(Real.Track, T) || !OsdsLoadBenchCar(*this, Real.Car, Car) || !TestTrue(TEXT("a course"), OsdsCourseM(*T, Loop, Dir))) continue;
		OsdsQualifyingFuel(Car);
		FOsdsLineSurface Road;
		const bool bRoad = FOsdsLineSurface::ForTrack(*T, Road);
		const double Start = FPlatformTime::Seconds();
		const FOsdsLineCar LineCar = FOsdsLineCar::FromCar(Car);
		const double CarMs = 1000.0 * (FPlatformTime::Seconds() - Start);
		FOsdsRacingLine Line;
		if (!TestTrue(TEXT("a line"), Line.Build(Loop, T->WidthM, FVector2d::ZeroVector, Dir, LineCar, bRoad ? &Road : nullptr))) continue;
		TArray<double> Again;
		const double PlanFrom = FPlatformTime::Seconds();
		Line.PlanSpeed(LineCar, Again);
		const double PlanMs = 1000.0 * (FPlatformTime::Seconds() - PlanFrom);
		const double Lap = Line.LapTimeS(), Off = Lap / Real.RealS - 1.0;
		AddInfo(FString::Printf(TEXT("REALLAP %s %s: plan %.2f s, published %.2f s (%+.1f %%), side %.2f g, brakes %.2f g, %.0f kW, top %.0f km/h; car data %.1f ms, plan %.1f ms. %s"),
			Real.Track, Real.Car, Lap, Real.RealS, 100.0 * Off, LineCar.GripG, LineCar.BrakeG, LineCar.WheelPowerW / 1000.0, FMath::Max(Line.Speed) * 3.6, CarMs, PlanMs, Real.Source));
		const FString What = FString::Printf(TEXT("%s %s: plan %.1f s within %.0f %% of %.1f s"), Real.Track, Real.Car, Lap, 100.0 * Real.Within, Real.RealS);
		if (FMath::Abs(Off) > Real.Within && FMath::Abs(Off) <= Real.KnownMiss) AddWarning(FString::Printf(TEXT("GOAL NOT MET (#282, known): %s, it is %+.1f %%"), *What, 100.0 * Off));
		else TestTrue(What, FMath::Abs(Off) <= Real.Within);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRacingLineCarDataTest, "OSDS.Gameplay.RacingLine.CarDataGrip", LineTestFlags)
bool FOsdsRacingLineCarDataTest::RunTest(const FString&)
{
	// The plan's grip against the full simulation's own runs (lateral g at a speed: the CarTrack skidpad on 300 ft, about
	// 25 m/s, and the HighSpeed ramps; bench logs of 2026-12-21).
	struct FRun { const TCHAR* Car; double Mph, BenchG; };
	for (const FRun& Run : { FRun{ TEXT("nb2001"), 44.0, 0.904 }, FRun{ TEXT("meridian_z"), 47.0, 1.039 }, FRun{ TEXT("porsche992"), 48.0, 1.078 },
		FRun{ TEXT("nextgenstock"), 55.0, 1.41 }, FRun{ TEXT("nextgenstock"), 149.0, 1.76 }, FRun{ TEXT("gt1"), 149.0, 1.99 }, FRun{ TEXT("prototype"), 148.0, 2.46 },
		FRun{ TEXT("ovalcar"), 149.0, 3.31 }, FRun{ TEXT("formulacar"), 59.0, 1.531 }, FRun{ TEXT("formulacar"), 100.0, 2.49 }, FRun{ TEXT("formulacar"), 149.0, 3.48 }, FRun{ TEXT("formulacar"), 190.0, 4.41 } })
	{
		FOsdsCarDefinition Def;
		if (!OsdsLoadBenchCar(*this, Run.Car, Def)) continue;
		const FOsdsLineCar Car = FOsdsLineCar::FromCar(Def);
		if (!TestTrue(FString::Printf(TEXT("%s: planned from its own tyres"), Run.Car), Car.Grip.IsValid())) continue;
		const double PlanG = Car.SideHold(Run.Mph * 0.44704, 9.80665) / 9.80665;
		AddInfo(FString::Printf(TEXT("%s at %.0f mph: plan %.2f g, bench %.2f g"), Run.Car, Run.Mph, PlanG, Run.BenchG));
		TestTrue(FString::Printf(TEXT("%s at %.0f mph: plan %.2f g within 18 %% of the bench's %.2f g"), Run.Car, Run.Mph, PlanG, Run.BenchG), FMath::Abs(PlanG / Run.BenchG - 1.0) < 0.18);
	}
	FOsdsCarDefinition Formula, Miata;
	if (!OsdsLoadBenchCar(*this, TEXT("formulacar"), Formula) || !OsdsLoadBenchCar(*this, TEXT("nb2001"), Miata)) return false;
	const FOsdsLineCar Winged = FOsdsLineCar::FromCar(Formula), Plain = FOsdsLineCar::FromCar(Miata);
	constexpr double G0 = 9.80665;
	TestTrue(TEXT("downforce: twice the grip at 80 m/s and more"), Winged.SideHold(80.0, G0) > 2.0 * Winged.SideHold(10.0, G0));
	TestTrue(TEXT("and the brakes too"), Winged.StopHold(80.0, G0) > 1.8 * Winged.StopHold(10.0, G0));
	TestTrue(TEXT("a car without wings holds the same at any speed"), FMath::IsNearlyEqual(Plain.SideHold(50.0, G0), Plain.SideHold(5.0, G0), 1.0e-6));
	TestTrue(TEXT("twice the load, less than twice the grip"), Plain.SideHold(20.0, 2.0 * G0) < 1.98 * Plain.SideHold(20.0, G0) && Plain.SideHold(20.0, 2.0 * G0) > 1.4 * Plain.SideHold(20.0, G0));
	// 4.5: the plan loses what the tyres lose on wet track asphalt, more with speed (before: 30 % at any speed).
	const FOsdsLineCar Rain = Plain.InRain(1.0);
	const double At60 = Rain.WetHold(60.0 / 3.6), At200 = Rain.WetHold(200.0 / 3.6);
	AddInfo(FString::Printf(TEXT("WETPLAN grip left on a soaked track: %.2f at 60 km/h, %.2f at 120, %.2f at 200"), At60, Rain.WetHold(120.0 / 3.6), At200));
	TestTrue(TEXT("rain takes from all of it"), FMath::IsNearlyEqual(Rain.SideHold(30.0, G0), Rain.WetHold(30.0) * Plain.SideHold(30.0, G0), 1.0e-6) && Rain.StopHold(30.0, G0) < 0.9 * Plain.StopHold(30.0, G0));
	TestTrue(TEXT("and more at speed"), At200 < At60 - 0.1 && At200 >= 0.1 && At60 < 0.95);
	TestTrue(TEXT("a damp track is between"), Plain.InRain(0.5).WetHold(40.0) > Rain.WetHold(40.0) && Plain.InRain(0.5).WetHold(40.0) < 1.0);
	TestTrue(TEXT("the Formula car's brakes can lock its wheels at low speed, not at 90 m/s"), Winged.PedalG * G0 > Winged.StopHold(20.0, G0) && Winged.PedalG > 3.0);
	// A car made by hand (no data) plans as it always did: the grip figure times the load.
	FOsdsLineCar Hand;
	TestTrue(TEXT("a plain figure stays one"), FMath::IsNearlyEqual(Hand.SideHold(60.0, 2.0 * G0), 0.9 * 2.0 * G0, 1.0e-9));
	return true;
}

#endif

// Copyright OSDS contributors. All Rights Reserved.

#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsRaceDriver.h"
#include "Gameplay/OsdsRaceRules.h"
#include "Gameplay/OsdsRaceSubsystem.h"
#include "Tests/RealLaps.h"
#include "Tests/VehicleBenchWorld.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/OsdsTyreHeat.h"
#include "World/OsdsTracks.h"

namespace
{
	constexpr EAutomationTestFlags DriverTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/**
	 * A plain car for the driver to drive: a bicycle model with the car's power, drag, brakes and a grip
	 * limit (past it the car runs wide: its path bends no tighter than the grip allows). Not the game's
	 * physics: only enough to show the driver steers, brakes and laps.
	 */
	struct FBenchCar
	{
		FVector2d P;
		double Heading = 0.0;
		double V = 0.0;
		double SteerRad = 0.0;

		void Step(const FOsdsRaceDriverControls& C, const FOsdsLineCar& Car, double Wheelbase, double MaxSteer, double Dt)
		{
			SteerRad = -C.RackRad;
			const double Drive = C.Throttle * FMath::Min(Car.WheelPowerW / FMath::Max(V, 3.0), Car.GripG * Car.MassKg * 9.80665);
			const double Drag = 0.5 * 1.2 * Car.DragAreaM2 * V * V + 0.015 * Car.MassKg * 9.80665;
			const double BrakeF = C.Brake * Car.BrakeG * Car.MassKg * 9.80665;
			V = FMath::Max(0.0, V + (Drive - Drag - (V > 0.1 ? BrakeF : 0.0)) / Car.MassKg * Dt);
			double Kappa = FMath::Tan(SteerRad) / Wheelbase;
			const double MaxKappa = Car.GripG * 9.80665 / FMath::Max(V * V, 1.0);
			Kappa = FMath::Clamp(Kappa, -MaxKappa, MaxKappa);
			Heading += Kappa * V * Dt;
			P += FVector2d(FMath::Cos(Heading), FMath::Sin(Heading)) * V * Dt;
		}
	};

	/** Drives a car from the line's start for up to MaxS seconds: returns the time of the first full lap (0 none) and the worst miss of the line. */
	FString OutWorstWhere;
	double DriveLap(const FOsdsRacingLine& Line, const FOsdsLineCar& Car, int32 Level, double& OutWorstM, double MaxS = 600.0)
	{
		const double Wheelbase = 2.27, MaxSteer = 0.6;
		FOsdsRaceDriver Driver;
		Driver.Init(&Line, Car, FOsdsRaceSkill::ForLevel(Level), Wheelbase, MaxSteer, 7);
		FBenchCar B;
		B.P = Line.Line[0];
		const FVector2d D0 = Line.Line[1] - Line.Line[0];
		B.Heading = FMath::Atan2(D0.Y, D0.X);
		const double Dt = 1.0 / 60.0;
		double Travelled = 0.0, Worst = 0.0;
		int32 Hint = INDEX_NONE;
		for (double T = 0.0; T < MaxS; T += Dt)
		{
			FOsdsRaceDriverView View;
			View.PosM = B.P;
			View.Forward = FVector2d(FMath::Cos(B.Heading), FMath::Sin(B.Heading));
			View.SpeedMps = B.V;
			View.VelocityDir = View.Forward;
			const FOsdsRaceDriverControls C = Driver.Drive(View, Dt);
			B.Step(C, Car, Wheelbase, MaxSteer, Dt);
			Travelled += B.V * Dt;
			const int32 At = Line.Nearest(B.P, Hint);
			Hint = At;
			const double Miss = FVector2d::Distance(B.P, Line.Line[At]);
			if (Miss > Worst)
			{
				Worst = Miss;
				OutWorstWhere = FString::Printf(TEXT("at %.0f m, %.1f s, %.1f m/s, target %.1f, plan %.1f, kappa %.4f"), Line.S[At], T, B.V, Driver.GetTargetMps(), Driver.GetPlan()[At], Line.Kappa[At]);
			}
			if (Travelled > Line.LengthM)
			{
				OutWorstM = Worst;
				return T;
			}
		}
		OutWorstM = Worst;
		return 0.0;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceDriverStadiumTest, "OSDS.Gameplay.RaceDriver.Stadium", DriverTestFlags)
bool FOsdsRaceDriverStadiumTest::RunTest(const FString&)
{
	TArray<FVector2d> P;
	const double R = 40.0;
	for (double x = -100.0; x < 100.0; x += 5.0) P.Add(FVector2d(x, -R));
	for (int32 k = 0; k < 36; ++k) { const double a = -UE_DOUBLE_HALF_PI + UE_DOUBLE_PI * k / 36.0; P.Add(FVector2d(100.0 + R * FMath::Cos(a), R * FMath::Sin(a))); }
	for (double x = 100.0; x > -100.0; x -= 5.0) P.Add(FVector2d(x, R));
	for (int32 k = 0; k < 36; ++k) { const double a = UE_DOUBLE_HALF_PI + UE_DOUBLE_PI * k / 36.0; P.Add(FVector2d(-100.0 + R * FMath::Cos(a), R * FMath::Sin(a))); }
	const FOsdsLineCar Car = FOsdsLineCar::FromCar(FOsdsCarDefinition());
	FOsdsRacingLine Line;
	if (!TestTrue(TEXT("line"), Line.Build(P, 12.0, FVector2d(0.0, -R), FVector2d(1.0, 0.0), Car))) return false;

	// Every level laps, on the line (within the track's half width), the faster levels faster.
	double Last = TNumericLimits<double>::Max();
	for (int32 Level = 1; Level <= 5; ++Level)
	{
		double Worst = 0.0;
		const double Lap = DriveLap(Line, Car, Level, Worst);
		AddInfo(FString::Printf(TEXT("level %d (%s): lap %.2f s from a standing start, worst %.2f m off the line %s"), Level, FOsdsRaceSkill::Name(Level), Lap, Worst, *OutWorstWhere));
		TestTrue(FString::Printf(TEXT("level %d laps"), Level), Lap > 0.0);
		TestTrue(FString::Printf(TEXT("level %d stays on the track (%.2f m off the line)"), Level, Worst), Worst < 4.5);
		TestTrue(FString::Printf(TEXT("level %d (%.2f s) faster than level %d"), Level, Lap, Level - 1), Lap < Last);
		Last = Lap;
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceDriverTracksTest, "OSDS.Gameplay.RaceDriver.Tracks", DriverTestFlags)
bool FOsdsRaceDriverTracksTest::RunTest(const FString&)
{
	// The real courses: the top level laps each without leaving the track, near its plan.
	const FOsdsLineCar Car = FOsdsLineCar::FromCar(FOsdsCarDefinition());
	for (const TCHAR* Id : { TEXT("lagunaseca"), TEXT("watkinsglen"), TEXT("bristol"), TEXT("limerock") })
	{
		const FOsdsTrack* T = OsdsTracks::All().FindByPredicate([Id](const FOsdsTrack& X) { return X.Id == Id; });
		if (!TestNotNull(FString::Printf(TEXT("%s in the data"), Id), T) || T->CourseLonLat.Num() < 8) continue;
		const double Kx = 111320.0 * FMath::Cos(FMath::DegreesToRadians(T->StartLat)), Ky = 110574.0;
		TArray<FVector2d> Loop;
		for (const FVector2d& LL : T->CourseLonLat) Loop.Add(FVector2d((LL.X - T->StartLon) * Kx, (LL.Y - T->StartLat) * Ky));
		const double B = FMath::DegreesToRadians(T->BearingDeg);
		FOsdsRacingLine Line;
		if (!Line.Build(Loop, T->WidthM, FVector2d::ZeroVector, FVector2d(FMath::Sin(B), FMath::Cos(B)), Car)) continue;
		double Worst = 0.0;
		const double Lap = DriveLap(Line, Car, 5, Worst);
		AddInfo(FString::Printf(TEXT("%s: level 5 lap %.1f s from a standing start (plan %.1f s flying), worst %.2f m off the line %s"), Id, Lap, Line.LapTimeS(), Worst, *OutWorstWhere));
		TestTrue(FString::Printf(TEXT("%s: laps"), Id), Lap > 0.0);
		TestTrue(FString::Printf(TEXT("%s: on the track (%.2f m off the line, half width %.1f)"), Id, Worst, 0.5 * T->WidthM), Worst < 0.5 * T->WidthM);
		TestTrue(FString::Printf(TEXT("%s: within 15 %% of the plan"), Id), Lap > 0.0 && Lap < Line.LapTimeS() * 1.15);
	}
	return true;
}

/** Laps of a real course by a plain car that has the real one's grip tables and brakes. */
struct FHotBrakeLap
{
	double OverMps = 0.0, MissM = 0.0, Felt = 1.0;
	/** The brakes' lowest share, and the most they came back from it. Seconds with a wheel locked, and the longest lock. */
	double LowShare = 1.0, BackUp = 0.0, LockedS = 0.0, LongestLockS = 0.0;
	bool bLapped = false;
};

/** BrakeShare: the share of their torque the brakes give all the time; 0: by the game's own disc heat and fade, so it falls in a stop and comes back. */
static FHotBrakeLap DriveHotBrakes(const FOsdsRacingLine& Line, const FOsdsCarDefinition& Def, const FOsdsLineCar& Car, double BrakeShare, int32 Laps)
{
	constexpr double G = 9.80665, Dt = 1.0 / 60.0;
	FHotBrakeLap Out;
	FOsdsRaceDriver Driver;
	Driver.Init(&Line, Car, FOsdsRaceSkill::ForLevel(5), Def.WheelbaseM, FMath::DegreesToRadians(Def.ParkingRackAngleDeg), 5u);
	FVector2d P = Line.Line[0];
	const FVector2d D0 = Line.Line[1] - Line.Line[0];
	double Heading = FMath::Atan2(D0.Y, D0.X), V = 0.0, Travelled = 0.0, LockS = 0.0;
	const double WheelNm[2] = { Def.FrontBrakeTorqueNm, Def.RearBrakeTorqueNm };
	const double FrontPart = WheelNm[0] / FMath::Max(WheelNm[0] + WheelNm[1], 1.0);
	FOsdsWheelHeat Heat[2] = { OsdsTyreHeat::Warm(Def), OsdsTyreHeat::Warm(Def) };
	bool bLocked = false;
	int32 At = INDEX_NONE;
	for (double T = 0.0; T < 400.0 * Laps && !Out.bLapped && Out.MissM < 60.0; T += Dt)
	{
		FOsdsRaceDriverView View;
		View.PosM = P;
		View.Forward = View.VelocityDir = FVector2d(FMath::Cos(Heading), FMath::Sin(Heading));
		View.SpeedMps = V;
		View.bWheelLocked = bLocked;
		const FOsdsRaceDriverControls C = Driver.Drive(View, Dt);
		At = Line.Nearest(P, At);
		const double Press = Line.NormalAccel(At, V), Side = Car.SideHold(V, Press), Hold = Car.StopHold(V, Press);
		const double Go = C.Throttle * FMath::Min(Car.WheelPowerW / (FMath::Max(V, 3.0) * Car.MassKg), Car.GoHold(V, G));
		double Share[2] = { BrakeShare, BrakeShare };
		if (BrakeShare <= 0.0) for (int32 Axle = 0; Axle < 2; ++Axle) Share[Axle] = OsdsTyreHeat::BrakeFadeScale(Def, Heat[Axle].BrakeC);
		const double Both = FrontPart * Share[0] + (1.0 - FrontPart) * Share[1];
		Out.LowShare = FMath::Min(Out.LowShare, Both);
		Out.BackUp = FMath::Max(Out.BackUp, Both - Out.LowShare);
		// Without ABS the axle that has faded least locks once the pedal asks it for more than its tyres hold (StopHold has both
		// axles there at once), and slides for a tenth of a second at least, until the pedal is under what a sliding tyre holds.
		const double Pedal = C.Brake * Car.PedalG * G, Hardest = Pedal * FMath::Max(Share[0], Share[1]);
		bLocked = !Car.bAbs && V > 5.0 && (Hardest > Hold || (bLocked && (Hardest > 0.8 * Hold || LockS < 0.1 - 0.5 * Dt)));
		LockS = bLocked ? LockS + Dt : 0.0;
		Out.LockedS += bLocked ? Dt : 0.0;
		Out.LongestLockS = FMath::Max(Out.LongestLockS, LockS);
		// The tyres hold no more than they can, however hard the pedal; a locked wheel holds less and does not steer.
		const double Stop = V <= 0.1 ? 0.0 : bLocked ? 0.8 * Hold : FMath::Min(Pedal * Both, Hold);
		for (int32 Axle = 0; Axle < 2; ++Axle)
		{
			OsdsTyreHeat::FInput In;
			In.SpeedMps = V;
			In.bFront = Axle == 0;
			In.BrakePowerW = bLocked ? 0.0 : C.Brake * Share[Axle] * WheelNm[Axle] * V / FMath::Max(Def.TireFreeRadiusM(), 0.1);
			OsdsTyreHeat::Step(Heat[Axle], Def, In, Dt);
		}
		V = FMath::Max(0.0, V + Dt * (Go - Stop - 0.6 * Car.DragAreaM2 * V * V / Car.MassKg - 0.015 * G));
		const double Most = bLocked ? 0.0 : Side / FMath::Max(V * V, 1.0);
		Heading += FMath::Clamp(FMath::Tan(-C.RackRad) / Def.WheelbaseM, -Most, Most) * V * Dt;
		P += FVector2d(FMath::Cos(Heading), FMath::Sin(Heading)) * V * Dt;
		Travelled += V * Dt;
		At = Line.Nearest(P, At);
		Out.MissM = FMath::Max(Out.MissM, FVector2d::Distance(P, Line.Line[At]));
		Out.OverMps = FMath::Max(Out.OverMps, V - Driver.GetPlan()[At]);
		Out.bLapped = Travelled > Laps * Line.LengthM;
	}
	Out.Felt = Driver.GetBrakeFelt();
	return Out;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceDriverHotBrakesTest, "OSDS.Gameplay.RaceDriver.HotBrakes", DriverTestFlags)
bool FOsdsRaceDriverHotBrakesTest::RunTest(const FString&)
{
	// Brakes faded to 0.85 and 0.6 of their torque: the driver feels it, presses harder, brakes earlier and keeps to its plan
	// and its line. Before, it ran into the corners some 18 m/s (road car) and 23 m/s (formula car) too fast at 0.6.
	// Then two laps on the car's own discs, which fade in a stop and come back down the straight: a pedal still set for the
	// last corner's hot disc locks the wheels of a car without ABS (the stock car at COTA).
	IConsoleVariable* Feel = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Race.DriverFeel"));
	if (!TestNotNull(TEXT("osds.Race.DriverFeel"), Feel)) return false;
	const int32 Before = Feel->GetInt();
	ON_SCOPE_EXIT { Feel->Set(Before, ECVF_SetByCode); };
	const TCHAR* Pairs[][2] = { { TEXT("lagunaseca"), TEXT("meridian_z") }, { TEXT("cota"), TEXT("formulacar") }, { TEXT("cota"), TEXT("nextgenstock") } };
	for (const auto& Pair : Pairs)
	{
		const FOsdsTrack* Place = OsdsTracks::All().FindByPredicate([&Pair](const FOsdsTrack& X) { return X.Id == Pair[0]; });
		FOsdsCarDefinition Def;
		if (!TestNotNull(TEXT("the track"), Place) || !OsdsLoadBenchCar(*this, Pair[1], Def)) return false;
		OsdsQualifyingFuel(Def);
		TArray<FVector2d> Loop;
		FVector2d Dir;
		if (!TestTrue(TEXT("a course"), OsdsCourseM(*Place, Loop, Dir))) return false;
		const FOsdsLineCar Car = FOsdsLineCar::FromCar(Def);
		if (!TestTrue(TEXT("the car's own grip"), Car.Grip.IsValid())) return false;
		FOsdsLineSurface Surface;
		const bool bSurface = FOsdsLineSurface::ForTrack(*Place, Surface);
		FOsdsRacingLine Line;
		if (!TestTrue(TEXT("a line"), Line.Build(Loop, Place->WidthM, FVector2d::ZeroVector, Dir, Car, bSurface ? &Surface : nullptr))) return false;
		const bool bStock = FCString::Strcmp(Pair[1], TEXT("nextgenstock")) == 0;
		for (const double Share : { 1.0, 0.85, 0.6, 0.0 })
		{
			const bool bHeat = Share <= 0.0;
			const int32 Laps = bHeat ? 2 : 1;
			Feel->Set(0, ECVF_SetByCode);
			const FHotBrakeLap Old = DriveHotBrakes(Line, Def, Car, Share, Laps);
			Feel->Set(1, ECVF_SetByCode);
			const FHotBrakeLap Lap = DriveHotBrakes(Line, Def, Car, Share, Laps);
			const FString What = bHeat ? FString::Printf(TEXT("%s, its own discs"), Pair[1]) : FString::Printf(TEXT("%s, brakes at %.2f"), Pair[1], Share);
			AddInfo(FString::Printf(TEXT("RACEFEEL %s: %.1f m/s over the plan and %.1f m off the line at most, felt %.2f, brakes at %.2f at worst and %.2f back up, a wheel locked %.2f s in all, %.2f s at most; without the feel %.1f m/s, %.1f m, locked %.2f s"),
				*What, Lap.OverMps, Lap.MissM, Lap.Felt, Lap.LowShare, Lap.BackUp, Lap.LockedS, Lap.LongestLockS, Old.OverMps, Old.MissM, Old.LockedS));
			TestTrue(What + TEXT(": laps"), Lap.bLapped);
			TestTrue(What + TEXT(": keeps to the plan"), Lap.OverMps < 2.5);
			TestTrue(What + TEXT(": stays on the track"), Lap.MissM < 0.5 * Place->WidthM);
			TestTrue(What + TEXT(": the pedal past the tyres' limit for a moment at most"), Lap.LockedS < 0.5 && Lap.LongestLockS < 0.2);
			if (!bHeat) TestTrue(What + TEXT(": feels what the brakes give"), FMath::Abs(Lap.Felt - Share) < 0.08);
			// The stock car on its own discs is the case this is for: they must really fade and come back.
			if (bHeat && bStock) TestTrue(What + TEXT(": the brakes fade and come back"), Lap.LowShare < 0.7 && Lap.BackUp > 0.1);
			if ((!bHeat && Share < 0.7) || (bHeat && bStock)) TestTrue(What + TEXT(": the feel is what does it"), Old.OverMps > Lap.OverMps + 5.0);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceDriverMostLockTest, "OSDS.Gameplay.RaceDriver.MostLock", DriverTestFlags)
bool FOsdsRaceDriverMostLockTest::RunTest(const FString&)
{
	// The extra lock a front tyre still answers: several times the old fixed 0.0025 for a road tyre, less than it for a formula
	// car's stiff tyre with the wings' load on it.
	FOsdsCarDefinition Road, Formula;
	if (!OsdsLoadBenchCar(*this, TEXT("meridian_z"), Road) || !OsdsLoadBenchCar(*this, TEXT("formulacar"), Formula)) return false;
	const FOsdsLineCar R = FOsdsLineCar::FromCar(Road), F = FOsdsLineCar::FromCar(Formula);
	AddInfo(FString::Printf(TEXT("RACELOCK rad for each m/s^2: meridian_z %.4f at 20 m/s, %.4f at 60; formulacar %.4f and %.4f"), R.MostLock(20.0), R.MostLock(60.0), F.MostLock(20.0), F.MostLock(60.0)));
	TestTrue(TEXT("road tyre"), R.MostLock(20.0) > 0.005 && R.MostLock(20.0) < 0.015);
	TestTrue(TEXT("formula tyre at speed"), F.MostLock(60.0) > 0.0005 && F.MostLock(60.0) < 0.0025);
	TestTrue(TEXT("the wings' load leaves less"), F.MostLock(80.0) < F.MostLock(10.0));
	TestEqual(TEXT("no tyre data: not known"), FOsdsLineCar().MostLock(30.0), 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceDriverSlideTest, "OSDS.Gameplay.RaceDriver.Slide", DriverTestFlags)
bool FOsdsRaceDriverSlideTest::RunTest(const FString&)
{
	// A car sliding on a straight (travelling 12 degrees left of its nose, the rear out to the left): the
	// driver steers into the slide (left), eases the throttle and lets the brakes go.
	TArray<FVector2d> P;
	for (double x = 0.0; x < 2000.0; x += 5.0) P.Add(FVector2d(x, 0.0));
	for (double x = 2000.0; x > 0.0; x -= 5.0) P.Add(FVector2d(x, 60.0));
	const FOsdsLineCar Car = FOsdsLineCar::FromCar(FOsdsCarDefinition());
	FOsdsRacingLine Line;
	if (!TestTrue(TEXT("line"), Line.Build(P, 12.0, FVector2d(200.0, 0.0), FVector2d(1.0, 0.0), Car))) return false;
	auto Run = [&](double SlipDeg)
	{
		FOsdsRaceDriver Driver;
		Driver.Init(&Line, Car, FOsdsRaceSkill::ForLevel(5), 2.27, 0.6, 3);
		FOsdsRaceDriverView View;
		const FVector2d Start = Line.Line[Line.Nearest(FVector2d(400.0, 0.0))];
		View.PosM = Start;
		View.Forward = FVector2d(1.0, 0.0);
		const double A = FMath::DegreesToRadians(SlipDeg);
		View.VelocityDir = FVector2d(FMath::Cos(A), FMath::Sin(A));
		View.SpeedMps = 20.0;
		FOsdsRaceDriverControls C;
		for (int32 i = 0; i < 60; ++i) C = Driver.Drive(View, 1.0 / 60.0);
		return C;
	};
	const FOsdsRaceDriverControls Clean = Run(0.0), Slide = Run(12.0);
	AddInfo(FString::Printf(TEXT("clean: rack %.3f rad, throttle %.2f; sliding 12 deg: rack %.3f rad, throttle %.2f, brake %.2f"), Clean.RackRad, Clean.Throttle, Slide.RackRad, Slide.Throttle, Slide.Brake));
	TestTrue(TEXT("steers into the slide (left, rack < 0)"), Slide.RackRad < Clean.RackRad - FMath::DegreesToRadians(6.0));
	TestTrue(TEXT("no throttle in a full slide"), Slide.Throttle == 0.f);
	TestTrue(TEXT("no brakes in the slide"), Slide.Brake == 0.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceHairpinTest, "OSDS.Gameplay.RaceDriver.Hairpin", DriverTestFlags)
bool FOsdsRaceHairpinTest::RunTest(const FString&)
{
	// COTA's first corner (2026-12-20): Formula cars spun on the power and blocked it, and a car came back to the
	// line into the one it was passing. A strong car gets little throttle in a corner, a light one keeps its own.
	FOsdsCarDefinition Formula, Miata;
	if (!OsdsLoadBenchCar(*this, TEXT("formulacar"), Formula) || !OsdsLoadBenchCar(*this, TEXT("nb2001"), Miata)) return false;
	const double Strong = FOsdsRaceDriver::TractionThrottle(FOsdsLineCar::FromCar(Formula), 0.94, 13.0, 0.24);
	const double Light = FOsdsRaceDriver::TractionThrottle(FOsdsLineCar::FromCar(Miata), 0.94, 13.0, 0.24);
	AddInfo(FString::Printf(TEXT("throttle at 13 m/s in a bend: formula car %.2f, nb2001 %.2f"), Strong, Light));
	TestTrue(TEXT("the Formula car under half throttle"), Strong < 0.5 && Strong >= 0.15);
	TestTrue(TEXT("the small car all of it"), Light == 1.0);
	TestTrue(TEXT("beside a car the driver keeps its lane"), FOsdsRaceDriver::KeepsOut(-6.0, 20.0, 20.0));
	TestTrue(TEXT("15 m behind a car 11 m/s slower it keeps its lane"), FOsdsRaceDriver::KeepsOut(15.0, 23.0, 12.0));
	TestTrue(TEXT("15 m behind a car as fast it may go back to the line"), !FOsdsRaceDriver::KeepsOut(15.0, 23.0, 23.0));
	TestTrue(TEXT("well past a car it may go back to the line"), !FOsdsRaceDriver::KeepsOut(-15.0, 23.0, 12.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceGapTest, "OSDS.Gameplay.Race.GapIsTime", DriverTestFlags)
bool FOsdsRaceGapTest::RunTest(const FString&)
{
	// A car leaves the 100 m mark at 40 m/s; ten seconds on it is at 500 m. A player crawling past 300 m
	// is five seconds behind it (it was there at 5 s), whatever the player's own speed.
	FOsdsRaceTrace Ahead;
	Ahead.Reset(-1000.0);
	for (int32 i = 0; i <= 600; ++i) Ahead.Note(100.0 + 40.0 * i / 60.0, i / 60.0);
	TestTrue(TEXT("the car ahead passed 300 m at 5 s"), FMath::IsNearlyEqual(Ahead.TimeAt(300.0), 5.0, 0.05));
	TestTrue(TEXT("between two marks the time is in proportion"), FMath::IsNearlyEqual(Ahead.TimeAt(310.0), 5.25, 0.05));
	TestEqual(TEXT("road it never drove (behind its grid slot) has no time"), Ahead.TimeAt(60.0), -1.0);
	TestEqual(TEXT("road it has not reached has no time"), Ahead.TimeAt(560.0), -1.0);
	TestTrue(TEXT("it pulled away within the first second"), Ahead.LeftStartAt() > 0.0 && Ahead.LeftStartAt() < 1.0);
	TestEqual(TEXT("its grid slot is kept"), Ahead.GetStartM(), 100.0);
	// One long frame (a hitch) fills the marks it jumped, in proportion.
	FOsdsRaceTrace Jump;
	Jump.Reset(0.0);
	Jump.Note(0.0, 0.0);
	Jump.Note(100.0, 4.0);
	TestTrue(TEXT("a jumped mark is filled"), FMath::IsNearlyEqual(Jump.TimeAt(50.0), 2.0, 0.01));
	// A lap round: the grid is behind the line (negative metres).
	FOsdsRaceTrace Grid;
	Grid.Reset(-6000.0);
	Grid.Note(-20.0, 0.0);
	Grid.Note(30.0, 3.0);
	TestTrue(TEXT("across the line"), Grid.TimeAt(5.0) > 0.0 && Grid.TimeAt(5.0) < 3.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSlipstreamTest, "OSDS.Gameplay.Race.Slipstream", DriverTestFlags)
bool FOsdsSlipstreamTest::RunTest(const FString& Parameters)
{
	const double Len = 4.9;
	const double Close = OsdsSlipstream::Wake(0.5 * Len, 0.0, Len), Four = OsdsSlipstream::Wake(4.0 * Len, 0.0, Len);
	TestTrue(TEXT("the tow is full within a car length"), Close > 0.99);
	TestTrue(TEXT("some is left at four lengths, less than half"), Four > 0.1 && Four < 0.5);
	TestEqual(TEXT("none far back"), OsdsSlipstream::Wake(15.0 * Len, 0.0, Len), 0.0);
	TestEqual(TEXT("none out of line"), OsdsSlipstream::Wake(0.5 * Len, 2.6, Len), 0.0);
	TestEqual(TEXT("the car ahead gains nothing from a car two lengths back"), OsdsSlipstream::Push(2.0 * Len, 0.0, Len), 0.0);
	const FOsdsAeroShare Clean = OsdsSlipstream::Share(0.0, 0.0), Tow = OsdsSlipstream::Share(1.0, 0.0), Pushed = OsdsSlipstream::Share(0.0, 1.0);
	TestTrue(TEXT("clean air changes nothing"), Clean.Drag == 1.0 && Clean.Front == 1.0 && Clean.Rear == 1.0);
	TestTrue(TEXT("in the tow: less drag, and the front loses more downforce than the rear"), Tow.Drag < 0.8 && Tow.Front < Tow.Rear);
	TestTrue(TEXT("followed: a little less drag, and only the rear loses downforce"), Pushed.Drag < 1.0 && Pushed.Drag > Tow.Drag && Pushed.Front == 1.0 && Pushed.Rear < 1.0);

	// The driver uses it: on a long straight at the plan's speed, a tow keeps the throttle down, and it sits close.
	TArray<FVector2d> Loop;
	for (int32 k = 0; k <= 150; ++k) Loop.Add(FVector2d(20.0 * k, 0.0));
	for (int32 k = 1; k < 60; ++k) { const double A = -UE_DOUBLE_HALF_PI + UE_DOUBLE_PI * k / 60.0; Loop.Add(FVector2d(3000.0 + 300.0 * FMath::Cos(A), 300.0 + 300.0 * FMath::Sin(A))); }
	for (int32 k = 150; k >= 0; --k) Loop.Add(FVector2d(20.0 * k, 600.0));
	for (int32 k = 1; k < 60; ++k) { const double A = UE_DOUBLE_HALF_PI + UE_DOUBLE_PI * k / 60.0; Loop.Add(FVector2d(300.0 * FMath::Cos(A), 300.0 + 300.0 * FMath::Sin(A))); }
	FOsdsLineCar Car;
	Car.GripG = 1.3; Car.BrakeG = 1.3; Car.MassKg = 1600.0; Car.WheelPowerW = 450000.0; Car.DragAreaM2 = 0.8; Car.TopSpeedMps = 90.0;
	FOsdsRacingLine Line;
	if (!TestTrue(TEXT("the line builds"), Line.Build(Loop, 15.0, FVector2d::ZeroVector, FVector2d(1.0, 0.0), Car))) return false;
	auto Drive = [&](double DragShare, double Gap, bool bDraft, double Extra)
	{
		FOsdsRaceDriver Driver;
		Driver.Init(&Line, Car, FOsdsRaceSkill::ForLevel(5), 2.8, 0.5, 7);
		FOsdsRaceDriverView View;
		const int32 At = Line.Nearest(FVector2d(1500.0, 0.0), INDEX_NONE);
		View.PosM = Line.Line[At];
		View.Forward = View.VelocityDir = (Line.Line[Line.Wrap(At + 1)] - Line.Line[At]).GetSafeNormal();
		View.SpeedMps = Driver.GetPlan()[At] + Extra;
		View.DragShare = DragShare;
		View.LeaderGapM = Gap;
		View.LeaderSpeedMps = View.SpeedMps;
		View.bMayDraft = bDraft;
		return Driver.Drive(View, 1.0 / 60.0);
	};
	TestTrue(TEXT("over the plan in clean air the driver lifts"), Drive(1.0, -1.0, true, 2.0).Throttle == 0.f);
	TestTrue(TEXT("in a tow it keeps its foot in"), Drive(0.75, -1.0, true, 2.0).Throttle > 0.5f);
	TestTrue(TEXT("it sits 12 m behind another car flat out"), Drive(0.75, 12.0, true, 0.0).Throttle > 0.2f);
	TestTrue(TEXT("but not behind the pace car"), Drive(0.75, 12.0, false, 0.0).Throttle == 0.f);
	TestTrue(TEXT("the stock car rolls at a road course"), OsdsRaceStart::SeriesStart(EOsdsTrackKind::Road, OsdsRaceStart::ClassOf(TEXT("stockcar"))) == EOsdsStartType::Rolling);
	return true;
}

namespace
{
	/** What came of two cars racing each other: when and after how many laps the second got past (< 0: never), the hardest
	 *  touch, how far a car's side went past the painted edge at most, and the furthest the second car's lane left the line. */
	struct FDuel
	{
		double PassedAtS = -1.0, Laps = 0.0, TouchMps = 0.0, SideOutM = -100.0, MostLaneM = 0.0;
	};

	/** Two plain bench cars on a line, Back behind Front by GapM of road, driven by Ace drivers with the game's passing rule. */
	FDuel RunDuel(const FOsdsRacingLine& Line, double Width, const FOsdsLineCar& Front, const FOsdsLineCar& Back, int32 Run, double StartS, double GapM, double MaxLaps)
	{
		constexpr double Len = 4.9, Wheelbase = 2.8, MaxSteer = 0.5, Dt = 1.0 / 60.0, HalfCarM = 0.95;
		struct FRunner
		{
			FOsdsRaceDriver Driver;
			FBenchCar Body;
			FOsdsLineCar Car;
			int32 At = INDEX_NONE;
			double S = 0.0, LateralM = 0.0, LaneM = 0.0, TravelM = 0.0;
		};
		FDuel Result;
		FRunner Pair[2];
		Pair[0].Car = Front;
		Pair[1].Car = Back;
		for (int32 n = 0; n < 2; ++n)
		{
			FRunner& X = Pair[n];
			X.Driver.Init(&Line, X.Car, FOsdsRaceSkill::ForLevel(5), Wheelbase, MaxSteer, Run * 37 + n * 11);
			const double FromS = FMath::Fmod(StartS - n * GapM + 2.0 * Line.LengthM, Line.LengthM);
			int32 i = 0;
			while (i + 1 < Line.S.Num() && Line.S[i + 1] <= FromS) ++i;
			const FVector2d Dir = Line.Line[Line.Wrap(i + 1)] - Line.Line[i];
			X.Body.P = Line.Line[i];
			X.Body.Heading = FMath::Atan2(Dir.Y, Dir.X);
			X.Body.V = 0.98 * X.Driver.GetPlan()[i];
		}
		for (double T = 0.0; Pair[1].TravelM < MaxLaps * Line.LengthM && (Result.PassedAtS < 0.0 || T < Result.PassedAtS + 20.0); T += Dt)
		{
			for (FRunner& X : Pair)
			{
				X.At = Line.Nearest(X.Body.P, X.At);
				X.S = Line.ProjectS(X.Body.P, X.At);
				X.LateralM = (X.Body.P - Line.Line[X.At]) | Line.Left[X.At];
				Result.SideOutM = FMath::Max(Result.SideOutM, FMath::Abs(Line.Offset[X.At] + X.LateralM) + HalfCarM - 0.5 * Width);
			}
			const double Raw = Line.Ahead(Pair[1].S, Pair[0].S), Ahead = Raw > 0.5 * Line.LengthM ? Raw - Line.LengthM : Raw;
			if (FMath::Abs(Ahead) < Len && FMath::Abs(Pair[0].LateralM - Pair[1].LateralM) < 2.0 * HalfCarM)
			{
				Result.TouchMps = FMath::Max(Result.TouchMps, FMath::Max(FMath::Abs(Pair[0].Body.V - Pair[1].Body.V), 0.01));
			}
			if (Result.PassedAtS < 0.0 && Ahead < -Len - 1.0)
			{
				Result.PassedAtS = T;
				Result.Laps = Pair[1].TravelM / Line.LengthM;
			}
			FOsdsRaceDriverControls Out[2];
			for (int32 n = 0; n < 2; ++n)
			{
				FRunner& X = Pair[n];
				const FRunner& O = Pair[1 - n];
				const double Along = n == 1 ? Ahead : -Ahead;
				FOsdsRacePass::FMe Me;
				Me.At = X.At;
				Me.LateralM = X.LateralM;
				Me.SpeedMps = X.Body.V;
				Me.LaneM = X.LaneM;
				Me.FollowGapM = X.Driver.FollowGapM(X.Body.V);
				Me.LengthM = Len;
				Me.EdgeM = 0.5 * Width - 1.3;
				Me.bMayPass = true;
				TArray<FOsdsRacePass::FOther> Around;
				if (FMath::Abs(Along) < 100.0) Around.Add({ Along, O.LateralM, O.Body.V, Along > 0.0 ? X.Driver.FreeMpsAhead(Along) : 0.0 });
				FOsdsLanePath Path;
				X.LaneM = FOsdsRacePass::Lane(Line, Me, Around, Dt, &Path);
				if (Path.bOn) X.Driver.SetLanePath(Path);
				else X.Driver.SetLaneOffsetM(X.LaneM);
				if (n == 1) Result.MostLaneM = FMath::Max(Result.MostLaneM, FMath::Abs(X.LaneM));
				FOsdsRaceDriverView View;
				View.PosM = X.Body.P;
				View.Forward = View.VelocityDir = FVector2d(FMath::Cos(X.Body.Heading), FMath::Sin(X.Body.Heading));
				View.SpeedMps = X.Body.V;
				View.bMayDraft = View.bFollowClose = true;
				if (Along > 0.0 && Along < 80.0 && FMath::Abs(O.LateralM - X.LateralM) < 2.4)
				{
					View.LeaderGapM = FMath::Max(Along - Len, 0.0);
					View.LeaderSpeedMps = O.Body.V;
				}
				Out[n] = X.Driver.Drive(View, Dt);
			}
			for (int32 n = 0; n < 2; ++n)
			{
				Pair[n].Body.Step(Out[n], Pair[n].Car, Wheelbase, MaxSteer, Dt);
				Pair[n].TravelM += Pair[n].Body.V * Dt;
			}
		}
		return Result;
	}

	/** Two 3 km straights and two bends of 300 m. */
	TArray<FVector2d> LongLoop()
	{
		TArray<FVector2d> Loop;
		for (int32 k = 0; k <= 150; ++k) Loop.Add(FVector2d(20.0 * k, 0.0));
		for (int32 k = 1; k < 60; ++k) { const double A = -UE_DOUBLE_HALF_PI + UE_DOUBLE_PI * k / 60.0; Loop.Add(FVector2d(3000.0 + 300.0 * FMath::Cos(A), 300.0 + 300.0 * FMath::Sin(A))); }
		for (int32 k = 150; k >= 0; --k) Loop.Add(FVector2d(20.0 * k, 600.0));
		for (int32 k = 1; k < 60; ++k) { const double A = UE_DOUBLE_HALF_PI + UE_DOUBLE_PI * k / 60.0; Loop.Add(FVector2d(300.0 * FMath::Cos(A), 300.0 + 300.0 * FMath::Sin(A))); }
		return Loop;
	}

	/** A plain car with just the power to hold this speed. */
	FOsdsLineCar CarHolding(double Mps)
	{
		FOsdsLineCar Car;
		Car.GripG = Car.BrakeG = 1.3;
		Car.MassKg = 1600.0;
		Car.DragAreaM2 = 0.8;
		Car.TopSpeedMps = Mps;
		Car.WheelPowerW = (0.5 * 1.2 * 0.8 * Mps * Mps + 0.015 * 1600.0 * 9.80665) * Mps;
		return Car;
	}

	/** A plain race car of 350 kW, faster by this share everywhere: its corners, brakes and straights. */
	FOsdsLineCar RoadRacer(double Faster)
	{
		FOsdsLineCar Car;
		Car.GripG = Car.BrakeG = 1.3 * Faster * Faster;
		Car.MassKg = 1600.0;
		Car.DragAreaM2 = 0.8;
		Car.TopSpeedMps = 85.0 * Faster;
		Car.WheelPowerW = 350000.0 * Faster * Faster * Faster;
		return Car;
	}

	bool TrackLineFor(const TCHAR* Id, const FOsdsLineCar& Car, FOsdsRacingLine& OutLine, double& OutWidthM)
	{
		const FOsdsTrack* Track = OsdsTracks::All().FindByPredicate([Id](const FOsdsTrack& X) { return X.Id == Id; });
		TArray<FVector2d> Loop;
		FVector2d Dir;
		if (!Track || !OsdsCourseM(*Track, Loop, Dir)) return false;
		OutWidthM = Track->WidthM;
		return OutLine.Build(Loop, Track->WidthM, FVector2d::ZeroVector, Dir, Car);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRacePassTest, "OSDS.Gameplay.RaceDriver.Pass", DriverTestFlags)
bool FOsdsRacePassTest::RunTest(const FString& Parameters)
{
	// A car 3 % faster runs up to another and passes it, at 30, 45 and 55 m/s (issue #283), ten runs each with other gaps,
	// places on the track and drivers' phases, 15 m wide. Plain bench cars, and no tow: it helps only past 35 m/s or so.
	constexpr double Width = 15.0, Len = 4.9;
	const TArray<FVector2d> Loop = LongLoop();
	for (const double Mps : { 30.0, 45.0, 55.0 })
	{
		FOsdsRacingLine Long;
		if (!TestTrue(TEXT("the line builds"), Long.Build(Loop, Width, FVector2d::ZeroVector, FVector2d(1.0, 0.0), CarHolding(Mps)))) return false;
		int32 PassedRuns = 0;
		double WorstTouch = 0.0, WorstOut = -100.0, MostLaps = 0.0;
		for (int32 Run = 0; Run < 10; ++Run)
		{
			const FDuel Duel = RunDuel(Long, Width, CarHolding(Mps), CarHolding(1.03 * Mps), Run, 300.0 * Run, 30.0 + 4.0 * Run, 5.0);
			if (Duel.PassedAtS >= 0.0) ++PassedRuns;
			WorstTouch = FMath::Max(WorstTouch, Duel.TouchMps);
			WorstOut = FMath::Max(WorstOut, Duel.SideOutM);
			MostLaps = FMath::Max(MostLaps, Duel.Laps);
		}
		AddInfo(FString::Printf(TEXT("PASS %.0f m/s, 3 %% faster: %d of 10 past, at most %.2f laps, the hardest touch %.2f m/s, a car's side %.2f m past the edge at most"), Mps, PassedRuns, MostLaps, WorstTouch, WorstOut));
		TestTrue(FString::Printf(TEXT("%.0f m/s: at least 9 of 10 pass within 5 laps (%d)"), Mps, PassedRuns), PassedRuns >= 9);
		TestTrue(FString::Printf(TEXT("%.0f m/s: no touch over 2 m/s (%.2f)"), Mps, WorstTouch), WorstTouch <= 2.0);
		TestTrue(FString::Printf(TEXT("%.0f m/s: the whole car on the track"), Mps), WorstOut <= 0.0);
	}

	// The rule by itself, on the first straight.
	FOsdsRacingLine Line;
	Line.Build(Loop, Width, FVector2d::ZeroVector, FVector2d(1.0, 0.0), CarHolding(50.0));
	FOsdsRacePass::FMe Me;
	Me.At = Line.Nearest(FVector2d(1500.0, 0.0), INDEX_NONE);
	Me.SpeedMps = 40.0;
	Me.FollowGapM = 6.0;
	Me.LengthM = Len;
	Me.EdgeM = 6.2;
	Me.bMayPass = true;
	const FOsdsRacePass::FOther Slow{ 14.0, 0.0, 38.0, 40.0 }, SameSpeed{ 14.0, 0.0, 40.0, 40.0 };
	TestTrue(TEXT("a slower car ahead: it pulls out"), FMath::Abs(FOsdsRacePass::Lane(Line, Me, { Slow }, 1.0)) > 1.0);
	TestEqual(TEXT("one as fast: it stays behind"), FOsdsRacePass::Lane(Line, Me, { SameSpeed }, 1.0), 0.0);
	TestEqual(TEXT("one slower only because it brakes first: it stays behind"), FOsdsRacePass::Lane(Line, Me, { FOsdsRacePass::FOther{ 14.0, 0.0, 36.7, 36.7 } }, 1.0), 0.0);
	TestEqual(TEXT("both sides taken: it waits"), FOsdsRacePass::Lane(Line, Me, { Slow, FOsdsRacePass::FOther{ 14.0, 2.8, 38.0, 40.0 }, FOsdsRacePass::FOther{ 14.0, -2.8, 38.0, 40.0 } }, 1.0), 0.0);
	Me.bMayPass = false;
	TestEqual(TEXT("no passing allowed: it stays behind"), FOsdsRacePass::Lane(Line, Me, { Slow }, 1.0), 0.0);
	Me.LaneM = Me.LateralM = 2.8;
	TestTrue(TEXT("and beside a car it holds its lane"), FOsdsRacePass::Lane(Line, Me, { FOsdsRacePass::FOther{ 2.0, 0.0, 38.0 } }, 1.0) > 2.7);
	TestTrue(TEXT("on the same lap: a pass for the place"), FOsdsRacePass::IsForPlace(12.0 * 800.0 + 20.0, 11.0 * 800.0 + 795.0, 800.0));
	TestFalse(TEXT("a lap down: lapping"), FOsdsRacePass::IsForPlace(12.0 * 800.0 + 20.0, 11.0 * 800.0 + 10.0, 800.0));
	TestFalse(TEXT("getting a lap back: lapping"), FOsdsRacePass::IsForPlace(11.0 * 800.0 + 20.0, 12.0 * 800.0 + 10.0, 800.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRacePassTracksTest, "OSDS.Gameplay.RaceDriver.PassOnRealTracks", DriverTestFlags)
bool FOsdsRacePassTracksTest::RunTest(const FString& Parameters)
{
	// The same on mapped courses, where the line swings from edge to edge and most of a lap is bends (issue #283). A car
	// alone on its line already puts its side up to 0.6 m past the painted edge here (kerbs): two abreast may use the
	// kerb, as track limits count it, and no more. Bristol with 5 %: a 3 % faster car rarely gets by there, see below.
	struct FCase { const TCHAR* Track; double Faster; };
	for (const FCase& Case : { FCase{ TEXT("lagunaseca"), 1.03 }, FCase{ TEXT("limerock"), 1.03 }, FCase{ TEXT("cota"), 1.03 }, FCase{ TEXT("watkinsglen"), 1.03 }, FCase{ TEXT("bristol"), 1.05 } })
	{
		FOsdsRacingLine Line;
		double Width = 0.0;
		if (!TestTrue(FString::Printf(TEXT("%s: a line"), Case.Track), TrackLineFor(Case.Track, RoadRacer(1.0), Line, Width))) continue;
		int32 PassedRuns = 0;
		double WorstTouch = 0.0, WorstOut = -100.0, MostLaps = 0.0;
		for (int32 Run = 0; Run < 10; ++Run)
		{
			const FDuel Duel = RunDuel(Line, Width, RoadRacer(1.0), RoadRacer(Case.Faster), Run, 0.1 * Run * Line.LengthM, 30.0 + 4.0 * Run, 5.0);
			if (Duel.PassedAtS >= 0.0) ++PassedRuns;
			WorstTouch = FMath::Max(WorstTouch, Duel.TouchMps);
			WorstOut = FMath::Max(WorstOut, Duel.SideOutM);
			MostLaps = FMath::Max(MostLaps, Duel.Laps);
		}
		AddInfo(FString::Printf(TEXT("PASS %s, %.0f %% faster: %d of 10 past, at most %.2f laps, the hardest touch %.2f m/s, a car's side %.2f m past the edge at most"),
			Case.Track, 100.0 * (Case.Faster - 1.0), PassedRuns, MostLaps, WorstTouch, WorstOut));
		TestTrue(FString::Printf(TEXT("%s: at least 9 of 10 pass within 5 laps (%d)"), Case.Track, PassedRuns), PassedRuns >= 9);
		TestTrue(FString::Printf(TEXT("%s: no touch over 2 m/s (%.2f)"), Case.Track, WorstTouch), WorstTouch <= 2.0);
		TestTrue(FString::Printf(TEXT("%s: no car's side past the kerb (%.2f m)"), Case.Track, WorstOut), WorstOut <= FOsdsTrackLimits::KerbM);
	}
	// Two cars just as fast: the second follows, and does not pull out where the first brakes or speeds up before it.
	for (const TCHAR* Id : { TEXT("lagunaseca"), TEXT("watkinsglen") })
	{
		FOsdsRacingLine Line;
		double Width = 0.0, MostLane = 0.0;
		if (!TestTrue(FString::Printf(TEXT("%s: a line"), Id), TrackLineFor(Id, RoadRacer(1.0), Line, Width))) continue;
		for (int32 Run = 0; Run < 4; ++Run) MostLane = FMath::Max(MostLane, RunDuel(Line, Width, RoadRacer(1.0), RoadRacer(1.0), Run, 0.25 * Run * Line.LengthM, 12.0, 1.5).MostLaneM);
		TestTrue(FString::Printf(TEXT("%s: as fast as the car ahead, it stays in line (%.2f m off at most)"), Id, MostLane), MostLane < 1.4);
	}
	return true;
}

#endif

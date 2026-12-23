// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/World.h"
#include "Gameplay/OsdsRaceCare.h"
#include "Gameplay/OsdsRaceControl.h"
#include "Gameplay/OsdsRaceDriver.h"
#include "Gameplay/OsdsRaceSeries.h"
#include "Gameplay/OsdsRaceSubsystem.h"
#include "HAL/IConsoleManager.h"
#include "Tests/RealLaps.h"
#include "Tests/VehicleBenches.h"
#include "Tests/VehicleBenchWorld.h"
#include "Vehicle/OsdsVehicle.h"
#include "World/OsdsTracks.h"

// The race drivers' care (issue list of the 4.3 films: Watkins Glen, Elkhart Lake, Sonoma). Every case runs the 4.3 way too
// (the FOsdsRaceDriverView switches off), and must show the fault there.

namespace
{
	constexpr EAutomationTestFlags CareTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;
	constexpr double CareDt = 1.0 / 60.0, CareLenM = 4.9, CareBaseM = 2.8, CareLockRad = 0.5;

	/** A plain race car: 1.3 g, 350 kW. */
	FOsdsLineCar CareCar(double GripG = 1.3)
	{
		FOsdsLineCar Car;
		Car.GripG = Car.BrakeG = GripG;
		Car.MassKg = 1600.0;
		Car.DragAreaM2 = 0.8;
		Car.TopSpeedMps = 80.0;
		Car.WheelPowerW = 350000.0;
		return Car;
	}

	/** A bicycle that turns no tighter than its grip lets it, and brakes with what the turn leaves. Not the game's physics. */
	struct FCareBody
	{
		FVector2d P = FVector2d::ZeroVector;
		double Heading = 0.0, V = 0.0;

		void Step(const FOsdsRaceDriverControls& C, const FOsdsLineCar& Car)
		{
			constexpr double Gn = 9.80665;
			const double Hold = Car.GripG * Gn, Most = Hold / FMath::Max(V * V, 1.0);
			const double Curve = FMath::Clamp(FMath::Tan(-C.RackRad) / CareBaseM, -Most, Most);
			const double Side = FMath::Min(V * V * FMath::Abs(Curve) / Hold, 1.0), Left = Hold * FMath::Sqrt(1.0 - Side * Side);
			const double Go = FMath::Min(C.Throttle * Car.WheelPowerW / (FMath::Max(V, 3.0) * Car.MassKg), Left);
			V = FMath::Max(0.0, V + CareDt * (Go - FMath::Min(C.Brake * Hold, Left) - 0.6 * Car.DragAreaM2 * V * V / Car.MassKg - 0.015 * Gn));
			Heading += Curve * V * CareDt;
			P += Nose() * V * CareDt;
		}
		FVector2d Nose() const { return FVector2d(FMath::Cos(Heading), FMath::Sin(Heading)); }
	};

	/** Two 2 km straights 200 m apart and their bends. */
	bool CareLoop(FOsdsRacingLine& Line, double WidthM)
	{
		TArray<FVector2d> P;
		for (int32 k = 0; k <= 100; ++k) P.Add(FVector2d(20.0 * k, 0.0));
		for (int32 k = 1; k < 40; ++k) { const double A = -UE_DOUBLE_HALF_PI + UE_DOUBLE_PI * k / 40.0; P.Add(FVector2d(2000.0 + 100.0 * FMath::Cos(A), 100.0 + 100.0 * FMath::Sin(A))); }
		for (int32 k = 100; k >= 0; --k) P.Add(FVector2d(20.0 * k, 200.0));
		for (int32 k = 1; k < 40; ++k) { const double A = UE_DOUBLE_HALF_PI + UE_DOUBLE_PI * k / 40.0; P.Add(FVector2d(100.0 * FMath::Cos(A), 100.0 + 100.0 * FMath::Sin(A))); }
		return Line.Build(P, WidthM, FVector2d::ZeroVector, FVector2d(1.0, 0.0), CareCar());
	}

	FOsdsRaceDriverView CareView(const FCareBody& B)
	{
		FOsdsRaceDriverView View;
		View.PosM = B.P;
		View.Forward = View.VelocityDir = B.Nose();
		View.SpeedMps = View.TravelMps = B.V;
		return View;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCareRulesTest, "OSDS.Gameplay.RaceCare.Rules", CareTestFlags)
bool FOsdsRaceCareRulesTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("at 70 m/s a driver sees far enough to stop at 0.6 g"), FOsdsRaceCare::SightM(70.0) > 70.0 * 70.0 / (2.0 * 0.6 * 9.80665));
	TestEqual(TEXT("slow: 80 m as before"), FOsdsRaceCare::SightM(10.0), 80.0);
	TestEqual(TEXT("a car along the track is half its width"), FOsdsRaceCare::HalfAcrossM(1.0, 4.9, 2.0), 1.0, 0.001);
	TestEqual(TEXT("one broadside is half its length"), FOsdsRaceCare::HalfAcrossM(0.0, 4.9, 2.0), 2.45, 0.001);
	TestTrue(TEXT("a car turned round is trouble"), FOsdsRaceCare::IsTrouble(-1.0, 20.0, 60.0));
	TestTrue(TEXT("a stopped one is"), FOsdsRaceCare::IsTrouble(1.0, 0.0, 60.0));
	TestFalse(TEXT("one in a hairpin at its plan is not"), FOsdsRaceCare::IsTrouble(1.0, 11.0, 12.0));
	TestFalse(TEXT("nor one held by the red flag"), FOsdsRaceCare::IsTrouble(1.0, 0.0, 0.0));
	TestTrue(TEXT("60 m/s from 100 m behind a car at 10: it comes"), FOsdsRaceCare::ComesUp(-100.0, 10.0, 60.0, CareLenM));
	TestFalse(TEXT("from 300 m: not yet"), FOsdsRaceCare::ComesUp(-300.0, 10.0, 60.0, CareLenM));
	TestFalse(TEXT("a car ahead does not"), FOsdsRaceCare::ComesUp(30.0, 10.0, 60.0, CareLenM));
	TestTrue(TEXT("one car on another"), FOsdsRaceCare::IsTangled(0.6, 1.4, 0.5, 1.0, CareLenM, 2.0));
	TestTrue(TEXT("one across the nose of another"), FOsdsRaceCare::IsTangled(0.6, 1.0, 2.2, 0.1, CareLenM, 2.0));
	TestFalse(TEXT("two side by side"), FOsdsRaceCare::IsTangled(0.05, 0.0, 2.2, 1.0, CareLenM, 2.0));
	TestFalse(TEXT("nor where one is on the apron and the other on the banking"), FOsdsRaceCare::IsTangled(0.5, 0.5, 2.2, 1.0, CareLenM, 2.0));
	TestFalse(TEXT("one on a bridge over the other"), FOsdsRaceCare::IsTangled(5.5, 0.5, 0.0, 1.0, CareLenM, 2.0));

	// A car lies broadside in the middle of a 13 m track.
	const TArray<FOsdsTroubleCar> Mid = { FOsdsTroubleCar{ 150.0, 0.0, 2.45, 0.5 } };
	const TOptional<double> Way = FOsdsRaceCare::WayRound(Mid, 0.5, -5.2, 5.2, 50.0);
	if (TestTrue(TEXT("a way round it"), Way.IsSet()))
	{
		TestTrue(FString::Printf(TEXT("on the nearer side, clear of it (%.2f m)"), Way.GetValue()), Way.GetValue() > 3.5 && Way.GetValue() < 4.1);
		TestFalse(TEXT("and it does not block then"), FOsdsRaceCare::Blocks(Mid[0], 0.5, Way.GetValue(), 50.0));
		TestTrue(TEXT("too near to get across: it blocks"), FOsdsRaceCare::Blocks(FOsdsTroubleCar{ 25.0, 0.0, 2.45, 0.5 }, 0.5, Way.GetValue(), 50.0));
	}
	const TArray<FOsdsTroubleCar> Wall = { FOsdsTroubleCar{ 150.0, -3.0, 2.45, 0.0 }, FOsdsTroubleCar{ 160.0, 3.0, 2.45, 0.0 } };
	TestFalse(TEXT("two that close the track: no way round, the driver stops"), FOsdsRaceCare::WayRound(Wall, 0.0, -5.2, 5.2, 50.0).IsSet());
	TestFalse(TEXT("one beside the car's own way: nothing to do"), FOsdsRaceCare::WayRound({ FOsdsTroubleCar{ 150.0, -5.0, 1.0, 3.0 } }, 3.0, -5.2, 5.2, 50.0).IsSet());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCarePaceLaneTest, "OSDS.Gameplay.RaceCare.PaceLane", CareTestFlags)
bool FOsdsRaceCarePaceLaneTest::RunTest(const FString& Parameters)
{
	// Two by two at 50 mph round Sonoma, as the films show the field run off there on the pace lap: a car of 0.9 g in the left
	// and in the right lane, 3 m from the centre. The 4.3 way sets the lane beside the racing line with the line's own speed.
	const FOsdsTrack* Track = OsdsTracks::All().FindByPredicate([](const FOsdsTrack& X) { return X.Id == TEXT("sonoma"); });
	TArray<FVector2d> Loop;
	FVector2d Dir;
	if (!TestNotNull(TEXT("sonoma"), Track) || !TestTrue(TEXT("a course"), OsdsCourseM(*Track, Loop, Dir))) return false;
	const FOsdsLineCar Car = CareCar(0.9);
	FOsdsRacingLine Line;
	if (!TestTrue(TEXT("a line"), Line.Build(Loop, Track->WidthM, FVector2d::ZeroVector, Dir, Car))) return false;
	Line.SmoothLanes();
	auto WorstMiss = [&](double LaneM, bool bNew, int32 Level)
	{
		FOsdsRaceDriver Driver;
		Driver.Init(&Line, Car, FOsdsRaceSkill::ForLevel(Level), CareBaseM, CareLockRad, 3u);
		Driver.SetSpeedCapMps(22.35);
		FCareBody B;
		B.P = Line.Centre[0] + Line.Left[0] * LaneM;
		const FVector2d Way = Line.Centre[1] - Line.Centre[0];
		B.Heading = FMath::Atan2(Way.Y, Way.X);
		B.V = 15.0;
		double Worst = 0.0, Travelled = 0.0;
		int32 At = INDEX_NONE;
		for (double T = 0.0; T < 600.0 && Travelled < Line.LengthM; T += CareDt)
		{
			At = Line.Nearest(B.P, At);
			const double Lateral = (B.P - Line.Line[At]) | Line.Left[At];
			Worst = FMath::Max(Worst, FMath::Abs(Line.Offset[At] + Lateral - LaneM));
			FOsdsRaceDriverView View = CareView(B);
			if (bNew)
			{
				Driver.SetLanePath(FOsdsRaceCare::CentreLane(LaneM, Line.Offset[At], Lateral, 0.5 * Track->WidthM - 1.3));
				View.bGentle = true;
				View.EdgeM = 0.5 * Track->WidthM - 1.3;
			}
			else Driver.SetLaneOffsetM(LaneM - Line.Offset[At]);
			B.Step(Driver.Drive(View, CareDt), Car);
			Travelled += B.V * CareDt;
		}
		return Travelled >= Line.LengthM ? Worst : 1000.0;
	};
	for (const int32 Level : { 1, 3, 5 })
	{
		for (const double LaneM : { 3.0, -3.0 })
		{
			const double Old = WorstMiss(LaneM, false, Level), New = WorstMiss(LaneM, true, Level);
			AddInfo(FString::Printf(TEXT("RACECARE pace lane %+.0f m, level %d: %.2f m off its lane at most, %.2f m the 4.3 way"), LaneM, Level, New, Old));
			// The cars two abreast are 6 m apart and 2 m wide: 2 m each is room enough.
			TestTrue(FString::Printf(TEXT("level %d keeps its lane (%.2f m)"), Level, New), New < 2.0);
			TestTrue(FString::Printf(TEXT("level %d: the lane's own speed is what does it (%.2f m before)"), Level, Old), Old > New + 0.5);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCareTightLanesTest, "OSDS.Gameplay.RaceCare.PaceLanesInTightCorners", CareTestFlags)
bool FOsdsRaceCareTightLanesTest::RunTest(const FString& Parameters)
{
	// Where the track turns tighter than a car can (Sonoma's mapped centre bends to about 6 m, so the lane 3 m inside to 3 m) both
	// lanes swing out together by up to a metre. The cars keep their lanes there, and stay clear of each other.
	for (const TCHAR* Id : { TEXT("sonoma"), TEXT("charlotteroval"), TEXT("vir") })
	{
		const FOsdsTrack* Track = OsdsTracks::All().FindByPredicate([Id](const FOsdsTrack& X) { return X.Id == Id; });
		TArray<FVector2d> Loop;
		FVector2d Dir;
		if (!TestNotNull(Id, Track) || !TestTrue(TEXT("a course"), OsdsCourseM(*Track, Loop, Dir))) return false;
		const FOsdsLineCar Car = CareCar(0.9);
		FOsdsRacingLine Plain;
		if (!TestTrue(TEXT("a line"), Plain.Build(Loop, Track->WidthM, FVector2d::ZeroVector, Dir, Car))) return false;
		FOsdsRacingLine Round = Plain;
		Round.SmoothLanes();
		const double EdgeM = 0.5 * Track->WidthM - 1.3;
		auto Drive = [&](const FOsdsRacingLine& Line, double LaneM, int32 Level, TArray<double>& Where)
		{
			Where.Init(1000.0, Line.Line.Num());
			FOsdsRaceDriver Driver;
			Driver.Init(&Line, Car, FOsdsRaceSkill::ForLevel(Level), CareBaseM, CareLockRad, 3u);
			Driver.SetSpeedCapMps(22.35);
			FCareBody B;
			B.P = Line.Centre[0] + Line.Left[0] * LaneM;
			const FVector2d Way = Line.Centre[1] - Line.Centre[0];
			B.Heading = FMath::Atan2(Way.Y, Way.X);
			B.V = 15.0;
			double Worst = 0.0, Travelled = 0.0;
			int32 At = INDEX_NONE;
			for (double T = 0.0; T < 900.0 && Travelled < Line.LengthM; T += CareDt)
			{
				At = Line.Nearest(B.P, At);
				const double Lateral = (B.P - Line.Line[At]) | Line.Left[At];
				Where[At] = Line.Offset[At] + Lateral;
				Worst = FMath::Max(Worst, FMath::Abs(Where[At] - LaneM));
				FOsdsRaceDriverView View = CareView(B);
				Driver.SetLanePath(FOsdsRaceCare::CentreLane(LaneM, Line.Offset[At], Lateral, EdgeM));
				View.bGentle = true;
				View.EdgeM = EdgeM;
				B.Step(Driver.Drive(View, CareDt), Car);
				Travelled += B.V * CareDt;
			}
			return Travelled >= Line.LengthM ? Worst : 1000.0;
		};
		for (const int32 Level : { 1, 5 })
		{
			TArray<double> Left, Right;
			const double MissL = Drive(Round, 3.0, Level, Left), MissR = Drive(Round, -3.0, Level, Right);
			double Least = 1000.0;
			for (int32 i = 0; i < Left.Num(); ++i) if (Left[i] < 999.0 && Right[i] < 999.0) Least = FMath::Min(Least, Left[i] - Right[i]);
			AddInfo(FString::Printf(TEXT("RACECARE %s level %d: %.2f and %.2f m off the lanes, %.2f m between the two cars at least"), Id, Level, MissL, MissR, Least));
			TestTrue(FString::Printf(TEXT("%s, level %d: the lanes are kept (%.2f, %.2f m)"), Id, Level, MissL, MissR), MissL < 2.0 && MissR < 2.0);
			TestTrue(FString::Printf(TEXT("%s, level %d: room between the two (%.2f m)"), Id, Level, Least), Least > 3.0);
		}
		if (Track->Id == TEXT("sonoma"))
		{
			TArray<double> Where;
			const double Miss = FMath::Max(Drive(Plain, 3.0, 3, Where), Drive(Plain, -3.0, 3, Where));
			TestTrue(FString::Printf(TEXT("without the swing the lane cannot be kept (%.2f m)"), Miss), Miss > 2.0);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCareCoolDownTest, "OSDS.Gameplay.RaceCare.CoolDown", CareTestFlags)
bool FOsdsRaceCareCoolDownTest::RunTest(const FString& Parameters)
{
	using C = FOsdsCoolDown;
	// A fast oval, 4280 m at 85 m/s: the field drove on for 50 minutes after the flag.
	constexpr double LapM = 4280.0;
	const double Steady = C::SteadyMps(85.0);
	TestEqual(TEXT("a fast oval: 40 m/s"), Steady, 40.0, 0.001);
	TestEqual(TEXT("a slow road course: 18 m/s at least"), C::SteadyMps(25.0), 18.0, 0.001);
	TestEqual(TEXT("at the flag: its own speed"), C::CapMps(0.0, 85.0, Steady), 85.0, 0.001);
	TestEqual(TEXT("ten seconds on: 15 m/s less"), C::CapMps(10.0, 85.0, Steady), 70.0, 0.001);
	double S = 0.0, T = 0.0;
	while (!C::WantsHome(true, S, T, LapM, Steady) && T < 3000.0)
	{
		S += C::CapMps(T, 85.0, Steady) * CareDt;
		T += CareDt;
	}
	TestTrue(FString::Printf(TEXT("home after a lap (%.0f m, %.0f s)"), S, T), S >= LapM && T < 120.0);
	TestFalse(TEXT("one that stands is not done at once"), C::WantsHome(true, 0.0, 60.0, LapM, Steady));
	TestTrue(TEXT("but it goes too"), C::WantsHome(true, 0.0, 500.0, LapM, Steady));
	TestFalse(TEXT("one that has not finished drives its last lap"), C::WantsHome(false, 0.0, 100.0, LapM, Steady));
	TestTrue(TEXT("one that never comes to the flag goes"), C::WantsHome(false, 0.0, 500.0, LapM, Steady));
	TestTrue(TEXT("out of sight: at once"), C::GoesHome(false, 0.0));
	TestFalse(TEXT("in sight: later"), C::GoesHome(true, 60.0));
	TestTrue(TEXT("not for ever"), C::GoesHome(true, 121.0));
	TestEqual(TEXT("free: to the inside edge"), C::LaneM(0.0, 5.0, CareLenM, { FVector2d(40.0, 3.0), FVector2d(2.0, -3.0) }), 5.0, 0.001);
	TestEqual(TEXT("a car beside it there: straight on"), C::LaneM(0.0, 5.0, CareLenM, { FVector2d(2.0, 3.0) }), 0.0, 0.001);

	// Another car still races to its flag at 85 m/s; this one is down to 60.
	TestTrue(TEXT("80 m behind and much faster: let it by first"), C::WaitsFor(-80.0, 60.0, 85.0, CareLenM));
	TestFalse(TEXT("300 m behind: there is time"), C::WaitsFor(-300.0, 60.0, 85.0, CareLenM));
	TestFalse(TEXT("one that slows down too: no wait"), C::WaitsFor(-20.0, 60.0, 60.0, CareLenM));
	TestFalse(TEXT("one that has gone by"), C::WaitsFor(10.0, 60.0, 85.0, CareLenM));

	bool bFilling = false;
	TestFalse(TEXT("half a tank: no fuel"), FOsdsRaceFuel::Fills(bFilling, 0.5));
	bFilling = FOsdsRaceFuel::Fills(bFilling, 0.09);
	TestTrue(TEXT("nearly dry: filled up"), bFilling);
	TestTrue(TEXT("until it is full"), FOsdsRaceFuel::Fills(bFilling, 0.9));
	TestFalse(TEXT("then no more"), FOsdsRaceFuel::Fills(bFilling, 1.0));
	TestFalse(TEXT("a car with no fuel in its file"), FOsdsRaceFuel::Fills(false, -1.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCareStartWatchTest, "OSDS.Gameplay.RaceCare.StartWatch", CareTestFlags)
bool FOsdsRaceCareStartWatchTest::RunTest(const FString& Parameters)
{
	auto CallsAfter = [](FOsdsStartWatch& W, bool bWreck, bool bMayCall, double Seconds)
	{
		for (double T = 0.0; T < Seconds; T += CareDt) if (W.Step(bWreck, bMayCall, CareDt)) return T;
		return -1.0;
	};
	FOsdsStartWatch W;
	TestTrue(TEXT("a clean pace lap: no call"), CallsAfter(W, false, true, 120.0) < 0.0);
	TestTrue(TEXT("a car that turns round and drives on: none"), CallsAfter(W, true, true, 1.5) < 0.0);
	CallsAfter(W, false, true, 1.0);
	TestTrue(TEXT("after the lights are off: none"), CallsAfter(W, true, false, 10.0) < 0.0);
	CallsAfter(W, false, true, 1.0);
	const double At = CallsAfter(W, true, true, 10.0);
	TestTrue(FString::Printf(TEXT("a crash: the start is waved off (%.1f s)"), At), At > 1.5 && At < 3.0);
	TestTrue(TEXT("the same crash does not call twice, however long it lies there"), CallsAfter(W, true, true, 60.0) < 0.0);
	CallsAfter(W, false, true, 0.5);
	TestTrue(TEXT("nor when it was out of sight for a moment"), CallsAfter(W, true, true, 60.0) < 0.0);
	CallsAfter(W, false, true, 30.0);
	TestTrue(TEXT("another one does"), CallsAfter(W, true, true, 10.0) > 0.0);
	CallsAfter(W, false, true, 60.0);
	TestTrue(TEXT("two at most"), CallsAfter(W, true, true, 60.0) < 0.0);

	const TArray<int32> Rows = FOsdsStartWatch::NewOrder({ { 0, 40.0, true }, { 1, 30.0, false }, { 2, 38.0, false }, { 3, 20.0, true }, { 4, 90.0, false } });
	if (TestEqual(TEXT("all in the rows again"), Rows.Num(), 5))
	{
		TestTrue(TEXT("as they run, the crashed ones at the back"), Rows[0] == 1 && Rows[1] == 2 && Rows[2] == 4 && Rows[3] == 3 && Rows[4] == 0);
	}
	// The leader 100 m before the line of a 4000 m lap (laps -1).
	TestEqual(TEXT("just behind the leader"), FOsdsStartWatch::LapsAtGreen(3850.0, 3900.0, -1, 4000.0), -1);
	TestEqual(TEXT("beside it, a nose ahead"), FOsdsStartWatch::LapsAtGreen(3902.0, 3900.0, -1, 4000.0), -1);
	TestEqual(TEXT("half a lap behind: the same lap"), FOsdsStartWatch::LapsAtGreen(1900.0, 3900.0, -1, 4000.0), -1);
	TestEqual(TEXT("the leader is over the line, this one not yet"), FOsdsStartWatch::LapsAtGreen(3990.0, 10.0, 0, 4000.0), -1);

	// The restart's line: single file while someone drops back, two by two before the green.
	TestTrue(TEXT("someone drops back: single file"), FOsdsRaceCare::StaysSingle(true, 3500.0, 4000.0));
	TestFalse(TEXT("nobody does: two by two"), FOsdsRaceCare::StaysSingle(false, 3500.0, 4000.0));
	TestFalse(TEXT("near the green: two by two all the same"), FOsdsRaceCare::StaysSingle(true, 1000.0, 4000.0));
	TestTrue(TEXT("a half mile oval has its time too"), FOsdsRaceCare::StaysSingle(true, 700.0, 858.0));
	TestTrue(TEXT("a pace car just ahead leads again"), FOsdsRaceCare::LeadsAgain(100.0));
	TestFalse(TEXT("one far round the track does not"), FOsdsRaceCare::LeadsAgain(2000.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCareWreckTest, "OSDS.Gameplay.RaceCare.WreckAhead", CareTestFlags)
bool FOsdsRaceCareWreckTest::RunTest(const FString& Parameters)
{
	// A car lies broadside on the line, 400 m ahead of one at 65 m/s. Seen from 80 m it was hit; now it is gone round, and
	// where the whole track is closed the driver stops before it.
	constexpr double Width = 13.0, Edge = 0.5 * Width - 1.3;
	FOsdsRacingLine Line;
	if (!TestTrue(TEXT("a line"), CareLoop(Line, Width))) return false;
	const FOsdsLineCar Car = CareCar();
	struct FResult { double HitMps = -1.0, ClosestM = 1000.0, EndMps = 0.0, MostCentreM = 0.0; };
	auto Run = [&](bool bNew, bool bClosed, int32 Level)
	{
		FResult Out;
		FOsdsRaceDriver Driver;
		Driver.Init(&Line, Car, FOsdsRaceSkill::ForLevel(Level), CareBaseM, CareLockRad, 11u);
		const int32 From = Line.Nearest(FVector2d(600.0, 0.0)), Wreck = Line.Nearest(FVector2d(1000.0, 0.0));
		FCareBody B;
		B.P = Line.Line[From];
		const FVector2d Way = Line.Line[From + 1] - Line.Line[From];
		B.Heading = FMath::Atan2(Way.Y, Way.X);
		B.V = 65.0;
		double Hold = 0.0;
		bool bHolds = false;
		int32 At = INDEX_NONE;
		for (double T = 0.0; T < 18.0; T += CareDt)
		{
			At = Line.Nearest(B.P, At);
			const double S = Line.ProjectS(B.P, At), Lateral = (B.P - Line.Line[At]) | Line.Left[At], Now = Line.Offset[At] + Lateral;
			Out.MostCentreM = FMath::Max(Out.MostCentreM, FMath::Abs(Now));
			TArray<FOsdsTroubleCar> Troubles;
			const double Ahead = Line.S[Wreck] - S, On = Line.Offset[Wreck];
			for (const double Where : { bClosed ? -4.5 : On, bClosed ? 0.0 : On, bClosed ? 4.5 : On })
			{
				Troubles.Add({ Ahead, Where, FOsdsRaceCare::HalfAcrossM(0.0, CareLenM, 2.0), On });
				if (FMath::Abs(Ahead) < 0.5 * CareLenM + 1.0 && FMath::Abs(Now - Where) < 0.5 * CareLenM + 0.95) Out.HitMps = FMath::Max(Out.HitMps, B.V);
			}
			if (Out.HitMps >= 0.0) break;
			if (Ahead > 0.0) Out.ClosestM = FMath::Min(Out.ClosestM, Ahead);
			FOsdsRaceDriverView View = CareView(B);
			Driver.SetLaneOffsetM(0.0);
			if (bNew && Ahead > 0.0)
			{
				const TOptional<double> Round = FOsdsRaceCare::WayRound(Troubles, Now, -Edge, Edge, B.V);
				if (Round.IsSet())
				{
					if (!bHolds) Hold = Now;
					Hold += FMath::Clamp(Round.GetValue() - Hold, -FOsdsRaceCare::DodgeMps * CareDt, FOsdsRaceCare::DodgeMps * CareDt);
					Driver.SetLanePath(FOsdsRaceCare::CentreLane(Hold, Line.Offset[At], Lateral));
				}
				bHolds = Round.IsSet();
				View.bBrakeByRoad = true;
				View.EdgeM = Edge; // as the race does: a driver who holds a place across the track does not wander
				for (const FOsdsTroubleCar& Tr : Troubles)
				{
					if (Ahead < FOsdsRaceCare::SightM(B.V) && FOsdsRaceCare::Blocks(Tr, Now, bHolds ? Round.GetValue() : On, B.V)) View.LeaderGapM = FMath::Max(Ahead - CareLenM, 0.0);
				}
			}
			else if (!bNew && Ahead > 0.0 && Ahead < 80.0) View.LeaderGapM = FMath::Max(Ahead - CareLenM, 0.0);
			B.Step(Driver.Drive(View, CareDt), Car);
		}
		Out.EndMps = B.V;
		return Out;
	};
	for (const int32 Level : { 1, 3, 5 })
	{
		const FResult Old = Run(false, false, Level), Free = Run(true, false, Level), Shut = Run(true, true, Level);
		AddInfo(FString::Printf(TEXT("RACECARE wreck, level %d: hit at %.1f m/s the 4.3 way; now %.1f (-1: missed), out to %.1f m; track closed: %.1f, stopped %.1f m before it at %.1f m/s"),
			Level, Old.HitMps, Free.HitMps, Free.MostCentreM, Shut.HitMps, Shut.ClosestM, Shut.EndMps));
		TestTrue(FString::Printf(TEXT("level %d: the 4.3 way hits it hard"), Level), Old.HitMps > 10.0);
		TestTrue(FString::Printf(TEXT("level %d goes round it"), Level), Free.HitMps < 0.0 && Free.EndMps > 30.0);
		TestTrue(FString::Printf(TEXT("level %d stays on the track"), Level), Free.MostCentreM < 0.5 * Width - 0.8);
		TestTrue(FString::Printf(TEXT("level %d stops before a closed track"), Level), Shut.HitMps < 0.0 && Shut.EndMps < 1.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCareSpinTest, "OSDS.Gameplay.RaceCare.Spin", CareTestFlags)
bool FOsdsRaceCareSpinTest::RunTest(const FString& Parameters)
{
	FOsdsRacingLine Line;
	if (!TestTrue(TEXT("a line"), CareLoop(Line, 13.0))) return false;
	const FOsdsLineCar Car = CareCar();
	const int32 At = Line.Nearest(FVector2d(800.0, 0.0));
	const FVector2d Way = (Line.Line[At + 1] - Line.Line[At]).GetSafeNormal();
	// Sliding broadside at 25 m/s: the speedometer reads 0.
	auto Slide = [&](bool bNew)
	{
		FOsdsRaceDriver Driver;
		Driver.Init(&Line, Car, FOsdsRaceSkill::ForLevel(3), CareBaseM, CareLockRad, 5u);
		FOsdsRaceDriverView View;
		View.PosM = Line.Line[At];
		View.Forward = FVector2d(-Way.Y, Way.X);
		View.VelocityDir = Way;
		View.SpeedMps = 0.0;
		View.TravelMps = 25.0;
		View.bSpinCare = bNew;
		FOsdsRaceDriverControls C;
		for (int32 i = 0; i < 30; ++i) C = Driver.Drive(View, CareDt);
		return C;
	};
	const FOsdsRaceDriverControls Old = Slide(false), New = Slide(true);
	AddInfo(FString::Printf(TEXT("RACECARE broadside: throttle %.2f, brake %.2f; the 4.3 way %.2f and %.2f"), New.Throttle, New.Brake, Old.Throttle, Old.Brake));
	TestTrue(TEXT("the 4.3 way: on the power in a spin"), Old.Throttle > 0.1f && Old.Brake == 0.f);
	TestTrue(TEXT("both feet in: brakes on, no power"), New.Throttle == 0.f && New.Brake == 1.f);

	// Stopped facing the wrong way: it waits for the cars that come, then turns round inside the track and drives on.
	FOsdsRaceDriver Driver;
	Driver.Init(&Line, Car, FOsdsRaceSkill::ForLevel(3), CareBaseM, CareLockRad, 5u);
	FCareBody B;
	B.P = Line.Line[At];
	B.Heading = FMath::Atan2(-Way.Y, -Way.X);
	double RoundAtS = -1.0, MovedEarlyM = 0.0, MostM = 0.0;
	for (double T = 0.0; T < 20.0 && RoundAtS < 0.0; T += CareDt)
	{
		FOsdsRaceDriverView View = CareView(B);
		View.bSpinCare = true;
		View.bTrafficComes = T < 2.0;
		B.Step(Driver.Drive(View, CareDt), Car);
		if (T < 2.0) MovedEarlyM = FVector2d::Distance(B.P, Line.Line[At]);
		MostM = FMath::Max(MostM, FVector2d::Distance(B.P, Line.Line[At]));
		if ((B.Nose() | Way) > 0.9) RoundAtS = T;
	}
	AddInfo(FString::Printf(TEXT("RACECARE turned round after %.1f s, %.1f m from where it stood at most"), RoundAtS, MostM));
	TestTrue(TEXT("it stands while cars come"), MovedEarlyM < 0.2);
	TestTrue(TEXT("then it faces the race's way within 10 s"), RoundAtS > 2.0 && RoundAtS < 12.0);
	TestTrue(TEXT("on the spot"), MostM < 16.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCareRejoinTest, "OSDS.Gameplay.RaceCare.Rejoin", CareTestFlags)
bool FOsdsRaceCareRejoinTest::RunTest(const FString& Parameters)
{
	FOsdsRacingLine Line;
	if (!TestTrue(TEXT("a line"), CareLoop(Line, 13.0))) return false;
	const FOsdsLineCar Car = CareCar();
	const int32 At = Line.Nearest(FVector2d(800.0, 0.0));
	const FVector2d Way = (Line.Line[At + 1] - Line.Line[At]).GetSafeNormal();
	// On the grass 9 m left of the centre at 40 m/s.
	auto Grass = [&](bool bNew)
	{
		FOsdsRaceDriver Driver;
		Driver.Init(&Line, Car, FOsdsRaceSkill::ForLevel(5), CareBaseM, CareLockRad, 5u);
		FOsdsRaceDriverView View;
		View.PosM = Line.Centre[At] + Line.Left[At] * 9.0;
		View.Forward = View.VelocityDir = Way;
		View.SpeedMps = View.TravelMps = 40.0;
		View.bOffRoad = bNew;
		FOsdsRaceDriverControls C;
		for (int32 i = 0; i < 60; ++i) C = Driver.Drive(View, CareDt);
		return C;
	};
	const FOsdsRaceDriverControls Old = Grass(false), New = Grass(true);
	auto TurnG = [](const FOsdsRaceDriverControls& C) { return 40.0 * 40.0 * FMath::Abs(FMath::Tan(C.RackRad)) / CareBaseM / 9.80665; };
	AddInfo(FString::Printf(TEXT("RACECARE on the grass at 40 m/s: %.2f g of lock, throttle %.2f; the 4.3 way %.2f g, %.2f"), TurnG(New), New.Throttle, TurnG(Old), Old.Throttle));
	TestTrue(TEXT("the 4.3 way: racing on the grass"), Old.Throttle > 0.5f && TurnG(Old) > 0.5);
	TestTrue(TEXT("gentle hands"), TurnG(New) < 0.3);
	TestTrue(TEXT("light feet"), New.Throttle == 0.f && New.Brake <= 0.25f);

	// Put back at the edge at 6 m/s with a car at 60 m/s 100 m behind: it stays at the edge until that one is by.
	FOsdsRacePass::FMe Me;
	Me.At = At;
	Me.SpeedMps = 6.0;
	Me.LateralM = Me.LaneM = 3.0;
	Me.FollowGapM = 6.0;
	Me.LengthM = CareLenM;
	Me.EdgeM = 5.2;
	Me.bMayPass = true;
	const TArray<FOsdsRacePass::FOther> Fast = { FOsdsRacePass::FOther{ -100.0, 0.0, 60.0, 0.0 } };
	TestTrue(TEXT("the 4.3 way: straight across in front of it"), FOsdsRacePass::Lane(Line, Me, Fast, 1.0) < 2.0);
	Me.bLookBehind = true;
	TestEqual(TEXT("it stays at the edge"), FOsdsRacePass::Lane(Line, Me, Fast, 1.0), 3.0, 0.01);
	TestTrue(TEXT("and joins when it is by"), FOsdsRacePass::Lane(Line, Me, {}, 1.0) < 2.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCareHandsTest, "OSDS.Gameplay.RaceCare.SteadyHands", CareTestFlags)
bool FOsdsRaceCareHandsTest::RunTest(const FString& Parameters)
{
	// A Rookie wanders 0.9 m either way: with a car alongside, and at the edge, it must not.
	FOsdsRacingLine Line;
	if (!TestTrue(TEXT("a line"), CareLoop(Line, 13.0))) return false;
	const FOsdsLineCar Car = CareCar();
	auto Farthest = [&](double CentreM, bool bPath, bool bNew)
	{
		FOsdsRaceDriver Driver;
		Driver.Init(&Line, Car, FOsdsRaceSkill::ForLevel(1), CareBaseM, CareLockRad, 250u);
		Driver.SetSpeedCapMps(30.0);
		const int32 From = Line.Nearest(FVector2d(200.0, 0.0));
		FCareBody B;
		B.P = Line.Centre[From] + Line.Left[From] * CentreM;
		const FVector2d Way = Line.Centre[From + 1] - Line.Centre[From];
		B.Heading = FMath::Atan2(Way.Y, Way.X);
		B.V = 30.0;
		double Far = 0.0;
		int32 At = From;
		for (double T = 0.0; T < 50.0; T += CareDt)
		{
			At = Line.Nearest(B.P, At);
			if (Line.Centre[At].X > 1700.0) break;
			const double Lateral = (B.P - Line.Line[At]) | Line.Left[At];
			Far = FMath::Max(Far, FMath::Abs(Line.Offset[At] + Lateral - CentreM));
			if (bPath) Driver.SetLanePath(FOsdsRaceCare::CentreLane(CentreM, Line.Offset[At], Lateral));
			else Driver.SetLaneOffsetM(CentreM - Line.Offset[At]);
			FOsdsRaceDriverView View = CareView(B);
			if (bNew) View.EdgeM = 5.2;
			B.Step(Driver.Drive(View, CareDt), Car);
		}
		return Far;
	};
	const double OldBeside = Farthest(2.0, true, false), NewBeside = Farthest(2.0, true, true);
	AddInfo(FString::Printf(TEXT("RACECARE a Rookie beside another car: %.2f m from its lane, %.2f m the 4.3 way"), NewBeside, OldBeside));
	TestTrue(TEXT("the 4.3 way: into the car alongside"), OldBeside > 0.6);
	TestTrue(TEXT("steady beside it"), NewBeside < 0.3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCareRestartLanesTest, "OSDS.Gameplay.RaceCare.RestartLanes", CareTestFlags)
bool FOsdsRaceCareRestartLanesTest::RunTest(const FString& Parameters)
{
	// Stock cars one lap before a two by two restart, in single file. By the choose rule the second car takes the inside of
	// row two and the third the outside of row one: they go by each other in two lanes, and neither has to drop back.
	if (!TestTrue(TEXT("data/racing loads"), OsdsRaceSeries::EnsureLoaded())) return false;
	constexpr int32 Num = 12;
	constexpr double LapM = 4000.0, FirstM = 900.0, GapM = 10.0;
	TArray<FOsdsRcCar> Cars;
	TArray<int32> Order;
	for (int32 i = 0; i < Num; ++i)
	{
		FOsdsRcCar C;
		C.Laps = 3;
		C.S = FirstM - GapM * i;
		C.SpeedMps = 22.0;
		Cars.Add(C);
		Order.Add(i);
	}
	FOsdsRaceLength Length;
	Length.Share = 1.0;
	Length.Laps = Length.FullLaps = 60;
	FOsdsRaceControl Control;
	Control.Reset(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::StockCar), Length, true, LapM, Order, 20.0);
	Control.Update(100.0, 0.1, Cars);
	Control.ForceNeutral(EOsdsNeutral::Caution, false, Cars);
	for (int32 k = 0; k < 2; ++k)
	{
		for (FOsdsRcCar& C : Cars) ++C.Laps;
		Control.Update(100.0, 0.1, Cars);
	}
	if (!TestTrue(TEXT("one to go"), Control.IsLastLap()) || !TestEqual(TEXT("two by two"), Control.GetLineAbreast(), 2)) return false;
	auto HowMany = [&](bool bInLane)
	{
		int32 N = 0;
		for (int32 i = 0; i < Num; ++i) N += (bInLane ? Control.ShouldDropBackInLane(i) : Control.ShouldDropBack(i)) ? 1 : 0;
		return N;
	};
	TestTrue(TEXT("the 4.3 way: many are told to drop back"), HowMany(false) >= 4);
	TestEqual(TEXT("each in its place: nobody drops back"), HowMany(true), 0);
	Cars[Num - 1].S = FirstM - 0.5 * GapM;
	Control.Update(100.0, 0.1, Cars);
	TestTrue(TEXT("the last car just behind the leader does"), Control.ShouldDropBackInLane(Num - 1));
	TestEqual(TEXT("and only that one"), HowMany(true), 1);
	return true;
}

/** A made-up race with its field standing in single file, the first car at FirstM. All share one body: only their places are read. */
struct FOsdsRaceCareTestAccess
{
	static constexpr int32 Num = 12;
	static constexpr double FirstM = 900.0, GapM = 10.0;
	UOsdsRaceSubsystem& Race;

	FOsdsRaceCareTestAccess(UOsdsRaceSubsystem& InRace, AOsdsVehicle& Car, const FOsdsRacingLine& Line) : Race(InRace)
	{
		Race.Line = Line;
		Race.WidthM = 13.0;
		Race.Phase = EOsdsRacePhase::Racing;
		Race.RaceClock = 100.0;
		Race.Racers.SetNum(Num);
		for (int32 i = 0; i < Num; ++i)
		{
			Race.Racers[i].Car = &Car;
			Race.Racers[i].StartIndex = i;
			Race.Racers[i].S = FirstM - GapM * i;
		}
	}
	~FOsdsRaceCareTestAccess()
	{
		Race.Racers.Reset();
		Race.Phase = EOsdsRacePhase::Off;
		Race.bFlagOut = false;
	}

	/** Race control as at the start, then under a red flag when asked. */
	void Control(bool bRed)
	{
		TArray<FOsdsRcCar> Cars;
		TArray<int32> Order;
		for (int32 i = 0; i < Num; ++i)
		{
			FOsdsRcCar C;
			C.Laps = 3;
			C.S = FirstM - GapM * i;
			Cars.Add(C);
			Order.Add(i);
		}
		FOsdsRaceLength Length;
		Length.Share = 1.0;
		Length.Laps = Length.FullLaps = 40;
		Race.Control.Reset(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::SportsCar), Length, false, Race.Line.LengthM, Order, 20.0);
		if (bRed) Race.Control.ForceNeutral(EOsdsNeutral::Red, false, Cars);
	}
	bool IsInLine() const { return Race.IsInLine(); }
	void Cap(double Mps) { for (auto& R : Race.Racers) R.Driver.SetSpeedCapMps(Mps); }
	void Place(int32 i, double S, double Mps) { Race.Racers[i].S = S; Race.Racers[i].SpeedMps = Mps; }
	void Turn(int32 i, double FacingCos) { Race.Racers[i].Facing = FacingCos; }
	void SetSlowS(int32 i, double S) { Race.Racers[i].SlowS = S; }
	void SetFlagOut(bool bOut) { Race.bFlagOut = bOut; }
	void Step(double Dt) { Race.UpdateSlowCars(static_cast<float>(Dt)); }
	bool InTrouble(int32 i) const { return Race.IsInTrouble(Race.Racers[i]); }
	/** A rolling start: the first car turned round in the rows, for this long. */
	void PaceLap(double Seconds)
	{
		Race.Phase = EOsdsRacePhase::Pacing;
		Race.StartPlan.PaceMps = 22.35;
		Race.Length.Laps = Race.Length.FullLaps = 40;
		Race.Roll.Reset(Race.StartPlan);
		Race.StartWatch = FOsdsStartWatch();
		Race.RollOrder.Reset();
		Race.bStartYellow = false;
		Race.PacingS = 10.0;
		for (auto& R : Race.Racers) { R.Laps = -1; R.SpeedMps = 22.0; R.Facing = 1.0; R.SlowS = 0.0; R.Driver.SetSpeedCapMps(22.35); }
		Race.Racers[0].Facing = -1.0;
		for (double T = 0.0; T < Seconds; T += CareDt) Race.StepStartWatch(static_cast<float>(CareDt));
	}
	int32 Laps(int32 i) const { return Race.Racers[i].Laps; }
	int32 RollLeads() const { const auto* R = Race.RollLeader(); return R ? R->StartIndex : INDEX_NONE; }
	/** The last lap before a two by two restart, a car well ahead of its slot when asked; the leader this far from the line. */
	void OneToGo(EOsdsRaceCarClass Class)
	{
		Race.Phase = EOsdsRacePhase::Racing;
		Race.StartPlan.PaceMps = 22.35;
		for (auto& R : Race.Racers) { R.Laps = 3; R.SpeedMps = 22.0; R.Facing = 1.0; }
		FOsdsRaceLength Length;
		Length.Share = 1.0;
		Length.Laps = Length.FullLaps = 60;
		TArray<int32> Order;
		for (int32 i = 0; i < Num; ++i) Order.Add(i);
		Race.Control.Reset(OsdsRaceSeries::RulesFor(Class), Length, true, Race.Line.LengthM, Order, 20.0);
		Race.Control.Update(Race.RaceClock, 0.1, Race.ControlCars());
		Race.Control.ForceNeutral(EOsdsNeutral::Caution, false, Race.ControlCars());
		for (int32 k = 0; k < 2; ++k)
		{
			for (auto& R : Race.Racers) ++R.Laps;
			Race.Control.Update(Race.RaceClock, 0.1, Race.ControlCars());
		}
		Race.Control.TakeEvents();
		Race.bLineFormed = false;
	}
	/** The cars drive as they are told, for this long: up to their speed limit at 3 m/s2 (brakes 6), across at the drivers' rate.
	 *  Out: for how long two cars were in the same place. (Their places from the line are taken as from the centre.) */
	double RunLine(double Seconds)
	{
		double Touch = 0.0;
		for (double T = 0.0; T < Seconds; T += CareDt)
		{
			Hold();
			for (auto& R : Race.Racers)
			{
				double Want = R.Driver.GetSpeedCapMps();
				for (const auto& O : Race.Racers)
				{
					const double Ahead = O.S - R.S;
					if (Ahead > 0.0 && Ahead < 40.0 && FMath::Abs(O.LateralM - R.LateralM) < 2.2) Want = FMath::Min(Want, O.SpeedMps + 0.8 * (Ahead - CareLenM - 2.0));
				}
				R.SpeedMps = FMath::Max(0.0, R.SpeedMps + FMath::Clamp(Want - R.SpeedMps, -6.0 * CareDt, 3.0 * CareDt));
			}
			bool bTouch = false;
			for (auto& R : Race.Racers)
			{
				R.S += R.SpeedMps * CareDt;
				R.LateralM += FMath::Clamp(R.FormLateralM - R.LateralM, -FOsdsRaceCare::HoldMps * CareDt, FOsdsRaceCare::HoldMps * CareDt);
				for (const auto& O : Race.Racers) bTouch |= &O != &R && FMath::Abs(O.S - R.S) < CareLenM && FMath::Abs(O.LateralM - R.LateralM) < 1.95;
			}
			Touch += bTouch ? CareDt : 0.0;
		}
		return Touch;
	}
	void Middle() { for (auto& R : Race.Racers) R.LateralM = R.FormLateralM = 0.0; }
	void Hold()
	{
		Race.Control.Update(Race.RaceClock, 0.1, Race.ControlCars());
		Race.HoldLineup(1.6, 22.35, true);
	}
	bool IsLastLap() const { return Race.Control.IsLastLap(); }
	int32 Lead() const { return Race.Control.GetLineup().Num() > 0 ? Race.Control.GetLineup()[0].Car : INDEX_NONE; }
	int32 HowManyAside(int32 But) const { int32 N = 0; for (int32 i = 0; i < Num; ++i) N += i != But && FMath::Abs(Race.Racers[i].FormLateralM) > 1.0 ? 1 : 0; return N; }
	/** Every car has taken the flag at this speed. */
	void Finish(double Mps)
	{
		Race.bFlagOut = true;
		for (auto& R : Race.Racers) { R.FinishS = 100.0 + R.StartIndex; R.SpeedMps = Mps; R.Driver.SetSpeedCapMps(1.0e9); }
	}
	void Cool(double Seconds) { for (double T = 0.0; T < Seconds; T += CareDt) Race.TickCoolDown(static_cast<float>(CareDt)); }
	double CapOf(int32 i) const { return Race.Racers[i].Driver.GetSpeedCapMps(); }
	int32 HomeCars() const { int32 N = 0; for (const auto& R : Race.Racers) N += R.bHome ? 1 : 0; return N; }
	int32 Placed() { Race.UpdateStandings(); return Race.GetStandings().Num(); }
	int32 HowMany() const { int32 N = 0; for (int32 i = 0; i < Num; ++i) N += InTrouble(i) ? 1 : 0; return N; }
};

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCareRedFlagTest, "OSDS.Gameplay.RaceCare.RedFlagQueue", CareTestFlags)
bool FOsdsRaceCareRedFlagTest::RunTest(const FString& Parameters)
{
	// The red flag ends: every car stands with its speed limit raised again, and each took the ones before it for wrecks.
	constexpr double PaceMps = 22.35;
	TestTrue(TEXT("by its speed alone a car that is let go is a wreck"), FOsdsRaceCare::IsTrouble(1.0, 0.0, PaceMps));
	FOsdsRacingLine Line;
	FOsdsCarDefinition Def;
	if (!TestTrue(TEXT("a line"), CareLoop(Line, 13.0)) || !TestTrue(TEXT("data/racing loads"), OsdsRaceSeries::EnsureLoaded())
		|| !OsdsLoadBenchCar(*this, TEXT("nb1999"), Def)) return false;
	FOsdsVehicleBenchWorld Bench(1.0 / 360.0);
	if (!TestTrue(TEXT("bench world"), Bench.IsValid())) return false;
	UOsdsRaceSubsystem* Race = Bench.GetWorld()->GetSubsystem<UOsdsRaceSubsystem>();
	AOsdsVehicle* Car = Bench.SpawnVehicle(Def, FVector3d::ZeroVector, nullptr, true);
	if (!TestNotNull(TEXT("the race subsystem"), Race) || !TestNotNull(TEXT("a car"), Car)) return false;
	using FField = FOsdsRaceCareTestAccess;
	FField Field(*Race, *Car, Line);
	auto Stand = [&](double Seconds) { for (double T = 0.0; T < Seconds; T += CareDt) Field.Step(CareDt); };
	auto StandInLine = [&]() { for (int32 i = 0; i < FField::Num; ++i) Field.Place(i, FField::FirstM - FField::GapM * i, 0.0); };

	Field.Control(true);
	if (!TestTrue(TEXT("in line under the red flag"), Field.IsInLine())) return false;
	Field.Cap(0.0);
	Stand(30.0);
	TestEqual(TEXT("held by the red flag: no wrecks"), Field.HowMany(), 0);

	// Let go: each car pulls away 1.5 s after the one before it, at 3 m/s^2, up to the pace.
	Field.Cap(PaceMps);
	int32 Most = 0;
	for (double T = 0.0; T < 30.0; T += CareDt)
	{
		for (int32 i = 0; i < FField::Num; ++i)
		{
			const double Going = FMath::Max(T - 1.5 * i, 0.0), Up = FMath::Min(Going, PaceMps / 3.0);
			Field.Place(i, FField::FirstM - FField::GapM * i + 1.5 * Up * Up + PaceMps * (Going - Up), 3.0 * Up);
		}
		Field.Step(CareDt);
		Most = FMath::Max(Most, Field.HowMany());
	}
	TestEqual(TEXT("the line pulls away: no car is taken for a wreck"), Most, 0);

	// The last car does not get going, with a clear road before it: a wreck, but only after a while.
	StandInLine();
	Field.Cap(0.0);
	Field.Step(CareDt);
	Field.Cap(PaceMps);
	for (int32 i = 0; i < FField::Num - 1; ++i) Field.Place(i, FField::FirstM + 200.0 - FField::GapM * i, PaceMps);
	Stand(5.5);
	TestFalse(TEXT("5.5 s to get going"), Field.InTrouble(FField::Num - 1));
	Stand(1.0);
	TestTrue(TEXT("still there after 6.5 s: go round it"), Field.InTrouble(FField::Num - 1));
	TestEqual(TEXT("and only that one"), Field.HowMany(), 1);

	// The line bunches up for two seconds: a queue. A car turned round in it counts at once, and so does the wreck the caution is for.
	for (int32 i = 0; i < FField::Num; ++i) Field.Place(i, FField::FirstM - FField::GapM * i, PaceMps);
	Field.Step(CareDt);
	StandInLine();
	Stand(2.0);
	TestEqual(TEXT("the line bunches up: no wrecks"), Field.HowMany(), 0);
	Field.Turn(3, -1.0);
	TestTrue(TEXT("one turned round is trouble at once"), Field.InTrouble(3));
	Field.Turn(3, 1.0);
	Field.SetSlowS(5, 4.0);
	TestTrue(TEXT("one that stood before the caution stays trouble"), Field.InTrouble(5));

	// The flag falls as the line is let go (a red flag on the last lap).
	StandInLine();
	Field.Cap(0.0);
	Field.Step(CareDt);
	Field.Cap(1.0e9);
	Field.SetFlagOut(true);
	Stand(1.0);
	TestEqual(TEXT("let go to the chequered flag: no wrecks"), Field.HowMany(), 0);
	Field.SetFlagOut(false);

	// Racing: a stopped car is trouble at once, a second one right behind it too.
	Field.Control(false);
	TestFalse(TEXT("green: not in line"), Field.IsInLine());
	for (int32 i = 0; i < FField::Num; ++i) Field.Place(i, FField::FirstM - FField::GapM * i, 60.0);
	Field.Step(CareDt);
	Field.Place(4, FField::FirstM - 40.0, 0.0);
	Field.Place(5, FField::FirstM - 50.0, 0.0);
	Field.Step(CareDt);
	TestTrue(TEXT("racing: both stopped cars are trouble at once"), Field.InTrouble(4) && Field.InTrouble(5));
	TestEqual(TEXT("and no other"), Field.HowMany(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCareRaceEndsTest, "OSDS.Gameplay.RaceCare.StartRestartAndEnd", CareTestFlags)
bool FOsdsRaceCareRaceEndsTest::RunTest(const FString& Parameters)
{
	FOsdsRacingLine Line;
	FOsdsCarDefinition Def;
	if (!TestTrue(TEXT("a line"), CareLoop(Line, 13.0)) || !TestTrue(TEXT("data/racing loads"), OsdsRaceSeries::EnsureLoaded())
		|| !OsdsLoadBenchCar(*this, TEXT("nb1999"), Def)) return false;
	FOsdsVehicleBenchWorld Bench(1.0 / 360.0);
	if (!TestTrue(TEXT("bench world"), Bench.IsValid())) return false;
	UOsdsRaceSubsystem* Race = Bench.GetWorld()->GetSubsystem<UOsdsRaceSubsystem>();
	AOsdsVehicle* Car = Bench.SpawnVehicle(Def, FVector3d::ZeroVector, nullptr, true);
	if (!TestNotNull(TEXT("the race subsystem"), Race) || !TestNotNull(TEXT("a car"), Car)) return false;
	IConsoleVariable* WaveOff = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Race.StartWaveOff"));
	IConsoleVariable* Care = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Race.CautionCare"));
	IConsoleVariable* CoolDown = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Race.CoolDown"));
	if (!TestTrue(TEXT("the switches"), WaveOff && Care && CoolDown)) return false;
	const int32 Was[] = { WaveOff->GetInt(), Care->GetInt(), CoolDown->GetInt() };
	auto Set = [](IConsoleVariable* V, int32 To) { V->Set(To, ECVF_SetByCode); };
	using FField = FOsdsRaceCareTestAccess;
	FField Field(*Race, *Car, Line);

	// The pole car lies turned round on the pace lap.
	Set(WaveOff, 0);
	Field.PaceLap(5.0);
	TestEqual(TEXT("the 4.3 way: the start goes on"), Field.Laps(0), -1);
	Set(WaveOff, 1);
	Field.PaceLap(5.0);
	TestEqual(TEXT("one more pace lap for all"), Field.Laps(FField::Num - 1), -2);
	TestEqual(TEXT("once"), Field.Laps(0), -2);
	TestEqual(TEXT("the next car leads the rows"), Field.RollLeads(), 1);

	Field.PaceLap(60.0);
	TestEqual(TEXT("a wreck that stays there brings one lap, not two"), Field.Laps(0), -2);

	// One to go, two by two. The last car runs before the second one and has to drop back.
	for (const EOsdsRaceCarClass Class : { EOsdsRaceCarClass::StockCar, EOsdsRaceCarClass::SportsCar }) for (const int32 New : { 0, 1 })
	{
		Set(Care, New);
		for (int32 i = 0; i < FField::Num; ++i) Field.Place(i, FField::FirstM - FField::GapM * i, 22.0);
		Field.OneToGo(Class);
		if (!TestTrue(TEXT("one to go"), Field.IsLastLap())) break;
		const int32 Last = FField::Num - 1;
		Field.Place(Last, FField::FirstM - 0.5 * FField::GapM, 22.0);
		Field.Hold();
		if (New == 0) TestTrue(TEXT("the 4.3 way: two by two at once, into the car that drops back"), Field.HowManyAside(Last) > 5);
		else TestEqual(TEXT("single file until it is back"), Field.HowManyAside(Last), 0);
		if (New == 0) continue;
		Field.Place(Last, FField::FirstM - FField::GapM * Last, 22.0);
		Field.Hold();
		TestTrue(TEXT("then two by two"), Field.HowManyAside(Last) > 5);

		// The same line, driven: two lanes, and no car through another one on the way there.
		for (int32 i = 0; i < FField::Num; ++i) Field.Place(i, FField::FirstM - FField::GapM * i, 22.0);
		Field.Middle();
		Field.OneToGo(Class);
		const double Touch = Field.RunLine(8.0);
		TestTrue(FString::Printf(TEXT("they form up without touching (%.1f s)"), Touch), Touch < 0.05);
		TestEqual(TEXT("all but the last car in a lane"), Field.HowManyAside(Last), Last);
	}

	// Every car has its flag, and nobody touches the menu.
	Set(CoolDown, 0);
	Field.Finish(80.0);
	Field.Cool(20.0);
	TestTrue(TEXT("the 4.3 way: they race on"), Field.CapOf(3) > 1.0e8 && Field.HomeCars() == 0);
	Set(CoolDown, 1);
	Field.Cool(20.0);
	TestTrue(FString::Printf(TEXT("they slow down (%.0f m/s)"), Field.CapOf(3)), Field.CapOf(3) < 55.0);
	TestEqual(TEXT("and are still there"), Field.HomeCars(), 0);
	Field.Cool(120.0);
	TestEqual(TEXT("a lap later they have left"), Field.HomeCars(), FField::Num);
	TestEqual(TEXT("the results keep every car"), Field.Placed(), FField::Num);

	Set(WaveOff, Was[0]);
	Set(Care, Was[1]);
	Set(CoolDown, Was[2]);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCareMistakesTest, "OSDS.Gameplay.RaceCare.SmallMistakes", CareTestFlags)
bool FOsdsRaceCareMistakesTest::RunTest(const FString& Parameters)
{
	// Ten minutes alone on the track: a Rookie runs a little wide now and then, stays on the road and loses nothing but time.
	constexpr double Width = 13.0, Edge = 0.5 * Width - 1.3;
	FOsdsRacingLine Line;
	if (!TestTrue(TEXT("a line"), CareLoop(Line, Width))) return false;
	const FOsdsLineCar Car = CareCar();
	struct FResult { int32 Slips = 0; double FarM = 0.0, WayM = 0.0; };
	auto Run = [&](int32 Level, bool bMayErr, double EdgeM)
	{
		FResult Out;
		FOsdsRaceDriver Driver;
		Driver.Init(&Line, Car, FOsdsRaceSkill::ForLevel(Level), CareBaseM, CareLockRad, 77u);
		FCareBody B;
		int32 At = Line.Nearest(FVector2d(200.0, 0.0));
		B.P = Line.Line[At];
		const FVector2d Way = Line.Line[At + 1] - Line.Line[At];
		B.Heading = FMath::Atan2(Way.Y, Way.X);
		B.V = 30.0;
		for (double T = 0.0; T < 600.0; T += CareDt)
		{
			At = Line.Nearest(B.P, At);
			Out.FarM = FMath::Max(Out.FarM, FMath::Abs((B.P - Line.Centre[At]) | Line.Left[At]));
			FOsdsRaceDriverView View = CareView(B);
			View.EdgeM = EdgeM;
			View.bMayErr = bMayErr;
			B.Step(Driver.Drive(View, CareDt), Car);
			Out.WayM += B.V * CareDt;
		}
		Out.Slips = Driver.GetSlips();
		return Out;
	};
	const FResult Clean = Run(1, false, Edge), Rookie = Run(1, true, Edge), Club = Run(3, true, Edge);
	AddInfo(FString::Printf(TEXT("RACECARE a Rookie alone for 10 min: %d small mistakes, %.2f m from the centre at most (%.2f without), %.0f m driven (%.0f without)"),
		Rookie.Slips, Rookie.FarM, Clean.FarM, Rookie.WayM, Clean.WayM));
	TestEqual(TEXT("switched off, or with a car near: none"), Clean.Slips, 0);
	TestTrue(FString::Printf(TEXT("a Rookie makes a few (%d)"), Rookie.Slips), Rookie.Slips >= 4 && Rookie.Slips <= 20);
	TestEqual(TEXT("a Club driver none"), Club.Slips, 0);
	TestTrue(TEXT("it stays on the road"), Rookie.FarM < 0.5 * Width - 0.8 && Rookie.FarM < Clean.FarM + 1.0);
	TestTrue(TEXT("it goes on racing"), Rookie.WayM > 0.9 * Clean.WayM);
	TestEqual(TEXT("without the track's edge known (osds.Race.SteadyHands 0): none"), Run(1, true, 0.0).Slips, 0);
	return true;
}

#endif

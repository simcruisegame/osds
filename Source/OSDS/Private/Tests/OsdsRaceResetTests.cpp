// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Async/TaskGraphInterfaces.h"
#include "Engine/World.h"
#include "Gameplay/OsdsRaceControl.h"
#include "Gameplay/OsdsRaceReset.h"
#include "Gameplay/OsdsRaceSeries.h"
#include "Gameplay/OsdsRaceStart.h"
#include "Gameplay/OsdsRaceSubsystem.h"
#include "Math/RandomStream.h"
#include "Tests/VehicleBenches.h"
#include "Tests/VehicleBenchWorld.h"
#include "Vehicle/OsdsUnits.h"
#include "Vehicle/OsdsVehicle.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldSubsystem.h"

namespace
{
	constexpr EAutomationTestFlags ResetTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceSafeResetTest, "OSDS.Gameplay.Race.SafeReset", ResetTestFlags)
bool FOsdsRaceSafeResetTest::RunTest(const FString& Parameters)
{
	const double Lap = 4000.0, Dt = 1.0 / 60.0;
	auto At = [](double S, double Mps) { FOsdsResetCar C; C.S = S; C.SpeedMps = Mps; return C; };
	TestTrue(TEXT("an empty track is free"), FOsdsSafeReset::IsFree(100.0, Lap, {}));
	TestFalse(TEXT("a car 200 m behind at 60 m/s is 3.3 s away"), FOsdsSafeReset::IsFree(1000.0, Lap, { At(800.0, 60.0) }));
	TestTrue(TEXT("300 m behind it is 5 s away"), FOsdsSafeReset::IsFree(1000.0, Lap, { At(700.0, 60.0) }));
	TestFalse(TEXT("a car behind across the line counts"), FOsdsSafeReset::IsFree(50.0, Lap, { At(3900.0, 60.0) }));
	TestTrue(TEXT("a car 20 m past does not"), FOsdsSafeReset::IsFree(1000.0, Lap, { At(1020.0, 60.0) }));
	TestFalse(TEXT("a car stopped 10 m on does"), FOsdsSafeReset::IsFree(1000.0, Lap, { At(1010.0, 0.0) }));
	TestTrue(TEXT("a spot with a car on it moves back"), FOsdsSafeReset::ClearSpot(1000.0, 0.0, Lap, { At(1000.0, 0.0) }) < 995.0);

	// A pack that never leaves a gap: back after 8 s, not sooner and not never.
	{
		FOsdsSafeReset Reset;
		Reset.Ask();
		double Waited = 0.0;
		while (Waited < 20.0 && !Reset.Step(Dt, 1000.0, Lap, { At(990.0, 0.0) })) Waited += Dt;
		TestTrue(FString::Printf(TEXT("the wait ends at 8 s (%.2f)"), Waited), FMath::Abs(Waited - FOsdsSafeReset::MaxWaitS) < 0.1);
		TestFalse(TEXT("and is over"), Reset.IsWaiting());
	}

	// The driver gets going while waiting: a second at speed on the track and the reset is off.
	{
		FOsdsSafeReset Reset;
		TestFalse(TEXT("not waiting, nothing to call off"), Reset.DroveOn(5.0, 40.0, true));
		Reset.Ask();
		for (int32 i = 0; i < 120; ++i) Reset.DroveOn(Dt, 40.0, false);
		for (int32 i = 0; i < 120; ++i) Reset.DroveOn(Dt, 3.0, true);
		for (int32 i = 0; i < 40; ++i) Reset.DroveOn(Dt, 40.0, true);
		TestTrue(TEXT("fast off the track, slow on it, or for a moment: still waiting"), Reset.IsWaiting());
		Reset.DroveOn(Dt, 3.0, true);
		int32 Off = 0;
		for (int32 i = 0; i < 70; ++i) Off += Reset.DroveOn(Dt, 40.0, true) ? 1 : 0;
		TestTrue(TEXT("a second at speed: off, once"), Off == 1 && !Reset.IsWaiting());
		TestFalse(TEXT("and it never fires later"), Reset.Step(20.0, 1000.0, Lap, {}));
		Reset.Ask();
		Reset.Cancel();
		TestFalse(TEXT("cancelled by the button, nor then"), Reset.Step(20.0, 1000.0, Lap, {}));
	}

	// 100 resets in a 12-car field: eleven others lapping at 45 to 75 m/s, in packs and strung out.
	FRandomStream Rand(20261221);
	int32 RanOut = 0, TooClose = 0;
	for (int32 n = 0; n < 100; ++n)
	{
		TArray<FOsdsResetCar> Others;
		const double PackAt = Rand.FRandRange(0.f, float(Lap));
		for (int32 i = 0; i < 11; ++i)
		{
			const double S = n % 2 == 0 ? PackAt + 14.0 * i + Rand.FRandRange(0.f, 6.f) : double(Rand.FRandRange(0.f, float(Lap)));
			Others.Add(At(FMath::Fmod(S, Lap), Rand.FRandRange(45.f, 75.f)));
		}
		const double Mine = Rand.FRandRange(0.f, float(Lap));
		FOsdsSafeReset Reset;
		Reset.Ask();
		for (int32 Frame = 0; Frame < 1200 && !Reset.Step(Dt, Mine, Lap, Others); ++Frame)
		{
			for (FOsdsResetCar& C : Others) C.S = FMath::Fmod(C.S + C.SpeedMps * Dt, Lap);
		}
		if (!TestFalse(TEXT("the car went back"), Reset.IsWaiting())) return false;
		if (Reset.GetWaitedS() >= FOsdsSafeReset::MaxWaitS)
		{
			++RanOut;
			continue;
		}
		// Measured by running the others on: none reaches the spot within 4 s.
		for (const FOsdsResetCar& C : Others)
		{
			double Gone = 0.0;
			double ToSpot = Mine - C.S;
			if (ToSpot < 0.0) ToSpot += Lap;
			while (Gone < 4.0 && C.SpeedMps * Gone < ToSpot) Gone += Dt;
			if (Gone < 4.0) ++TooClose;
		}
	}
	TestEqual(TEXT("no car put back less than 4 s ahead of another"), TooClose, 0);
	TestTrue(FString::Printf(TEXT("most resets find a gap (%d of 100 waited it out)"), RanOut), RanOut < 50);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceResetBeforeCautionTest, "OSDS.Gameplay.Race.ResetComesBeforeTheCaution", ResetTestFlags)
bool FOsdsRaceResetBeforeCautionTest::RunTest(const FString& Parameters)
{
	if (!TestTrue(TEXT("data/racing loads"), OsdsRaceSeries::EnsureLoaded())) return false;
	const double Lap = 1000.0, Dt = 1.0 / 60.0;
	// A race car stops, on the track or off it, and the pack never leaves a gap: the reset's timer and race control's together.
	for (const EOsdsRaceCarClass Class : { EOsdsRaceCarClass::Formula, EOsdsRaceCarClass::SportsCar })
	{
		for (const bool bOff : { false, true })
		{
			for (const bool bPutBack : { true, false })
			{
				TArray<FOsdsRcCar> Cars;
				for (int32 i = 0; i < 3; ++i)
				{
					FOsdsRcCar C;
					C.Laps = 3;
					C.S = 700.0 - 200.0 * i;
					C.SpeedMps = 40.0;
					C.PlanMps = 60.0;
					Cars.Add(C);
				}
				Cars[2].SpeedMps = 0.0;
				FOsdsResetCar Near;
				Near.S = Cars[2].S + 5.0;
				FOsdsRaceLength Length;
				Length.Share = 1.0;
				Length.Laps = Length.FullLaps = 40;
				FOsdsRaceControl Rc;
				Rc.Reset(OsdsRaceSeries::RulesFor(Class), Length, false, Lap, { 0, 1, 2 }, 20.0);
				double Clock = 0.0, StuckS = 0.0, OffS = 0.0, WaitS = 0.0;
				bool bBack = false;
				while (Clock < 20.0 && !bBack && !Rc.IsNeutral())
				{
					// As in UOsdsRaceSubsystem::TickRacing: race control first, then the driver.
					Clock += Dt;
					Cars[2].bStopped = StuckS > FOsdsCaution::StoppedS;
					Cars[2].bOff = OffS > FOsdsCaution::OffSeenS;
					Rc.Update(Clock, Dt, Cars);
					StuckS += Dt;
					OffS += bOff ? Dt : 0.0;
					// One of the pack drives past close by while it waits.
					const bool bHeld = Clock > 8.0 && Clock < 8.3;
					bBack = bPutBack && FOsdsSafeReset::IsRaceCarDue(StuckS, OffS, bHeld, WaitS) && FOsdsSafeReset::StepRaceCar(Dt, WaitS, Cars[2].S, Lap, { Near });
				}
				const FString Case = FString::Printf(TEXT("class %d, %s, at %.1f s"), int32(Class), bOff ? TEXT("off the track") : TEXT("on the track"), Clock);
				if (bPutBack) TestTrue(TEXT("back before any caution: ") + Case, bBack && !Rc.IsNeutral());
				else TestTrue(TEXT("never put back, it does bring one: ") + Case, Rc.IsNeutral());
			}
		}
	}
	// Held up behind a car from the start, it still gets the longer time; driving on ends a wait.
	double WaitS = 0.0;
	TestFalse(TEXT("held up: not due yet"), FOsdsSafeReset::IsRaceCarDue(FOsdsSafeReset::HeldDueS - 1.0, 0.0, true, WaitS));
	TestTrue(TEXT("held up for long: due"), FOsdsSafeReset::IsRaceCarDue(FOsdsSafeReset::HeldDueS + 1.0, 0.0, true, WaitS));
	WaitS = 2.0;
	TestFalse(TEXT("driving again: not due"), FOsdsSafeReset::IsRaceCarDue(0.0, 0.0, false, WaitS));
	TestEqual(TEXT("and the next wait starts from nothing"), WaitS, 0.0);
	// The race robot's count: a wreck standing past the edge is due as "off" first, and is still a stuck car.
	const double WreckS = FOsdsSafeReset::OffDueS + 0.1;
	TestTrue(TEXT("a wreck past the edge is due"), FOsdsSafeReset::IsRaceCarDue(WreckS, WreckS, false, WaitS));
	TestTrue(TEXT("and counts as stuck"), FOsdsSafeReset::WasStuck(WreckS));
	TestFalse(TEXT("a car still driving off the track counts as off"), FOsdsSafeReset::WasStuck(0.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceRejoinYellowTest, "OSDS.Gameplay.Race.ResetShowsALocalYellow", ResetTestFlags)
bool FOsdsRaceRejoinYellowTest::RunTest(const FString& Parameters)
{
	if (!TestTrue(TEXT("data/racing loads"), OsdsRaceSeries::EnsureLoaded())) return false;
	TArray<FOsdsRcCar> Cars;
	for (int32 i = 0; i < 2; ++i)
	{
		FOsdsRcCar C;
		C.Laps = 3;
		C.S = 700.0 - 200.0 * i;
		C.SpeedMps = 40.0;
		C.PlanMps = 60.0;
		Cars.Add(C);
	}
	Cars[0].bRejoining = true;
	Cars[0].SpeedMps = 1.0;
	FOsdsRaceLength Length;
	Length.Share = 1.0;
	Length.Laps = Length.FullLaps = 40;
	FOsdsRaceControl Rc;
	Rc.Reset(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::Formula), Length, false, 1000.0, { 0, 1 }, 20.0);
	for (int32 i = 1; i <= 200; ++i) Rc.Update(0.1 * i, 0.1, Cars);
	TestTrue(TEXT("the car behind sees a local yellow"), Rc.FlagFor(1) == EOsdsFlag::LocalYellow);
	TestFalse(TEXT("and it never becomes a full caution"), Rc.IsNeutral());
	TestEqual(TEXT("no penalty for the reset"), Rc.PenaltyFor(0), 0.0);
	Cars[0].bRejoining = false;
	for (int32 i = 201; i <= 240; ++i) Rc.Update(0.1 * i, 0.1, Cars);
	TestTrue(TEXT("green again once it is up to speed"), Rc.FlagFor(1) != EOsdsFlag::LocalYellow);
	return true;
}

/** A made-up 1200 m lap whose first straight runs along a real road of the loaded tiles, with one race car and one other on it. */
struct FOsdsRaceResetTestAccess
{
	static constexpr double LapM = 1200.0;
	/** Where the road pose is round the lap (m), and the racing line's distance left of the track's centre. */
	static constexpr double RoadS = 20.0, LineOffM = 0.5;

	UOsdsRaceSubsystem& Race;

	FOsdsRaceResetTestAccess(UOsdsRaceSubsystem& InRace, AOsdsWorldStreamer& Streamer, const FVector& RoadCm, const FVector& AheadCm)
		: Race(InRace)
	{
		Race.BoundStreamer = &Streamer;
		Streamer.GetFrame().WorldCmToLonLat(RoadCm, Race.OriginLon, Race.OriginLat);
		Race.Kx = 111320.0 * FMath::Cos(FMath::DegreesToRadians(Race.OriginLat));
		Race.Ky = 110574.0;
		Race.WidthM = 8.0;
		Race.RaceClock = 100.0;
		// 400 m along the road, 200 m to the left, back, and home: anticlockwise, so the inside is the left.
		const FVector2d Ahead = Race.ToLocal(RoadCm + AheadCm * 1000.0).GetSafeNormal();
		const FVector2d Left(-Ahead.Y, Ahead.X);
		FOsdsRacingLine Line;
		FVector2d At = Ahead * -RoadS;
		for (int32 Leg = 0; Leg < 4; ++Leg)
		{
			const FVector2d Dir = Leg == 0 ? Ahead : Leg == 1 ? Left : Leg == 2 ? -Ahead : -Left;
			const FVector2d Side(-Dir.Y, Dir.X);
			for (int32 i = 0; i < (Leg % 2 == 0 ? 100 : 50); ++i, At += Dir * 4.0)
			{
				Line.S.Add(4.0 * Line.S.Num());
				Line.Centre.Add(At);
				Line.Line.Add(At + Side * LineOffM);
				Line.Left.Add(Side);
				Line.Offset.Add(LineOffM);
			}
		}
		Line.LengthM = LapM;
		Race.Line = MoveTemp(Line);
	}
	~FOsdsRaceResetTestAccess()
	{
		Race.Racers.Reset();
		Race.BoundStreamer.Reset();
	}

	/** The race car stopped on the line at RoadS, due to be put back, and one other car. */
	void Set(AOsdsVehicle& Car, double RoadZCm, const FOsdsResetCar& Other)
	{
		Race.Racers.Reset();
		Race.Racers.SetNum(2);
		Race.Racers[0].Car = &Car;
		Race.Racers[0].Name = TEXT("#7");
		Race.Racers[0].S = RoadS;
		Race.Racers[0].LastZCm = RoadZCm;
		Race.Racers[0].StuckS = FOsdsSafeReset::StuckDueS;
		Race.Racers[1].S = Other.S;
		Race.Racers[1].LateralM = Other.LateralM - LineOffM;
		Race.Racers[1].SpeedMps = Other.SpeedMps;
	}
	/** Steps the subsystem's own reset until it has put the car back; the seconds that took, or -1 after 20 s. */
	double Wait()
	{
		for (int32 i = 1; i <= 200; ++i)
		{
			Race.StepRaceCarReset(Race.Racers[0], LineOffM, false, 0.1f);
			if (Race.Racers[0].RejoinS >= 0.0) return 0.1 * i;
		}
		return -1.0;
	}
	/** Metres past the road pose, metres left of the track's centre, and how far the car faces off the lap's way (deg). */
	FVector Pose(const AOsdsVehicle& Car) const
	{
		const FVector2d Ahead = (Race.Line.Centre[1] - Race.Line.Centre[0]).GetSafeNormal(), P = Race.ToLocal(Car.GetActorLocation());
		const FVector2d Nose = (Race.ToLocal(Car.GetActorLocation() + Car.GetActorForwardVector() * 1000.0) - P).GetSafeNormal();
		return FVector(P | Ahead, P | FVector2d(-Ahead.Y, Ahead.X), FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(Nose | Ahead, -1.0, 1.0))));
	}
	double InsideM() const { return Race.InsideEdgeM(); }
	double LaneM() const { return Race.Racers[0].LaneM; }
	double StuckS() const { return Race.Racers[0].StuckS; }
	/** It has not stood for long, but has lain on the other car for this long (s). */
	void SetLies(double Seconds) { Race.Racers[0].StuckS = 0.0; Race.Racers[0].TangledS = Seconds; }
};

// The rules above are pure; this steps UOsdsRaceSubsystem's own reset of a race car on real ground, and looks at where the car is put (#272).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceCarResetTest, "OSDS.Gameplay.Race.RaceCarIsPutBack", ResetTestFlags)
bool FOsdsRaceCarResetTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Def;
	if (!OsdsLoadBenchCar(*this, TEXT("nb1999"), Def)) return false;
	FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 0.5, false);
	if (!TestTrue(TEXT("bench world"), Bench.IsValid())) return false;
	UOsdsRaceSubsystem* Race = Bench.GetWorld()->GetSubsystem<UOsdsRaceSubsystem>();
	if (!TestNotNull(TEXT("the race subsystem"), Race)) return false;
	// The ground: the bundled Ocean Drive tiles, as in OSDS.Drive.OceanDrive.
	AOsdsWorldStreamer* Streamer = Bench.GetWorld()->SpawnActor<AOsdsWorldStreamer>();
	Streamer->bUseHelper = false;
	Streamer->StartAt(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat, TEXT("test"));
	const FVector Start = Streamer->GetFrame().LonLatToWorldCm(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat);
	const double Began = FPlatformTime::Seconds();
	Bench.RunUntil([&]()
	{
		FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
		FPlatformProcess::Sleep(0.002f);
		return Streamer->AreTilesReadyAround(Start, 1) || FPlatformTime::Seconds() - Began > 240.0;
	}, 1.0e6);
	FVector Road;
	FRotator Heading;
	if (!TestTrue(TEXT("Ocean Drive near the start"), Streamer->FindRoadPose(TEXT("Ocean Drive"), Start, 900.0, Road, Heading))) return false;
	AOsdsVehicle* Car = Bench.SpawnVehicle(Def, OsdsUnits::ToSILength(FVector3d(Road)) + FVector3d(0.0, 0.0, 0.03), nullptr, true);
	if (!TestNotNull(TEXT("the race car"), Car)) return false;

	FOsdsRaceResetTestAccess Lap(*Race, *Streamer, Road, Heading.Vector());
	const double Inside = Lap.InsideM();
	TestTrue(FString::Printf(TEXT("the inside edge is the left, a car's half width in (%.2f m)"), Inside), Inside > 2.0 && Inside < 4.0);
	auto Other = [](double S, double LateralM, double Mps) { FOsdsResetCar C; C.S = S; C.LateralM = LateralM; C.SpeedMps = Mps; return C; };
	auto CheckPose = [&](const TCHAR* Case, double WantAheadM)
	{
		const FVector P = Lap.Pose(*Car);
		AddInfo(FString::Printf(TEXT("RACERESET %s: %.2f m along (want %.1f), %.2f m left (want %.2f), %.1f deg off"), Case, P.X, WantAheadM, P.Y, Inside, P.Z));
		TestTrue(FString::Printf(TEXT("%s: along the lap at the right place (%.2f m, want %.1f)"), Case, P.X, WantAheadM), FMath::Abs(P.X - WantAheadM) < 0.5);
		TestTrue(FString::Printf(TEXT("%s: at the inside edge (%.2f m left, want %.2f)"), Case, P.Y, Inside), FMath::Abs(P.Y - Inside) < 0.3);
		TestTrue(FString::Printf(TEXT("%s: facing the race's way (%.1f deg off)"), Case, P.Z), P.Z < 3.0);
		double Z = 0.0;
		TestTrue(FString::Printf(TEXT("%s: standing on the road"), Case), Streamer->SurfaceHeightAt(Car->GetActorLocation(), Z)
			&& FMath::Abs(Car->GetActorLocation().Z - Z - 100.0 * Def.CollisionShapeCenterYM) < 15.0);
		TestEqual(FString::Printf(TEXT("%s: its lane is the inside edge, from the line"), Case), Lap.LaneM(), Inside - FOsdsRaceResetTestAccess::LineOffM, 0.01);
		TestEqual(FString::Printf(TEXT("%s: no longer stuck"), Case), Lap.StuckS(), 0.0);
	};

	// The other car is 300 m on and driving away: back at once.
	Lap.Set(*Car, Road.Z, Other(320.0, 0.0, 40.0));
	TestEqual(TEXT("an empty road: back in the first step"), Lap.Wait(), 0.1, 0.01);
	CheckPose(TEXT("empty road"), 0.0);

	// One comes by at 40 m/s and stays 2.5 s away (it is not moved here): the wait runs out at 4 s, not the player's 8.
	Lap.Set(*Car, Road.Z, Other(FOsdsRaceResetTestAccess::LapM - 80.0, 0.0, 40.0));
	const double Waited = Lap.Wait();
	TestTrue(FString::Printf(TEXT("a car always coming: back after %.1f s (want %.1f)"), Waited, FOsdsSafeReset::RaceCarWaitS), FMath::Abs(Waited - FOsdsSafeReset::RaceCarWaitS) < 0.25);
	CheckPose(TEXT("car coming"), 0.0);

	// One stands on the very spot at the inside edge: after the wait, the nearest free place behind it.
	Lap.Set(*Car, Road.Z, Other(FOsdsRaceResetTestAccess::RoadS, Inside, 0.0));
	TestTrue(TEXT("a car on the spot: it waits too"), Lap.Wait() > 3.7);
	CheckPose(TEXT("car on the spot"), -8.0);

	// It lies on that car: back after 2 s of it, with no wait for the car under it.
	Lap.Set(*Car, Road.Z, Other(FOsdsRaceResetTestAccess::RoadS, Inside, 0.0));
	Lap.SetLies(2.1);
	TestEqual(TEXT("on top of another car for 2.1 s: back in the first step"), Lap.Wait(), 0.1, 0.01);
	CheckPose(TEXT("on another car"), -8.0);
	Lap.Set(*Car, Road.Z, Other(FOsdsRaceResetTestAccess::RoadS, Inside, 0.0));
	Lap.SetLies(1.5);
	TestTrue(TEXT("for 1.5 s: only the usual rule"), Lap.Wait() > 5.0);
	return true;
}

#endif

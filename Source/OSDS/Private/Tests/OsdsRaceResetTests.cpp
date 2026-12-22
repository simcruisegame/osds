// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsRaceControl.h"
#include "Gameplay/OsdsRaceReset.h"
#include "Gameplay/OsdsRaceSeries.h"
#include "Gameplay/OsdsRaceStart.h"
#include "Math/RandomStream.h"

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

#endif

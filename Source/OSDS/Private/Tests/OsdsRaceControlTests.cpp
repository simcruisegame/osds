// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsRaceControl.h"
#include "Gameplay/OsdsRaceMessages.h"
#include "Gameplay/OsdsRaceSeries.h"

namespace
{
	constexpr EAutomationTestFlags ControlTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	struct FAt { int32 Laps; double S; };

	/** A made-up field on a 1000 m lap, for race control to watch. */
	struct FRcField
	{
		FOsdsRaceControl Rc;
		TArray<FOsdsRcCar> Cars;
		TArray<FOsdsRcEvent> Events;
		double Clock = 0.0;

		/** Cars at (laps, metres round the lap), the first the leader, all at 40 m/s. */
		void Make(std::initializer_list<FAt> At)
		{
			int32 n = 0;
			for (const FAt& P : At)
			{
				FOsdsRcCar C;
				C.Laps = P.Laps;
				C.S = P.S;
				C.SpeedMps = 40.0;
				C.PlanMps = 60.0;
				C.Name = FString::Printf(TEXT("#%d"), n++);
				Cars.Add(C);
			}
		}
		void Start(const FOsdsSeriesRules& Rules, const FOsdsRaceLength& Length, bool bOval)
		{
			TArray<int32> Order;
			for (int32 i = 0; i < Cars.Num(); ++i) Order.Add(i);
			Rc.Reset(Rules, Length, bOval, 1000.0, Order, 20.0);
			Step(0.0);
		}
		void Step(double Dt)
		{
			Clock += Dt;
			Rc.Update(Clock, Dt, Cars);
			TArray<FOsdsRcEvent> New = Rc.TakeEvents();
			for (const FOsdsRcEvent& E : New)
			{
				if (E.Kind == FOsdsRcEvent::EKind::LapCredit && Cars.IsValidIndex(E.Car)) ++Cars[E.Car].Laps;
			}
			Events.Append(New);
		}
		/** Every car one lap on (the field's order kept), then a frame. */
		void Lap()
		{
			for (FOsdsRcCar& C : Cars) ++C.Laps;
			Step(1.0);
		}
		int32 Count(FOsdsRcEvent::EKind Kind) const
		{
			return Events.FilterByPredicate([Kind](const FOsdsRcEvent& E) { return E.Kind == Kind; }).Num();
		}
		bool Said(const TCHAR* Part) const
		{
			return Events.ContainsByPredicate([Part](const FOsdsRcEvent& E) { return E.Text.Contains(Part); });
		}
	};

	FOsdsRaceLength Laps(int32 N, TArray<int32> Stages = {})
	{
		FOsdsRaceLength L;
		L.Share = 1.0;
		L.Laps = L.FullLaps = N;
		L.StageEnds = L.FullStageEnds = Stages;
		return L;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceSeriesLengthTest, "OSDS.Gameplay.RaceRules.LengthShareOfTheRealRace", ControlTestFlags)
bool FOsdsRaceSeriesLengthTest::RunTest(const FString& Parameters)
{
	if (!TestTrue(TEXT("data/racing loads"), OsdsRaceSeries::EnsureLoaded())) return false;
	TestEqual(TEXT("five presets"), OsdsRaceSeries::Presets().Num(), 5);
	TestEqual(TEXT("10 % by default"), OsdsRaceSeries::DefaultPreset(), 10);
	const FOsdsSeriesRules& Nascar = OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::StockCar);
	TestEqual(TEXT("a stock car races to the stock car rules"), Nascar.Id, FString(TEXT("stock")));
	const TArray<FOsdsRaceEvent>& Bristol = OsdsRaceSeries::EventsAt(TEXT("bristol"));
	const TArray<FString>& Ref = OsdsRaceSeries::ReferenceOrder();
	const double BristolKm = 0.533 * 1.609344;
	// The Food City 500: 500 laps, stages ending on laps 125 and 250 (NASCAR 2025 stage lengths).
	const FOsdsRaceLength Full = OsdsRaceSeries::Length(Nascar, Bristol, Ref, true, BristolKm, 100, 0);
	TestEqual(TEXT("Bristol in full: 500 laps"), Full.Laps, 500);
	TestTrue(TEXT("its stages end on 125 and 250"), Full.StageEnds == TArray<int32>({ 125, 250 }));
	const FOsdsRaceLength Tenth = OsdsRaceSeries::Length(Nascar, Bristol, Ref, true, BristolKm, 10, 0);
	TestEqual(TEXT("10 % of Bristol: 50 laps"), Tenth.Laps, 50);
	TestTrue(TEXT("its stages in proportion: 13 and 25"), Tenth.StageEnds == TArray<int32>({ 13, 25 }));
	TestEqual(TEXT("5 % of Bristol: 25 laps"), OsdsRaceSeries::Length(Nascar, Bristol, Ref, true, BristolKm, 5, 0).Laps, 25);
	const FOsdsRaceLength Daytona = OsdsRaceSeries::Length(Nascar, OsdsRaceSeries::EventsAt(TEXT("daytona")), Ref, true, 4.023, 100, 0);
	TestEqual(TEXT("the Daytona 500: 200 laps"), Daytona.Laps, 200);
	const FOsdsRaceLength Custom = OsdsRaceSeries::Length(Nascar, Bristol, Ref, true, BristolKm, 0, 37);
	TestEqual(TEXT("a lap count of the driver's own"), Custom.Laps, 37);
	TestTrue(TEXT("with the stages in proportion"), Custom.StageEnds == TArray<int32>({ 9, 19 }));
	TestEqual(TEXT("no cap at 50 laps"), OsdsRaceSeries::Length(Nascar, Bristol, Ref, true, BristolKm, 0, 400).Laps, 400);

	// FIA B2.5.2: the least whole laps past 305 km; Monaco's 260 km gives its 78 laps.
	TestEqual(TEXT("COTA: 56 laps of 5.513 km"), OsdsRaceSeries::FiaLaps(305.0, 5.513), 56);
	TestEqual(TEXT("Monaco: 78 laps of 3.337 km"), OsdsRaceSeries::FiaLaps(260.0, 3.337), 78);
	const FOsdsSeriesRules& Fia = OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::Formula);
	TestEqual(TEXT("a formula car at Austin, Texas, 10 %: past 30.5 km"), OsdsRaceSeries::Length(Fia, OsdsRaceSeries::EventsAt(TEXT("austin")), Ref, false, 5.513, 10, 0).Laps, 6);

	// IMSA races to a time: 10 % of the Twelve Hours of Sebring is 72 minutes.
	const FOsdsSeriesRules& Imsa = OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::SportsCar);
	const FOsdsRaceLength Sebring = OsdsRaceSeries::Length(Imsa, OsdsRaceSeries::EventsAt(TEXT("sebring")), Ref, false, 6.02, 10, 0);
	TestTrue(TEXT("a sports car race is timed"), Sebring.IsTimed());
	TestEqual(TEXT("72 minutes"), Sebring.TimeLimitS, 4320.0, 1.0);

	// A series with no race at the track: NASCAR at Sebring takes its usual distance, with estimated stages.
	const FOsdsRaceLength NoCup = OsdsRaceSeries::Length(Nascar, OsdsRaceSeries::EventsAt(TEXT("sebring")), Ref, false, 6.02, 100, 0);
	TestTrue(TEXT("a length all the same"), NoCup.Laps > 10);
	TestTrue(TEXT("stages marked as an estimate"), NoCup.bStageEstimate && NoCup.StageEnds.Num() == 2);
	TestEqual(TEXT("the 2026 stage-break rule's 10 laps at 10 %: 1"), OsdsRaceSeries::ScaledMergeLaps(10, 0.1), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlOvertimeTest, "OSDS.Gameplay.RaceRules.LateCautionMeansOvertime", ControlTestFlags)
bool FOsdsRaceControlOvertimeTest::RunTest(const FString& Parameters)
{
	OsdsRaceSeries::EnsureLoaded();
	const FOsdsSeriesRules& Nascar = OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::StockCar);
	{
		// A caution with three laps to go in a 20 lap race: the green would come with none left. Overtime: two laps from the restart.
		FRcField F;
		F.Make({ { 17, 500.0 }, { 17, 450.0 }, { 17, 300.0 } });
		F.Start(Nascar, Laps(20), true);
		F.Rc.ForceNeutral(EOsdsNeutral::Caution, false, F.Cars, 2);
		TestTrue(TEXT("overtime"), F.Rc.IsOvertime());
		TestEqual(TEXT("the race is now 22 laps: green at 20, white, checkered"), F.Rc.GetRaceLaps(), 22);
		F.Lap();  // 18: under caution
		F.Lap();  // 19: one to go
		TestTrue(TEXT("one to go"), F.Rc.IsLastLap());
		F.Rc.Green(F.Clock);
		F.Lap();  // 20: the leader crosses the overtime line (the start/finish line) under green
		TestTrue(TEXT("told it is past the overtime line"), F.Said(TEXT("the next yellow or the finish ends the race")));
		F.Rc.ForceNeutral(EOsdsNeutral::Caution, false, F.Cars, 1);
		TestTrue(TEXT("a caution after the overtime line ends the race"), F.Rc.EndsUnderCaution());
		TestEqual(TEXT("no further attempt"), F.Rc.GetOvertimeAttempts(), 1);
	}
	{
		// A caution before the leader reaches the overtime line: another attempt (unlimited, nascar.com 3 Jul 2024).
		FRcField F;
		F.Make({ { 17, 500.0 }, { 17, 450.0 }, { 17, 300.0 } });
		F.Start(Nascar, Laps(20), true);
		F.Rc.ForceNeutral(EOsdsNeutral::Caution, false, F.Cars, 2);
		F.Lap(); F.Lap();
		F.Rc.Green(F.Clock);
		F.Rc.ForceNeutral(EOsdsNeutral::Caution, false, F.Cars, 1);
		TestEqual(TEXT("a second attempt"), F.Rc.GetOvertimeAttempts(), 2);
		TestEqual(TEXT("two laps from the new restart"), F.Rc.GetRaceLaps(), 19 + 3 + 2);
		TestFalse(TEXT("not over"), F.Rc.EndsUnderCaution());
	}
	{
		// The leader has the white flag: a caution ends the race, the order frozen at the caution.
		FRcField F;
		F.Make({ { 19, 500.0 }, { 19, 450.0 }, { 18, 300.0 } });
		F.Start(Nascar, Laps(20), true);
		F.Rc.ForceNeutral(EOsdsNeutral::Caution, false, F.Cars, 1);
		TestTrue(TEXT("ends under the caution"), F.Rc.EndsUnderCaution());
		TestEqual(TEXT("frozen: the leader first"), F.Rc.GetFrozenOrder().Num() > 0 ? F.Rc.GetFrozenOrder()[0] : -1, 0);
		TestEqual(TEXT("still 20 laps"), F.Rc.GetRaceLaps(), 20);
	}
	{
		// INDYCAR has no overtime: the same late caution finishes the race under yellow (open-wheel rules 7.1.3.3).
		FRcField F;
		F.Make({ { 17, 500.0 }, { 17, 450.0 }, { 17, 300.0 } });
		F.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::OvalOpenWheel), Laps(20), true);
		F.Rc.ForceNeutral(EOsdsNeutral::Caution, false, F.Cars, 2);
		TestFalse(TEXT("no overtime"), F.Rc.IsOvertime());
		TestTrue(TEXT("finishes under yellow"), F.Rc.EndsUnderCaution());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlWordsTest, "OSDS.Gameplay.RaceRules.CautionInPlainWords", ControlTestFlags)
bool FOsdsRaceControlWordsTest::RunTest(const FString& Parameters)
{
	if (!TestTrue(TEXT("data/racing loads"), OsdsRaceSeries::EnsureLoaded())) return false;
	const FOsdsSeriesRules& Stock = OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::StockCar);
	FRcField F;
	F.Make({ { 5, 500.0 }, { 5, 480.0 }, { 5, 460.0 } });
	F.Start(Stock, Laps(40), true);
	TestTrue(TEXT("under green: nothing"), F.Rc.GetNeutralText().IsEmpty());
	F.Cars[2].bStopped = true;
	F.Step(0.1);
	TestEqual(TEXT("why, and how long"), F.Rc.GetNeutralText(), FString(TEXT("#2 has stopped. Green flag in about 3 laps.")));
	F.Lap();
	TestEqual(TEXT("a lap on"), F.Rc.GetNeutralText(), FString(TEXT("#2 has stopped. Green flag in about 2 laps.")));
	F.Lap();
	TestEqual(TEXT("one to go"), F.Rc.GetNeutralText(), FString(TEXT("Green flag at the end of this lap.")));
	F.Rc.Green(F.Clock);
	TestTrue(TEXT("green again: nothing"), F.Rc.GetNeutralText().IsEmpty());

	FRcField End;
	End.Make({ { 39, 500.0 }, { 39, 480.0 }, { 39, 460.0 } });
	End.Start(Stock, Laps(40), true);
	End.Cars[2].bStopped = true;
	End.Step(0.1);
	TestTrue(TEXT("on the last lap: it ends so"), End.Rc.GetNeutralText().Contains(TEXT("ends behind the")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlFreePassTest, "OSDS.Gameplay.RaceRules.FreePassReturnsOneLappedCar", ControlTestFlags)
bool FOsdsRaceControlFreePassTest::RunTest(const FString& Parameters)
{
	OsdsRaceSeries::EnsureLoaded();
	FRcField F;
	// The leader, a lead-lap car, then two lapped cars; the last one stopped and caused the caution.
	F.Make({ { 10, 500.0 }, { 10, 400.0 }, { 9, 450.0 }, { 9, 300.0 } });
	F.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::StockCar), Laps(60), true);
	F.Rc.ForceNeutral(EOsdsNeutral::Caution, false, F.Cars, 3);
	TestEqual(TEXT("the first lapped car gets the free pass"), F.Rc.GetFreePass(), 2);
	F.Lap();
	TestEqual(TEXT("no lap given before one to go"), F.Count(FOsdsRcEvent::EKind::LapCredit), 0);
	F.Lap();
	TestTrue(TEXT("one to go"), F.Rc.IsLastLap());
	TestEqual(TEXT("one lap given"), F.Count(FOsdsRcEvent::EKind::LapCredit), 1);
	TestEqual(TEXT("to that car"), F.Events.FindByPredicate([](const FOsdsRcEvent& E) { return E.Kind == FOsdsRcEvent::EKind::LapCredit; })->Car, 2);
	TestEqual(TEXT("it is on the lead lap"), F.Cars[2].Laps, F.Cars[0].Laps);
	const TArray<FOsdsRcSlot>& Line = F.Rc.GetLineup();
	TestEqual(TEXT("and restarts at the tail"), Line.Num() ? Line.Last().Car : -1, 2);
	TestEqual(TEXT("the leader on the inside of the front row"), Line.Num() ? Line[0].Car : -1, 0);
	TestTrue(TEXT("stock cars restart double file"), Line.ContainsByPredicate([](const FOsdsRcSlot& S) { return S.Lane == 1 && S.BehindM == 0.0; }));
	// The car that caused the caution is not given the pass, though it is lapped too.
	TestEqual(TEXT("one free pass only"), F.Count(FOsdsRcEvent::EKind::LapCredit), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlStageTest, "OSDS.Gameplay.RaceRules.StageEndCautionAtTheScaledLap", ControlTestFlags)
bool FOsdsRaceControlStageTest::RunTest(const FString& Parameters)
{
	OsdsRaceSeries::EnsureLoaded();
	const FOsdsSeriesRules& Nascar = OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::StockCar);
	const double BristolKm = 0.533 * 1.609344;
	{
		// 10 % of Bristol: 50 laps, stage 1 ends on lap 13.
		FRcField F;
		F.Make({ { 11, 500.0 }, { 11, 450.0 }, { 11, 300.0 } });
		F.Start(Nascar, OsdsRaceSeries::Length(Nascar, OsdsRaceSeries::EventsAt(TEXT("bristol")), OsdsRaceSeries::ReferenceOrder(), true, BristolKm, 10, 0), true);
		F.Lap();
		TestFalse(TEXT("green on lap 12"), F.Rc.IsNeutral());
		F.Lap();
		TestEqual(TEXT("stage 1 over on lap 13"), F.Rc.GetStage(), 1);
		TestTrue(TEXT("the stage-end caution"), F.Rc.GetNeutral() == EOsdsNeutral::Caution);
		TestTrue(TEXT("with the green and white checkered"), F.Events.ContainsByPredicate([](const FOsdsRcEvent& E) { return E.Flag == EOsdsFlag::StageEnd; }));
		TestEqual(TEXT("the stage's top ten"), F.Rc.GetStageTop().Num(), 3);
	}
	{
		// 25 %: 125 laps, stage 1 to lap 31; the 2026 stage-break rule's 10 laps scale to 3: a caution on lap 29 ends the stage.
		FRcField F;
		F.Make({ { 29, 500.0 }, { 29, 450.0 }, { 29, 300.0 } });
		const FOsdsRaceLength Len = OsdsRaceSeries::Length(Nascar, OsdsRaceSeries::EventsAt(TEXT("bristol")), OsdsRaceSeries::ReferenceOrder(), true, BristolKm, 25, 0);
		TestEqual(TEXT("stage 1 ends on 31"), Len.StageEnds.Num() ? Len.StageEnds[0] : 0, 31);
		F.Start(Nascar, Len, true);
		F.Rc.ForceNeutral(EOsdsNeutral::Caution, false, F.Cars, 2);
		TestEqual(TEXT("the stage ends at the caution"), F.Rc.GetStage(), 1);
	}
	{
		FRcField F;
		F.Make({ { 20, 500.0 }, { 20, 450.0 }, { 20, 300.0 } });
		F.Start(Nascar, OsdsRaceSeries::Length(Nascar, OsdsRaceSeries::EventsAt(TEXT("bristol")), OsdsRaceSeries::ReferenceOrder(), true, BristolKm, 25, 0), true);
		F.Rc.ForceNeutral(EOsdsNeutral::Caution, false, F.Cars, 2);
		TestEqual(TEXT("11 laps from the stage's end it goes on"), F.Rc.GetStage(), 0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlRetirementTest, "OSDS.Gameplay.RaceRules.RetirementKeepsRaceControlActive", ControlTestFlags)
bool FOsdsRaceControlRetirementTest::RunTest(const FString& Parameters)
{
	FRcField Field;
	Field.Make({ { 0, 900.0 }, { 0, 700.0 }, { 0, 500.0 } });
	Field.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::StockCar), Laps(50), true);
	Field.Cars[1] = FOsdsRcCar();
	Field.Cars[1].bRetired = true;
	Field.Cars[2].bStopped = true;
	Field.Step(1.0);
	TestTrue(TEXT("race control calls a caution after another car retires"), Field.Rc.IsNeutral());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlBlueTest, "OSDS.Gameplay.RaceRules.BlueFlagOnALappedCar", ControlTestFlags)
bool FOsdsRaceControlBlueTest::RunTest(const FString& Parameters)
{
	OsdsRaceSeries::EnsureLoaded();
	{
		// FIA: the leader 20 m behind a car a lap down. Blue, an order; ignored, a penalty.
		FRcField F;
		F.Make({ { 5, 480.0 }, { 4, 500.0 } });
		F.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::Formula), Laps(30), false);
		F.Step(0.1);
		TestEqual(TEXT("blue for the lapped car"), F.Rc.BlueFor(1), 0);
		TestTrue(TEXT("an order (Appendix H 2.5.5 e)"), F.Rc.IsBlueOrder(1));
		TestTrue(TEXT("the flag it sees"), F.Rc.FlagFor(1) == EOsdsFlag::Blue);
		TestEqual(TEXT("none for the leader"), F.Rc.BlueFor(0), (int32)INDEX_NONE);
		for (int32 i = 0; i < 170; ++i) F.Step(0.1);
		TestEqual(TEXT("ignored for 15 s: a penalty"), F.Count(FOsdsRcEvent::EKind::Penalty), 1);
		TestEqual(TEXT("5 s"), F.Rc.PenaltyFor(1), 5.0);
	}
	{
		// NASCAR: the blue with a yellow stripe, advice only.
		FRcField F;
		F.Make({ { 5, 480.0 }, { 4, 500.0 } });
		F.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::StockCar), Laps(30), true);
		F.Step(0.1);
		TestTrue(TEXT("the courtesy flag"), F.Rc.FlagFor(1) == EOsdsFlag::BlueCourtesy);
		for (int32 i = 0; i < 170; ++i) F.Step(0.1);
		TestEqual(TEXT("no penalty"), F.Count(FOsdsRcEvent::EKind::Penalty), 0);
	}
	{
		// INDYCAR: an order on a road course, advice on an oval (7.2.5.1).
		FRcField F;
		F.Make({ { 5, 480.0 }, { 4, 500.0 } });
		F.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::OvalOpenWheel), Laps(30), true);
		F.Step(0.1);
		TestFalse(TEXT("advice on an oval"), F.Rc.IsBlueOrder(1));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlRedTest, "OSDS.Gameplay.RaceRules.RedFlagStopsTheField", ControlTestFlags)
bool FOsdsRaceControlRedTest::RunTest(const FString& Parameters)
{
	OsdsRaceSeries::EnsureLoaded();
	FRcField F;
	F.Make({ { 6, 500.0 }, { 6, 450.0 }, { 6, 300.0 } });
	F.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::OvalOpenWheel), Laps(60), true);
	F.Rc.ForceNeutral(EOsdsNeutral::Red, false, F.Cars);
	TestTrue(TEXT("red"), F.Rc.GetNeutral() == EOsdsNeutral::Red && F.Rc.FlagFor(2) == EOsdsFlag::Red);
	TestFalse(TEXT("no car may pass"), F.Rc.MayPass(1));
	F.Step(1.0);
	TestTrue(TEXT("the field still slowing"), F.Rc.GetStep() == EOsdsNeutralStep::Stopping);
	for (FOsdsRcCar& C : F.Cars) C.SpeedMps = 0.0;
	F.Step(3.0);
	TestTrue(TEXT("stopped in line"), F.Rc.GetStep() == EOsdsNeutralStep::Held);
	TestEqual(TEXT("in the physical order at the red (open-wheel rules 7.7.2.1)"), F.Rc.GetLineup().Num() == 3 ? F.Rc.GetLineup()[1].Car : -1, 1);
	F.Step(FOsdsRaceControl::RedHoldS + 0.5);
	TestTrue(TEXT("resumes behind the pace car"), F.Rc.GetNeutral() == EOsdsNeutral::Caution);
	F.Lap();
	TestTrue(TEXT("one lap, then the restart"), F.Rc.IsLastLap());
	F.Rc.Green(F.Clock);
	TestFalse(TEXT("green"), F.Rc.IsNeutral());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlPassTest, "OSDS.Gameplay.RaceRules.PassingUnderCautionByAnyCar", ControlTestFlags)
bool FOsdsRaceControlPassTest::RunTest(const FString& Parameters)
{
	OsdsRaceSeries::EnsureLoaded();
	{
		// NASCAR: a race car (not the player) passes the car ahead under caution: to the tail (penalty card, yellow column).
		FRcField F;
		F.Make({ { 6, 500.0 }, { 6, 480.0 }, { 6, 470.0 }, { 6, 300.0 } });
		F.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::StockCar), Laps(60), true);
		F.Rc.ForceNeutral(EOsdsNeutral::Caution, false, F.Cars);
		F.Cars[2].S = 490.0;
		F.Step(0.2);
		TestEqual(TEXT("one penalty"), F.Count(FOsdsRcEvent::EKind::Penalty), 1);
		TestTrue(TEXT("restart at the tail"), F.Events.ContainsByPredicate([](const FOsdsRcEvent& E) { return E.Kind == FOsdsRcEvent::EKind::Penalty && E.Car == 2 && E.Penalty == EOsdsPenalty::Tail; }));
		F.Lap(); F.Lap();
		TestEqual(TEXT("at the tail of the restart"), F.Rc.GetLineup().Num() ? F.Rc.GetLineup().Last().Car : -1, 2);
	}
	{
		// FIA: the same pass under the safety car is 5 s.
		FRcField F;
		F.Make({ { 6, 500.0 }, { 6, 480.0 }, { 6, 470.0 } });
		F.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::Formula), Laps(60), false);
		F.Rc.ForceNeutral(EOsdsNeutral::Caution, true, F.Cars);
		F.Cars[2].S = 490.0;
		F.Step(0.2);
		TestEqual(TEXT("5 s"), F.Rc.PenaltyFor(2), 5.0);
	}
	{
		// A restart: a car that passes before its restart line (here locked) jumps it.
		FRcField F;
		F.Make({ { 6, 500.0 }, { 6, 480.0 } });
		F.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::Formula), Laps(60), false);
		F.Cars[1].bPassLocked = true;
		F.Step(0.1);
		F.Cars[1].S = 510.0;
		F.Step(0.1);
		TestEqual(TEXT("jumping the start: 5 s (formula rules B5.11)"), F.Rc.PenaltyFor(1), 5.0);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlSafetyCarTest, "OSDS.Gameplay.RaceRules.SafetyCarLappedCarsAndInThisLap", ControlTestFlags)
bool FOsdsRaceControlSafetyCarTest::RunTest(const FString& Parameters)
{
	OsdsRaceSeries::EnsureLoaded();
	FRcField F;
	F.Make({ { 8, 500.0 }, { 8, 400.0 }, { 7, 450.0 } });
	F.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::Formula), Laps(40), false);
	F.Rc.ForceNeutral(EOsdsNeutral::Caution, true, F.Cars);
	TestTrue(TEXT("a safety car period"), F.Rc.IsSafetyCar() && F.Rc.FlagFor(1) == EOsdsFlag::SafetyCar);
	F.Step(0.0);
	TestTrue(TEXT("SAFETY CAR DEPLOYED"), F.Said(TEXT("SAFETY CAR DEPLOYED")));
	F.Lap();
	F.Lap();
	TestTrue(TEXT("LAPPED CARS MAY NOW OVERTAKE (B5.13.4 c)"), F.Rc.GetStep() == EOsdsNeutralStep::Unlap && F.Said(TEXT("LAPPED CARS MAY NOW OVERTAKE")));
	TestEqual(TEXT("the lapped car has its lap"), F.Cars[2].Laps, F.Cars[0].Laps);
	F.Lap();
	TestTrue(TEXT("SAFETY CAR IN THIS LAP (B5.13.6)"), F.Rc.IsLastLap() && F.Said(TEXT("SAFETY CAR IN THIS LAP")));
	TestEqual(TEXT("the unlapped car at the back of the queue"), F.Rc.GetLineup().Num() ? F.Rc.GetLineup().Last().Car : -1, 2);
	TestEqual(TEXT("single file"), F.Rc.GetLineup().Num() > 1 ? F.Rc.GetLineup()[1].BehindM : 0.0, FOsdsRaceControl::RowGapM);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlVscTest, "OSDS.Gameplay.RaceRules.VirtualSafetyCar", ControlTestFlags)
bool FOsdsRaceControlVscTest::RunTest(const FString& Parameters)
{
	OsdsRaceSeries::EnsureLoaded();
	FRcField F;
	F.Make({ { 3, 500.0 }, { 3, 400.0 }, { 3, 100.0 } });
	F.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::Formula), Laps(40), false);
	// A car off the track for 10 s brings out the VSC (estimate of FIA B5.12.1's call).
	F.Cars[2].bOff = true;
	F.Cars[2].SpeedMps = 0.0;
	F.Step(0.1);
	TestTrue(TEXT("first a local yellow"), F.Rc.FlagFor(2) == EOsdsFlag::LocalYellow && !F.Rc.IsNeutral());
	for (int32 i = 0; i < 110; ++i) F.Step(0.1);
	TestTrue(TEXT("then the VSC"), F.Rc.GetNeutral() == EOsdsNeutral::Vsc);
	TestEqual(TEXT("every car at the VSC's pace"), F.Rc.SpeedShareFor(0), 0.65);
	F.Cars[2].bOff = false;
	F.Cars[2].SpeedMps = 30.0;
	for (int32 i = 0; i < 210; ++i) F.Step(0.1);
	TestTrue(TEXT("VSC ENDING"), F.Said(TEXT("VSC ENDING")));
	for (int32 i = 0; i < 130; ++i) F.Step(0.1);
	TestFalse(TEXT("green 12 s on (B5.12.5)"), F.Rc.IsNeutral());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlWorstHazardTest, "OSDS.Gameplay.RaceRules.CarOnTheTrackBeforeOneOffIt", ControlTestFlags)
bool FOsdsRaceControlWorstHazardTest::RunTest(const FString& Parameters)
{
	OsdsRaceSeries::EnsureLoaded();
	FRcField F;
	F.Make({ { 3, 500.0 }, { 3, 400.0 }, { 3, 100.0 } });
	F.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::Formula), Laps(40), false);
	// Car 1 off the track, and car 2 (a higher index) stopped on the racing line.
	F.Cars[1].bOff = F.Cars[1].bStopped = true;
	F.Cars[2].bStopped = true;
	F.Cars[1].SpeedMps = F.Cars[2].SpeedMps = 0.0;
	for (int32 i = 0; i < 90; ++i) F.Step(0.1);
	TestTrue(TEXT("the safety car after 8 s, not hidden by the car off the track"), F.Rc.GetNeutral() == EOsdsNeutral::Caution && F.Rc.IsSafetyCar());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlVscLimitTest, "OSDS.Gameplay.RaceRules.VirtualSafetyCarHasATimeLimit", ControlTestFlags)
bool FOsdsRaceControlVscLimitTest::RunTest(const FString& Parameters)
{
	OsdsRaceSeries::EnsureLoaded();
	const FOsdsSeriesRules& Rules = OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::Formula);
	TestTrue(TEXT("the limit is in the data, marked as an estimate"), Rules.VscMaxS > FOsdsRaceControl::VscMinS && Rules.Cite.FindRef(TEXT("vsc_max_s")).Contains(TEXT("(estimate)")));
	FRcField F;
	F.Make({ { 3, 500.0 }, { 3, 400.0 }, { 3, 100.0 }, { 3, 50.0 } });
	F.Start(Rules, Laps(40), false);
	// A car parked off the track that never moves (a player who left the pad).
	F.Cars[2].bOff = F.Cars[2].bStopped = true;
	F.Cars[2].SpeedMps = 0.0;
	double VscS = 0.0;
	for (int32 i = 0; i < 6000; ++i)
	{
		F.Step(0.1);
		if (F.Rc.GetNeutral() == EOsdsNeutral::Vsc) VscS += 0.1;
	}
	TestTrue(FString::Printf(TEXT("ten minutes on, the VSC ran once and to its limit (%.0f s)"), VscS), VscS > 0.0 && VscS <= Rules.VscMaxS + FOsdsRaceControl::VscEndingS + 1.0);
	TestEqual(TEXT("called once"), F.Rc.GetCautions(), 1);
	TestFalse(TEXT("racing again"), F.Rc.IsNeutral());
	TestTrue(TEXT("the parked car keeps its local yellow"), F.Rc.FlagFor(2) == EOsdsFlag::DoubleYellow || F.Rc.FlagFor(2) == EOsdsFlag::LocalYellow);
	// Another car stopping on the track is still seen.
	F.Cars[3].bStopped = true;
	F.Cars[3].SpeedMps = 0.0;
	for (int32 i = 0; i < 100; ++i) F.Step(0.1);
	TestTrue(TEXT("a new stopped car brings the safety car"), F.Rc.GetNeutral() == EOsdsNeutral::Caution);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlParkedTest, "OSDS.Gameplay.RaceRules.ParkedOffTheTrackCallsOneCaution", ControlTestFlags)
bool FOsdsRaceControlParkedTest::RunTest(const FString& Parameters)
{
	// A person leaves the wheel off the track in a series without a virtual safety car: one caution, not one after every restart.
	OsdsRaceSeries::EnsureLoaded();
	struct FCase { EOsdsRaceCarClass Class; bool bOval; };
	for (const FCase& Case : { FCase{ EOsdsRaceCarClass::StockCar, true }, FCase{ EOsdsRaceCarClass::StockCar, false }, FCase{ EOsdsRaceCarClass::OvalOpenWheel, false } })
	{
		const FOsdsSeriesRules& Rules = OsdsRaceSeries::RulesFor(Case.Class);
		if (!TestFalse(TEXT("a series without a VSC"), Rules.bVsc)) continue;
		const FString What = FString::Printf(TEXT("%s, %s"), *Rules.Id, Case.bOval ? TEXT("oval") : TEXT("road course"));
		FRcField F;
		F.Make({ { 3, 500.0 }, { 3, 400.0 }, { 3, 100.0 }, { 3, 50.0 } });
		F.Start(Rules, Laps(100), Case.bOval);
		auto Drive = [&F](int32 LapCount)
		{
			for (int32 Lap = 0; Lap < LapCount; ++Lap)
			{
				for (int32 i = 0; i < 200; ++i) F.Step(0.1);
				F.Lap();
				// As the game does when the field reaches the restart.
				if (F.Rc.IsNeutral() && F.Rc.IsLastLap()) F.Rc.Green(F.Clock);
			}
		};
		F.Cars[2].bOff = F.Cars[2].bStopped = true;
		F.Cars[2].SpeedMps = 0.0;
		Drive(30);
		TestEqual(FString::Printf(TEXT("%s: one caution in 30 laps"), *What), F.Rc.GetCautions(), 1);
		TestFalse(FString::Printf(TEXT("%s: racing again"), *What), F.Rc.IsNeutral());
		// It drives on, and is parked off the track again: that is seen again.
		F.Cars[2].bOff = F.Cars[2].bStopped = false;
		F.Cars[2].SpeedMps = 40.0;
		Drive(1);
		F.Cars[2].bOff = F.Cars[2].bStopped = true;
		F.Cars[2].SpeedMps = 0.0;
		Drive(15);
		TestEqual(FString::Printf(TEXT("%s: parked anew, one more"), *What), F.Rc.GetCautions(), 2);
		// Another car stopped on the track is never overlooked.
		F.Cars[3].bStopped = true;
		F.Cars[3].SpeedMps = 0.0;
		for (int32 i = 0; i < 200; ++i) F.Step(0.1);
		TestTrue(FString::Printf(TEXT("%s: a car stopped on the track brings the caution"), *What), F.Rc.GetNeutral() == EOsdsNeutral::Caution);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlDrivingOffTest, "OSDS.Gameplay.RaceRules.DrivingOffTheTrackCallsNothing", ControlTestFlags)
bool FOsdsRaceControlDrivingOffTest::RunTest(const FString& Parameters)
{
	// A person runs wide, or drives round on the grass: no caution for a car on the move. And a car on its roof on the
	// racing line is not one parked beside the track.
	OsdsRaceSeries::EnsureLoaded();
	TestTrue(TEXT("7 m past the edge is off"), FOsdsCaution::IsPastEdge(-14.5, 15.0));
	TestFalse(TEXT("5 m past it is not yet"), FOsdsCaution::IsPastEdge(12.5, 15.0));
	struct FCase { EOsdsRaceCarClass Class; bool bOval; };
	for (const FCase& Case : { FCase{ EOsdsRaceCarClass::StockCar, true }, FCase{ EOsdsRaceCarClass::StockCar, false }, FCase{ EOsdsRaceCarClass::OvalOpenWheel, true },
		FCase{ EOsdsRaceCarClass::OvalOpenWheel, false }, FCase{ EOsdsRaceCarClass::Formula, false } })
	{
		const FOsdsSeriesRules& Rules = OsdsRaceSeries::RulesFor(Case.Class);
		const FString What = FString::Printf(TEXT("%s, %s"), *Rules.Id, Case.bOval ? TEXT("oval") : TEXT("road course"));
		FRcField F;
		F.Make({ { 3, 500.0 }, { 3, 400.0 }, { 3, 100.0 }, { 3, 50.0 } });
		F.Start(Rules, Laps(100), Case.bOval);
		F.Cars[2].bPlayer = true;
		auto Drive = [&F](int32 LapCount)
		{
			for (int32 Lap = 0; Lap < LapCount; ++Lap)
			{
				for (int32 i = 0; i < 200; ++i) F.Step(0.1);
				F.Lap();
				if (F.Rc.IsNeutral() && F.Rc.IsLastLap()) F.Rc.Green(F.Clock);
			}
		};
		F.Cars[2].bOff = true;
		F.Cars[2].SpeedMps = 40.0;
		for (int32 i = 0; i < 40; ++i) F.Step(0.1);
		TestEqual(FString::Printf(TEXT("%s: run wide for four seconds at 40 m/s: nothing"), *What), F.Rc.GetCautions(), 0);
		F.Cars[2].SpeedMps = 10.0;
		Drive(5);
		TestEqual(FString::Printf(TEXT("%s: five laps' time on the grass at 10 m/s: nothing"), *What), F.Rc.GetCautions(), 0);
		TestFalse(FString::Printf(TEXT("%s: racing"), *What), F.Rc.IsNeutral());
		if (!Case.bOval && Rules.bLocalYellow) TestTrue(FString::Printf(TEXT("%s: a local yellow there"), *What), F.Rc.FlagFor(2) == EOsdsFlag::LocalYellow);
		if (Rules.bVsc) continue;
		// Another car's caution goes green with the player still rolling on the grass; it stops there, and drives on over the grass.
		F.Cars[3].bStopped = true;
		F.Cars[3].SpeedMps = 0.0;
		for (int32 i = 0; i < 200 && !F.Rc.IsNeutral(); ++i) F.Step(0.1);
		TestEqual(FString::Printf(TEXT("%s: another car stops: its caution"), *What), F.Rc.GetCautions(), 1);
		F.Cars[3].bStopped = false;
		F.Cars[3].SpeedMps = 40.0;
		Drive(12);
		TestFalse(FString::Printf(TEXT("%s: green again"), *What), F.Rc.IsNeutral());
		for (int32 Stop = 0; Stop < 3; ++Stop)
		{
			F.Cars[2].bStopped = true;
			F.Cars[2].SpeedMps = 0.0;
			Drive(4);
			F.Cars[2].bStopped = false;
			F.Cars[2].SpeedMps = 10.0;
			Drive(4);
		}
		TestEqual(FString::Printf(TEXT("%s: seen there at the green: nothing more"), *What), F.Rc.GetCautions(), 1);
		// Back on the track and then on its roof on the racing line: a caution, and never raced past as a parked car.
		F.Cars[2].bOff = false;
		F.Cars[2].SpeedMps = 40.0;
		Drive(1);
		F.Cars[2].bOff = FOsdsCaution::IsPastEdge(1.0, 15.0);
		F.Cars[2].bStopped = true;
		F.Cars[2].SpeedMps = 0.0;
		for (int32 i = 0; i < 200 && !F.Rc.IsNeutral(); ++i) F.Step(0.1);
		TestEqual(FString::Printf(TEXT("%s: a car on its roof on the track: a caution"), *What), F.Rc.GetCautions(), 2);
		for (int32 Lap = 0; Lap < 12 && F.Rc.IsNeutral(); ++Lap) Drive(1);
		for (int32 i = 0; i < 200 && !F.Rc.IsNeutral(); ++i) F.Step(0.1);
		TestTrue(FString::Printf(TEXT("%s: still there after a green: the field is slowed for it again"), *What), F.Rc.IsNeutral());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlOwnLapsMergeTest, "OSDS.Gameplay.RaceRules.OwnLapsScaleTheStageRule", ControlTestFlags)
bool FOsdsRaceControlOwnLapsMergeTest::RunTest(const FString& Parameters)
{
	OsdsRaceSeries::EnsureLoaded();
	const FOsdsSeriesRules& Rules = OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::StockCar);
	const FOsdsRaceLength Own = OsdsRaceSeries::Length(Rules, OsdsRaceSeries::EventsAt(TEXT("bristol")), OsdsRaceSeries::ReferenceOrder(), true, 0.533 * 1.609344, 0, 20);
	TestEqual(TEXT("20 of 500 laps"), OsdsRaceSeries::EffectiveShare(Own), 0.04);
	TestEqual(TEXT("the stage merges with a caution in its last lap only"), OsdsRaceSeries::ScaledMergeLaps(Rules.StageBreakMergeLaps, OsdsRaceSeries::EffectiveShare(Own)), 1);
	TestTrue(TEXT("stages end on 5 and 10"), Own.StageEnds == TArray<int32>({ 5, 10 }));
	// The rule in the race: three laps from the stage's end a caution leaves it running; one lap from it, it ends there.
	for (const TPair<int32, int32>& Case : { TPair<int32, int32>(2, 0), TPair<int32, int32>(4, 1) })
	{
		FRcField F;
		F.Make({ { Case.Key, 500.0 }, { Case.Key, 450.0 }, { Case.Key, 300.0 } });
		F.Start(Rules, Own, true);
		F.Rc.ForceNeutral(EOsdsNeutral::Caution, false, F.Cars, 2);
		TestEqual(FString::Printf(TEXT("a caution on lap %d"), Case.Key), F.Rc.GetStage(), Case.Value);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlLocalYellowTest, "OSDS.Gameplay.RaceRules.LocalYellowThenFullCourse", ControlTestFlags)
bool FOsdsRaceControlLocalYellowTest::RunTest(const FString& Parameters)
{
	OsdsRaceSeries::EnsureLoaded();
	FRcField F;
	F.Make({ { 3, 500.0 }, { 3, 330.0 }, { 3, 320.0 }, { 3, 600.0 } });
	F.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::OvalOpenWheel), Laps(40), false);
	// Car 3 stopped on the track at 600 m: double yellows from 350 m.
	F.Cars[3].bStopped = true;
	F.Cars[3].SpeedMps = 0.0;
	F.Step(0.1);
	F.Cars[1].S = 360.0;
	F.Cars[2].S = 355.0;
	F.Step(0.1);
	TestTrue(TEXT("double yellow in the zone"), F.Rc.FlagFor(1) == EOsdsFlag::DoubleYellow);
	TestFalse(TEXT("no passing in it"), F.Rc.MayPass(1));
	TestTrue(TEXT("slow down"), F.Rc.SpeedShareFor(1) < 1.0);
	F.Cars[2].S = 365.0;
	F.Step(0.1);
	TestTrue(TEXT("a pass under the yellow: a drive-through, served as time"), F.Rc.PenaltyFor(2) > 0.0);
	for (int32 i = 0; i < 90; ++i) F.Step(0.1);
	TestTrue(TEXT("still stopped: a full course yellow (open-wheel rules 7.2.2.2)"), F.Rc.GetNeutral() == EOsdsNeutral::Caution && !F.Rc.IsSafetyCar());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceControlTimedTest, "OSDS.Gameplay.RaceRules.TimedRaceEndsAfterTheTime", ControlTestFlags)
bool FOsdsRaceControlTimedTest::RunTest(const FString& Parameters)
{
	OsdsRaceSeries::EnsureLoaded();
	FRcField F;
	F.Make({ { 0, 500.0 }, { 0, 400.0 } });
	FOsdsRaceLength Len;
	Len.Share = 0.1;
	Len.TimeLimitS = 100.0;
	F.Start(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::SportsCar), Len, false);
	TestTrue(TEXT("no lap count yet"), F.Rc.GetRaceLaps() > 1000);
	F.Cars[0].Laps = 4;
	F.Cars[1].Laps = 4;
	F.Step(101.0);
	TestTrue(TEXT("time up"), F.Rc.IsTimeUp());
	// The words go through the queue behind a yellow that still waits: both are shown.
	const FOsdsRcEvent* Told = F.Events.FindByPredicate([](const FOsdsRcEvent& E) { return E.Text.StartsWith(TEXT("Time is up")); });
	if (!TestNotNull(TEXT("the driver is told"), Told)) return false;
	FOsdsRaceMessages Queue;
	Queue.Add(EOsdsRaceMessage::News, TEXT("news"), 3.0);
	Queue.Step(0.1);
	Queue.Add(EOsdsRaceMessage::Flag, TEXT("yellow"), 5.0);
	Queue.Step(0.1);
	Queue.Add(Told->Say, Told->Text, Told->Seconds, Told->ExpireS);
	bool bYellow = false, bTime = false;
	for (int32 i = 0; i < 100; ++i)
	{
		Queue.Step(0.1);
		bYellow |= Queue.GetShown() == TEXT("yellow");
		bTime |= Queue.GetShown() == Told->Text;
	}
	TestTrue(TEXT("a waiting yellow is not dropped by it"), bYellow && bTime);
	TestEqual(TEXT("the leader's next crossing ends it"), F.Rc.GetRaceLaps(), 5);
	return true;
}

#endif

// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsRaceRules.h"

namespace
{
	constexpr EAutomationTestFlags RulesTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	OsdsRaceRules::FEntry Running(int32 Laps, double ProgressM)
	{
		OsdsRaceRules::FEntry E;
		E.Laps = Laps;
		E.ProgressM = ProgressM;
		return E;
	}

	OsdsRaceRules::FEntry Finished(int32 Laps, double FinishS)
	{
		OsdsRaceRules::FEntry E;
		E.Laps = Laps;
		E.ProgressM = Laps * 1000.0;
		E.FinishS = FinishS;
		return E;
	}

	/** Steps a car through FOsdsTrackLimits for Seconds at 60 Hz: round the lap and driven per second, its distance from the centre. */
	EOsdsLimitsEvent Excursion(FOsdsTrackLimits& Limits, double Seconds, double RoundMps, double DrivenMps, double FromCentreM, double WidthM)
	{
		const double Dt = 1.0 / 60.0;
		for (double T = 0.0; T < Seconds; T += Dt) Limits.Update(RoundMps * Dt, DrivenMps * Dt, FromCentreM, WidthM);
		// Back on the track: the excursion is judged.
		return Limits.Update(DrivenMps * Dt, DrivenMps * Dt, 0.0, WidthM);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceRulesFlagTest, "OSDS.Gameplay.RaceRules.ChequeredFlagForEveryCar", RulesTestFlags)
bool FOsdsRaceRulesFlagTest::RunTest(const FString& Parameters)
{
	using namespace OsdsRaceRules;
	// Three laps. Before the flag a car finishes only on its third lap.
	TestFalse(TEXT("the crossing from the grid never finishes"), FinishesAtCrossing(0, 3, true));
	TestFalse(TEXT("lap 2 of 3, no flag: racing on"), FinishesAtCrossing(2, 3, false));
	TestTrue(TEXT("lap 3 of 3: the leader takes the flag"), FinishesAtCrossing(3, 3, false));
	// Once the flag is out, a lapped car finishes at its next crossing: it does not drive the lap it is down.
	TestTrue(TEXT("a car a lap down finishes at its next crossing once the flag is out"), FinishesAtCrossing(2, 3, true));
	TestTrue(TEXT("two laps down too"), FinishesAtCrossing(1, 3, true));

	// The white flag.
	TestTrue(TEXT("the leader on lap 3 of 3 is on the last lap"), IsOnLastLap(2, 3, 200.0, -1.0, false));
	TestFalse(TEXT("lap 2 of 3 before the white flag"), IsOnLastLap(1, 3, 100.0, -1.0, false));
	TestTrue(TEXT("a lapped car that crossed after the white flag is on its last lap"), IsOnLastLap(1, 3, 210.0, 200.0, false));
	TestFalse(TEXT("a lapped car that crossed before the white flag is not"), IsOnLastLap(1, 3, 190.0, 200.0, false));
	TestTrue(TEXT("every running car once the flag is out"), IsOnLastLap(1, 3, 190.0, 200.0, true));
	TestTrue(TEXT("a one-lap race is the last lap from the start"), IsOnLastLap(0, 1, 0.0, -1.0, false));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceRulesOrderTest, "OSDS.Gameplay.RaceRules.ClassificationByLapsThenTime", RulesTestFlags)
bool FOsdsRaceRulesOrderTest::RunTest(const FString& Parameters)
{
	using namespace OsdsRaceRules;
	// Before the flag: by distance raced.
	TestTrue(TEXT("further round is ahead"), IsAhead(Running(1, 1500.0), Running(1, 1400.0), false));

	// The winner has finished three laps at 300 s. P2 is on its last lap (2 done). A lapped car crosses at
	// 301 s with 2 laps and finishes: it must not jump ahead of P2, which will finish with 3.
	const FEntry Winner = Finished(3, 300.0);
	const FEntry Second = Running(2, 2900.0);
	const FEntry Lapped = Finished(2, 301.0);
	TestTrue(TEXT("the winner ahead of P2"), IsAhead(Winner, Second, true));
	TestTrue(TEXT("P2 on its last lap stays ahead of a lapped car that has taken the flag"), IsAhead(Second, Lapped, true));
	TestFalse(TEXT("and not the other way"), IsAhead(Lapped, Second, true));
	TestEqual(TEXT("P2 will finish with 3 laps"), FinalLaps(Second, true), 3);
	TestEqual(TEXT("before the flag a running car counts the laps it has done"), FinalLaps(Second, false), 2);

	// P2 finishes at 305 s: three laps, behind the winner on time, ahead of the lapped car on laps.
	const FEntry SecondDone = Finished(3, 305.0);
	TestTrue(TEXT("same laps: the lower time ahead"), IsAhead(Winner, SecondDone, true));
	TestTrue(TEXT("more laps ahead of a lower time"), IsAhead(SecondDone, Lapped, true));
	// A penalty is in the finishing time: a car first over the line with 5 s added drops behind one 2 s back.
	TestTrue(TEXT("the time with penalties sets the order"), IsAhead(Finished(3, 302.0), Finished(3, 300.0 + 5.0), true));
	// On the same final laps, a car that has finished is ahead of one still out.
	TestTrue(TEXT("finished ahead of still running on the same laps"), IsAhead(Finished(3, 310.0), Running(2, 2990.0), true));

	TestEqual(TEXT("no laps down"), LapsDownText(0), FString());
	TestEqual(TEXT("one lap down"), LapsDownText(1), FString(TEXT("+1 lap")));
	TestEqual(TEXT("laps down"), LapsDownText(3), FString(TEXT("+3 laps")));

	TestEqual(TEXT("fastest lap: the lowest set best lap"), FastestLap({ 0.0, 92.4, 91.8, 95.0 }), 2);
	TestEqual(TEXT("no laps yet: none"), FastestLap({ 0.0, 0.0 }), int32(INDEX_NONE));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceRulesLimitsTest, "OSDS.Gameplay.RaceRules.TrackLimits", RulesTestFlags)
bool FOsdsRaceRulesLimitsTest::RunTest(const FString& Parameters)
{
	const double Width = 12.0;  // half 6 m: wholly off past 6 + 1 + 0.85 = 7.85 m from the centre
	{
		// A cut across the inside of a hairpin: 1.5 s off, 30 m/s round the lap while driving 15 m/s.
		FOsdsTrackLimits L;
		TestTrue(TEXT("a cut that gains is an offence"), Excursion(L, 1.5, 30.0, 15.0, -12.0, Width) == EOsdsLimitsEvent::Warning);
		TestEqual(TEXT("one strike"), L.GetStrikes(), 1);
		TestEqual(TEXT("no time yet"), L.GetPenaltyS(), 0.0);
	}
	{
		// Running wide on the outside of a corner: it drives further than it goes round.
		FOsdsTrackLimits L;
		TestTrue(TEXT("running wide gains nothing"), Excursion(L, 2.0, 20.0, 25.0, 10.0, Width) == EOsdsLimitsEvent::None);
		TestEqual(TEXT("no strike"), L.GetStrikes(), 0);
	}
	{
		// Two wheels over the kerb (centre 7 m out on a 12 m track): part of the car is on the track.
		FOsdsTrackLimits L;
		TestTrue(TEXT("a car partly on the track is not off"), Excursion(L, 1.5, 30.0, 15.0, 7.0, Width) == EOsdsLimitsEvent::None);
	}
	{
		// A wheel-drop and back: a metre or two gained is not an offence.
		FOsdsTrackLimits L;
		TestTrue(TEXT("a small gain is not an offence"), Excursion(L, 0.3, 30.0, 15.0, -9.0, Width) == EOsdsLimitsEvent::None);
	}
	{
		// Four cuts: two warnings, the black and white flag, then 5 s.
		FOsdsTrackLimits L;
		TestTrue(TEXT("cut 1"), Excursion(L, 1.5, 30.0, 15.0, -12.0, Width) == EOsdsLimitsEvent::Warning);
		TestTrue(TEXT("cut 2"), Excursion(L, 1.5, 30.0, 15.0, -12.0, Width) == EOsdsLimitsEvent::Warning);
		TestTrue(TEXT("cut 3: black and white flag"), Excursion(L, 1.5, 30.0, 15.0, -12.0, Width) == EOsdsLimitsEvent::LastWarning);
		TestTrue(TEXT("cut 4: penalty"), Excursion(L, 1.5, 30.0, 15.0, -12.0, Width) == EOsdsLimitsEvent::Penalty);
		TestEqual(TEXT("5 s"), L.GetPenaltyS(), FOsdsTrackLimits::PenaltyPerS);
		TestTrue(TEXT("cut 5: another penalty"), Excursion(L, 1.5, 30.0, 15.0, -12.0, Width) == EOsdsLimitsEvent::Penalty);
		TestEqual(TEXT("10 s"), L.GetPenaltyS(), 2.0 * FOsdsTrackLimits::PenaltyPerS);
		L.Reset();
		TestEqual(TEXT("a new race starts clean"), L.GetStrikes(), 0);
	}
	return true;
}

#endif

// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsHoldRestart.h"

namespace
{
	constexpr EAutomationTestFlags HoldRestartTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;
	using EResult = FOsdsHoldRestart::EResult;

	/** Holds the button from T0 for Seconds at 60 frames a second, then lets go: what happened, in order. */
	TArray<EResult> HoldFor(FOsdsHoldRestart& Hold, double T0, double Seconds)
	{
		TArray<EResult> Out;
		Hold.Press(T0);
		for (double T = T0 + 1.0 / 60.0; T < T0 + Seconds; T += 1.0 / 60.0)
		{
			const EResult R = Hold.Tick(T);
			if (R != EResult::None) Out.Add(R);
		}
		const EResult R = Hold.Release(T0 + Seconds);
		if (R != EResult::None) Out.Add(R);
		return Out;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHoldRestartTapTest, "OSDS.Gameplay.HoldRestart.ATapRecoversOnly", HoldRestartTestFlags)
bool FOsdsHoldRestartTapTest::RunTest(const FString&)
{
	FOsdsHoldRestart Hold;
	for (const double Seconds : { 0.02, 0.1, 0.25, 0.39 })
	{
		const TArray<EResult> Got = HoldFor(Hold, 10.0, Seconds);
		TestTrue(FString::Printf(TEXT("a %.2f s tap recovers once and does not restart"), Seconds), Got.Num() == 1 && Got[0] == EResult::Recover);
		TestEqual(TEXT("no ring after the tap"), Hold.Fraction(10.0 + Seconds + 0.01), 0.f);
	}
	// Nothing happens while the button is up.
	TestEqual(TEXT("idle"), Hold.Tick(100.0), EResult::None);
	TestEqual(TEXT("a release with no press"), Hold.Release(100.0), EResult::None);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHoldRestartHoldTest, "OSDS.Gameplay.HoldRestart.AHoldRestartsOnce", HoldRestartTestFlags)
bool FOsdsHoldRestartHoldTest::RunTest(const FString&)
{
	FOsdsHoldRestart Hold;
	Hold.Press(5.0);
	TestEqual(TEXT("not yet at 0.39 s"), Hold.Tick(5.39), EResult::None);
	TestTrue(TEXT("the ring is nearly full at 0.39 s"), Hold.Fraction(5.39) > 0.95f && Hold.Fraction(5.39) < 1.f);
	TestTrue(TEXT("the ring is half full at 0.2 s"), FMath::IsNearlyEqual(Hold.Fraction(5.2), 0.5f, 0.01f));
	TestEqual(TEXT("restart at 0.4 s"), Hold.Tick(5.4), EResult::Restart);
	TestEqual(TEXT("only once while it stays down"), Hold.Tick(5.6), EResult::None);
	TestEqual(TEXT("the ring is gone after the restart"), Hold.Fraction(5.6), 0.f);
	TestEqual(TEXT("letting go after a restart does not recover"), Hold.Release(6.0), EResult::None);

	// A whole hold, frame by frame: one restart and no recover.
	TArray<EResult> Got = HoldFor(Hold, 20.0, 1.0);
	TestTrue(TEXT("a 1 s hold restarts once, with no recover"), Got.Num() == 1 && Got[0] == EResult::Restart);
	// One very long frame over the whole hold (no Tick between press and release): still a restart, not a recover.
	Hold.Press(30.0);
	TestEqual(TEXT("a hold inside one long frame restarts on release"), Hold.Release(30.7), EResult::Restart);
	// A menu opened over the hold: dropped, nothing done.
	Hold.Press(40.0);
	Hold.Cancel();
	TestEqual(TEXT("a dropped hold does not restart"), Hold.Tick(41.0), EResult::None);
	TestEqual(TEXT("a dropped hold does not recover"), Hold.Release(41.0), EResult::None);
	// The next press starts from nothing.
	Got = HoldFor(Hold, 50.0, 0.1);
	TestTrue(TEXT("a tap after a restart recovers"), Got.Num() == 1 && Got[0] == EResult::Recover);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHoldRestartRaceTest, "OSDS.Gameplay.HoldRestart.AShortHoldNeverRestartsARace", HoldRestartTestFlags)
bool FOsdsHoldRestartRaceTest::RunTest(const FString&)
{
	const double RaceHold = FOsdsHoldRestart::RaceHoldSeconds;
	FOsdsHoldRestart Hold;
	Hold.Press(10.0, RaceHold);
	TestEqual(TEXT("nothing at 0.5 s"), Hold.Tick(10.5), EResult::None);
	TestTrue(TEXT("the ring is half full at 0.5 s"), FMath::IsNearlyEqual(Hold.Fraction(10.5), 0.5f, 0.01f));
	TestEqual(TEXT("let go at 0.5 s: no restart and no reset"), Hold.Release(10.5), EResult::None);
	Hold.Press(20.0, RaceHold);
	TestEqual(TEXT("a tap still resets"), Hold.Release(20.2), EResult::Recover);
	Hold.Press(30.0, RaceHold);
	TestEqual(TEXT("not yet at 0.99 s"), Hold.Tick(30.99), EResult::None);
	TestEqual(TEXT("the question at 1 s"), Hold.Tick(31.01), EResult::Restart);
	TestEqual(TEXT("once"), Hold.Release(31.5), EResult::None);
	// The next press outside a race is back to 0.4 s.
	Hold.Press(40.0);
	TestEqual(TEXT("0.4 s outside a race"), Hold.Tick(40.41), EResult::Restart);
	return true;
}

#endif

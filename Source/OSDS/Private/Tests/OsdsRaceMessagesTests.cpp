// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsRaceControl.h"
#include "Gameplay/OsdsRaceMessages.h"
#include "Gameplay/OsdsRaceSeries.h"

namespace
{
	constexpr EAutomationTestFlags MessagesTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/** Runs the queue for Seconds at 60 frames a second: each text shown and for how long, in order. */
	TArray<TPair<FString, double>> RunQueue(FOsdsRaceMessages& Queue, double Seconds, bool bHold = false, bool bPaused = false)
	{
		TArray<TPair<FString, double>> Out;
		const double Dt = 1.0 / 60.0;
		for (double T = 0.0; T < Seconds; T += Dt)
		{
			Queue.Step(Dt, bHold, bPaused);
			const FString& Text = Queue.GetShown();
			if (Text.IsEmpty()) continue;
			if (Out.Num() == 0 || Out.Last().Key != Text) Out.Emplace(Text, 0.0);
			Out.Last().Value += Dt;
		}
		return Out;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceMessagesQueueTest, "OSDS.Gameplay.RaceMessages.FourInOneFrameAreAllShown", MessagesTestFlags)
bool FOsdsRaceMessagesQueueTest::RunTest(const FString& Parameters)
{
	FOsdsRaceMessages Queue;
	Queue.Add(EOsdsRaceMessage::News, TEXT("news"), 3.0);
	Queue.Add(EOsdsRaceMessage::Order, TEXT("order"), 3.0);
	Queue.Add(EOsdsRaceMessage::Flag, TEXT("flag"), 3.0);
	Queue.Add(EOsdsRaceMessage::Danger, TEXT("danger"), 3.0);
	const TArray<TPair<FString, double>> Seen = RunQueue(Queue, 15.0);
	if (!TestEqual(TEXT("all four"), Seen.Num(), 4)) return false;
	const TCHAR* Order[] = { TEXT("danger"), TEXT("flag"), TEXT("order"), TEXT("news") };
	for (int32 i = 0; i < 4; ++i)
	{
		TestEqual(TEXT("in order of urgency"), Seen[i].Key, FString(Order[i]));
		TestTrue(FString::Printf(TEXT("%s is up at least 2.5 s (%.2f)"), Order[i], Seen[i].Value), Seen[i].Value >= FOsdsRaceMessages::MinShownS - 0.02);
	}
	TestFalse(TEXT("then nothing"), Queue.HasAny());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceMessagesFlagTest, "OSDS.Gameplay.RaceMessages.ANewFlagClearsOldNews", MessagesTestFlags)
bool FOsdsRaceMessagesFlagTest::RunTest(const FString& Parameters)
{
	FOsdsRaceMessages Queue;
	Queue.Add(EOsdsRaceMessage::Flag, TEXT("yellow"), 5.0);
	Queue.Add(EOsdsRaceMessage::News, TEXT("old news"), 3.0);
	Queue.Add(EOsdsRaceMessage::Order, TEXT("your lane"), 3.0);
	RunQueue(Queue, 1.0);
	Queue.Add(EOsdsRaceMessage::Flag, TEXT("green"), 3.0);
	const TArray<TPair<FString, double>> Seen = RunQueue(Queue, 12.0);
	TestEqual(TEXT("yellow, green, the order"), Seen.Num(), 3);
	TestTrue(TEXT("green after the yellow"), Seen.Num() > 1 && Seen[1].Key == TEXT("green"));
	TestFalse(TEXT("the old news is gone"), Seen.ContainsByPredicate([](const TPair<FString, double>& S) { return S.Key == TEXT("old news"); }));

	// The same text again within 10 s is dropped; later it comes.
	FOsdsRaceMessages Twice;
	Twice.Add(EOsdsRaceMessage::News, TEXT("again"), 2.5);
	RunQueue(Twice, 5.0);
	Twice.Add(EOsdsRaceMessage::News, TEXT("again"), 2.5);
	TestEqual(TEXT("not twice within 10 s"), RunQueue(Twice, 6.0).Num(), 0);
	Twice.Add(EOsdsRaceMessage::News, TEXT("again"), 2.5);
	TestEqual(TEXT("after 10 s it is new"), RunQueue(Twice, 3.0).Num(), 1);

	// Behind a menu nothing passes unseen.
	FOsdsRaceMessages Held;
	Held.Add(EOsdsRaceMessage::Flag, TEXT("red"), 3.0);
	TestEqual(TEXT("held"), RunQueue(Held, 8.0, true).Num(), 0);
	TestEqual(TEXT("then shown"), RunQueue(Held, 3.0).Num(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceMessagesExpiryTest, "OSDS.Gameplay.RaceMessages.OldNewsAndHazards", MessagesTestFlags)
bool FOsdsRaceMessagesExpiryTest::RunTest(const FString& Parameters)
{
	auto Has = [](const TArray<TPair<FString, double>>& Seen, const TCHAR* Text)
	{
		return Seen.ContainsByPredicate([Text](const TPair<FString, double>& S) { return S.Key == Text; });
	};
	{
		// A blue flag waiting behind a message when the safety car is called: no longer true. A penalty still is.
		FOsdsRaceMessages Queue;
		Queue.Add(EOsdsRaceMessage::News, TEXT("news"), 3.0);
		RunQueue(Queue, 1.0);
		Queue.Add(EOsdsRaceMessage::Order, TEXT("blue"), 3.0, FOsdsRaceMessages::MomentS);
		Queue.Add(EOsdsRaceMessage::Order, TEXT("penalty"), 3.0);
		RunQueue(Queue, 0.5);
		Queue.Add(EOsdsRaceMessage::Flag, TEXT("safety car"), 5.0);
		const TArray<TPair<FString, double>> Seen = RunQueue(Queue, 12.0);
		TestFalse(TEXT("no blue flag after the safety car"), Has(Seen, TEXT("blue")));
		TestTrue(TEXT("the penalty is still told"), Has(Seen, TEXT("safety car")) && Has(Seen, TEXT("penalty")));
	}
	{
		// With no flag, a blue flag that can be shown in time is.
		FOsdsRaceMessages Queue;
		Queue.Add(EOsdsRaceMessage::News, TEXT("news"), 3.0);
		RunQueue(Queue, 0.1);
		Queue.Add(EOsdsRaceMessage::Order, TEXT("blue"), 3.0, FOsdsRaceMessages::MomentS);
		TestTrue(TEXT("a blue flag behind one message is shown"), Has(RunQueue(Queue, 6.0), TEXT("blue")));
	}
	{
		// The pause menu for 25 s: nothing is lost, news or hazard.
		FOsdsRaceMessages Queue;
		Queue.Add(EOsdsRaceMessage::News, TEXT("overtime"), 3.0);
		Queue.Add(EOsdsRaceMessage::Danger, TEXT("stopped car"), 3.0);
		TestEqual(TEXT("nothing behind the menu"), RunQueue(Queue, 25.0, true, true).Num(), 0);
		const TArray<TPair<FString, double>> Seen = RunQueue(Queue, 8.0);
		TestTrue(TEXT("the news is shown after a long pause"), Has(Seen, TEXT("overtime")));
		TestTrue(TEXT("and the hazard, which stood still too"), Has(Seen, TEXT("stopped car")));
	}
	{
		// A minute behind a screen that lets the race run on: old hazards are gone, news and a fresh hazard are not.
		FOsdsRaceMessages Queue;
		Queue.Add(EOsdsRaceMessage::News, TEXT("overtime"), 3.0);
		Queue.Add(EOsdsRaceMessage::Danger, TEXT("car 1"), 3.0);
		Queue.Add(EOsdsRaceMessage::Danger, TEXT("car 2"), 3.0);
		RunQueue(Queue, 58.0, true);
		Queue.Add(EOsdsRaceMessage::Danger, TEXT("car 2"), 3.0);
		RunQueue(Queue, 2.0, true);
		const TArray<TPair<FString, double>> Seen = RunQueue(Queue, 12.0);
		TestFalse(TEXT("a hazard of a minute ago is not shown"), Has(Seen, TEXT("car 1")));
		TestTrue(TEXT("the same words for a new hazard are"), Has(Seen, TEXT("car 2")));
		TestTrue(TEXT("and the news"), Has(Seen, TEXT("overtime")));
	}
	{
		// A flag that comes behind the screen still replaces the one before it.
		FOsdsRaceMessages Queue;
		Queue.Add(EOsdsRaceMessage::Flag, TEXT("yellow"), 5.0);
		RunQueue(Queue, 10.0, true);
		Queue.Add(EOsdsRaceMessage::Flag, TEXT("green"), 3.0);
		const TArray<TPair<FString, double>> Seen = RunQueue(Queue, 6.0);
		TestTrue(TEXT("only the green"), Seen.Num() == 1 && Seen[0].Key == TEXT("green"));
	}
	{
		// Texts shown just before a minute behind a screen that lets the race run on: they are new again after it.
		FOsdsRaceMessages Queue;
		Queue.Add(EOsdsRaceMessage::Order, TEXT("blue"), 3.0, FOsdsRaceMessages::MomentS);
		TestTrue(TEXT("blue shown"), Has(RunQueue(Queue, 3.1), TEXT("blue")));
		Queue.Add(EOsdsRaceMessage::Flag, TEXT("green"), 2.5);
		TestTrue(TEXT("green shown"), Has(RunQueue(Queue, 3.0), TEXT("green")));
		RunQueue(Queue, 5.0, true);
		Queue.Add(EOsdsRaceMessage::Flag, TEXT("yellow"), 5.0);
		RunQueue(Queue, 55.0, true);
		Queue.Add(EOsdsRaceMessage::Flag, TEXT("green"), 3.0);
		const TArray<TPair<FString, double>> After = RunQueue(Queue, 1.0);
		TestTrue(TEXT("only the new green"), After.Num() == 1 && After[0].Key == TEXT("green"));
		Queue.Add(EOsdsRaceMessage::Order, TEXT("blue"), 3.0, FOsdsRaceMessages::MomentS);
		const TArray<TPair<FString, double>> Later = RunQueue(Queue, 6.0);
		TestTrue(TEXT("the next blue flag is shown"), Has(Later, TEXT("blue")));
		TestFalse(TEXT("the old yellow never is"), Has(Later, TEXT("yellow")));
	}
	{
		// A pause is no time of the race: the same text right after it is still a repeat.
		FOsdsRaceMessages Queue;
		Queue.Add(EOsdsRaceMessage::News, TEXT("news"), 2.5);
		RunQueue(Queue, 3.0);
		RunQueue(Queue, 60.0, true, true);
		Queue.Add(EOsdsRaceMessage::News, TEXT("news"), 2.5);
		TestFalse(TEXT("not twice round a pause"), Queue.HasAny());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRaceMessagesFollowTest, "OSDS.Gameplay.RaceMessages.TheCarToFollow", MessagesTestFlags)
bool FOsdsRaceMessagesFollowTest::RunTest(const FString& Parameters)
{
	if (!TestTrue(TEXT("data/racing loads"), OsdsRaceSeries::EnsureLoaded())) return false;
	TArray<FOsdsRcCar> Cars;
	for (int32 i = 0; i < 4; ++i)
	{
		FOsdsRcCar C;
		C.Laps = 10;
		C.S = 500.0 - 40.0 * i;
		C.SpeedMps = 40.0;
		C.PlanMps = 60.0;
		C.bPlayer = i == 3;
		C.Name = FString::Printf(TEXT("#%d"), i);
		Cars.Add(C);
	}
	FOsdsRaceLength Length;
	Length.Share = 1.0;
	Length.Laps = Length.FullLaps = 60;
	FOsdsRaceControl Rc;
	Rc.Reset(OsdsRaceSeries::RulesFor(EOsdsRaceCarClass::StockCar), Length, true, 1000.0, { 0, 1, 2, 3 }, 20.0);
	Rc.Update(1.0, 0.1, Cars);
	Rc.TakeEvents();
	Rc.ForceNeutral(EOsdsNeutral::Caution, false, Cars, INDEX_NONE);
	TestEqual(TEXT("single file: the car ahead"), Rc.CarToFollow(3), 2);
	TestEqual(TEXT("the first follows the pace car"), Rc.CarToFollow(0), int32(INDEX_NONE));
	Cars[2].bStopped = true;
	Cars[2].SpeedMps = 0.0;
	Rc.Update(2.0, 0.1, Cars);
	TestEqual(TEXT("not a stopped car: the one before it"), Rc.CarToFollow(3), 1);
	Cars[2].bStopped = false;
	Cars[2].SpeedMps = 40.0;
	TArray<FOsdsRcEvent> Events = Rc.TakeEvents();
	TestTrue(TEXT("the yellow names the car to follow"), Events.ContainsByPredicate([](const FOsdsRcEvent& E) { return E.Say == EOsdsRaceMessage::Flag && E.Text.Contains(TEXT("{car}")); }));
	for (int32 Lap = 0; Lap < 2; ++Lap)
	{
		for (FOsdsRcCar& C : Cars) ++C.Laps;
		Rc.Update(3.0 + Lap, 0.1, Cars);
	}
	TestTrue(TEXT("one to go"), Rc.IsLastLap());
	TestEqual(TEXT("two by two"), Rc.GetLineAbreast(), 2);
	const FOsdsRcSlot* Mine = Rc.GetLineup().FindByPredicate([](const FOsdsRcSlot& S) { return S.Car == 3; });
	Events = Rc.TakeEvents();
	const FString Want = Mine && Mine->Lane == 0 ? TEXT("You restart in the inside lane") : TEXT("You restart in the outside lane");
	TestEqual(TEXT("the player is told its own lane, once"), Events.FilterByPredicate([&Want](const FOsdsRcEvent& E) { return E.Text == Want && E.Car == 3 && E.Say == EOsdsRaceMessage::Order; }).Num(), 1);
	const int32 Ahead = Rc.CarToFollow(3);
	const FOsdsRcSlot* Theirs = Rc.GetLineup().FindByPredicate([Ahead](const FOsdsRcSlot& S) { return S.Car == Ahead; });
	TestTrue(TEXT("the car to follow is in the same lane"), !Theirs || !Mine || Theirs->Lane == Mine->Lane);
	return true;
}

#endif

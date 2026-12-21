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
	TArray<TPair<FString, double>> RunQueue(FOsdsRaceMessages& Queue, double Seconds, bool bHold = false)
	{
		TArray<TPair<FString, double>> Out;
		const double Dt = 1.0 / 60.0;
		for (double T = 0.0; T < Seconds; T += Dt)
		{
			Queue.Step(Dt, bHold);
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

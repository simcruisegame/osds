// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsStartSettle.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStartSettleTest, "OSDS.Gameplay.StartSettle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsStartSettleTest::RunTest(const FString&)
{
	// Steps the frames (ms) after the placement; the index of the frame at whose end the screen went, or -1.
	auto GoneAfter = [](const TArray<double>& FramesMs, FOsdsStartSettle& Settle)
	{
		double Clock = 16777216.0 + 100.0;
		Settle.Begin();
		if (Settle.Step(Clock)) return -2; // the end of the placing frame, whatever it took
		for (int32 I = 0; I < FramesMs.Num(); ++I)
		{
			Clock += FramesMs[I] / 1000.0;
			if (Settle.Step(Clock)) return I;
		}
		return -1;
	};
	FOsdsStartSettle S;
	TestFalse(TEXT("off before a start"), S.IsOn());
	TestFalse(TEXT("nothing to end"), S.Step(5.0));

	// Chicago, 2026-12-22: 195 ms after the placing frame, then calm.
	TestEqual(TEXT("the 195 ms frame and two calm ones stay behind the loading screen"), GoneAfter({ 195.0, 24.0, 24.0, 24.0 }, S), 2);
	TestFalse(TEXT("then it is off"), S.IsOn());
	TestTrue(TEXT("calm"), S.IsCalm());
	TestEqual(TEXT("three frames waited"), S.Frames, 3);
	TestEqual(TEXT("the longest is kept for the log"), S.LongestMs, 195.0, 0.01);
	TestFalse(TEXT("a later step does nothing"), S.Step(1.0e9));

	TestEqual(TEXT("two calm frames in a row, not two in all"), GoneAfter({ 20.0, 80.0, 20.0, 60.0, 20.0, 20.0 }, S), 5);
	TestEqual(TEXT("50 ms is not calm"), GoneAfter({ 50.5, 50.5, 50.5 }, S), -1);
	TestTrue(TEXT("still on"), S.IsOn());

	// A slow PC never gets calm frames: the cap lets it drive.
	TArray<double> Slow;
	Slow.Init(100.0, 40);
	const int32 Capped = GoneAfter(Slow, S);
	TestTrue(FString::Printf(TEXT("the cap ends it after about 1.5 s (frame %d)"), Capped), Capped >= 14 && Capped <= 15);
	TestFalse(TEXT("not calm"), S.IsCalm());

	// Travel during the wait, then the next start.
	S.Begin();
	S.Cancel();
	TestFalse(TEXT("cancelled"), S.IsOn());
	TestEqual(TEXT("a new start counts from zero"), GoneAfter({ 20.0, 20.0 }, S), 1);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS

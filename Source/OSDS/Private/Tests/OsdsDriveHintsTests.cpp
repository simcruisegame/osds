// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsDriveHints.h"

namespace
{
	constexpr EAutomationTestFlags DriveHintsTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;
	using EHint = FOsdsDriveHints::EHint;

	struct FHintFrame
	{
		bool bQuiet = false;
		bool bStalled = false;
		double SpeedMps = 20.0;
		double Throttle = 0.0;
		double UpZ = 1.0;
	};

	/** Seconds of one state at 60 frames a second: the times (s from the start) each hint showed. */
	TArray<TPair<double, EHint>> Run(FOsdsDriveHints& Hints, const FHintFrame& F, double Seconds)
	{
		TArray<TPair<double, EHint>> Out;
		for (int32 i = 1; i <= FMath::RoundToInt32(Seconds * 60.0); ++i)
		{
			const EHint H = Hints.Step(1.0 / 60.0, F.bQuiet, F.bStalled, F.SpeedMps, F.Throttle, F.UpZ);
			if (H != EHint::None) Out.Add({ i / 60.0, H });
		}
		return Out;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDriveHintsStallTest, "OSDS.Gameplay.DriveHints.Stall", DriveHintsTestFlags)
bool FOsdsDriveHintsStallTest::RunTest(const FString& Parameters)
{
	FOsdsDriveHints Hints;
	FHintFrame Stalled;
	Stalled.bStalled = true;
	Stalled.SpeedMps = 0.0;
	const auto Shown = Run(Hints, Stalled, 5.0);
	TestEqual(TEXT("a stall shows its hint, then once more 4 s on"), Shown.Num(), 2);
	if (Shown.Num() == 2)
	{
		TestTrue(FString::Printf(TEXT("first after about 0.6 s (%.2f)"), Shown[0].Key), Shown[0].Key >= 0.55 && Shown[0].Key < 0.7);
		TestTrue(TEXT("it is the stall hint"), Shown[0].Value == EHint::Stalled);
	}
	FHintFrame Running;
	TestEqual(TEXT("running again: nothing"), Run(Hints, Running, 3.0).Num(), 0);
	Stalled.bQuiet = true;
	TestEqual(TEXT("under a menu: nothing"), Run(Hints, Stalled, 3.0).Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDriveHintsStuckTest, "OSDS.Gameplay.DriveHints.Stuck", DriveHintsTestFlags)
bool FOsdsDriveHintsStuckTest::RunTest(const FString& Parameters)
{
	FOsdsDriveHints Hints;
	FHintFrame Stopped;
	Stopped.SpeedMps = 0.0;
	TestEqual(TEXT("stopped with no throttle (at a light): nothing"), Run(Hints, Stopped, 10.0).Num(), 0);
	FHintFrame Spinning = Stopped;
	Spinning.Throttle = 1.0;
	Spinning.SpeedMps = 0.4;
	const auto Shown = Run(Hints, Spinning, 6.0);
	TestEqual(TEXT("throttle down and going nowhere: one hint in 6 s"), Shown.Num(), 1);
	if (Shown.Num() == 1)
	{
		TestTrue(FString::Printf(TEXT("after about 4 s (%.2f)"), Shown[0].Key), Shown[0].Key >= 3.95 && Shown[0].Key < 4.1);
		TestTrue(TEXT("it is the stuck hint"), Shown[0].Value == EHint::Stuck);
	}
	FHintFrame Driving;
	Run(Hints, Driving, 1.0);
	FHintFrame OnItsSide = Driving;
	OnItsSide.SpeedMps = 0.0;
	OnItsSide.UpZ = 0.1;
	const auto Side = Run(Hints, OnItsSide, 3.0);
	TestTrue(TEXT("on its side: the hint after 2 s"), Side.Num() == 1 && Side[0].Key >= 1.95 && Side[0].Key < 2.1);
	FHintFrame Quiet = Spinning;
	Quiet.bQuiet = true;
	TestEqual(TEXT("on the grid (quiet): nothing"), Run(Hints, Quiet, 6.0).Num(), 0);
	return true;
}

#endif

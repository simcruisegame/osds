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
		bool bOnGrid = false;
	};

	/** Seconds of one state at 60 frames a second: the times (s from the start) each hint showed. */
	TArray<TPair<double, EHint>> Run(FOsdsDriveHints& Hints, const FHintFrame& F, double Seconds)
	{
		TArray<TPair<double, EHint>> Out;
		for (int32 i = 1; i <= FMath::RoundToInt32(Seconds * 60.0); ++i)
		{
			const EHint H = Hints.Step(1.0 / 60.0, F.bQuiet, F.bStalled, F.SpeedMps, F.Throttle, F.UpZ, F.bOnGrid);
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

// On the grid before the lights go out (#288): a stall is told within a second, standing still with the throttle down is not.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDriveHintsGridTest, "OSDS.Gameplay.DriveHints.OnTheGrid", DriveHintsTestFlags)
bool FOsdsDriveHintsGridTest::RunTest(const FString& Parameters)
{
	FOsdsDriveHints Hints;
	FHintFrame Grid;
	Grid.bOnGrid = true;
	Grid.SpeedMps = 0.0;
	Grid.Throttle = 1.0;
	TestEqual(TEXT("revving on the grid: nothing"), Run(Hints, Grid, 8.0).Num(), 0);
	Grid.bStalled = true;
	const auto Shown = Run(Hints, Grid, 1.0);
	TestTrue(TEXT("a stall in the countdown: its hint within a second"), Shown.Num() == 1 && Shown[0].Value == EHint::Stalled);
	// The lights go out, the engine runs: the stuck count starts then, not on the grid.
	Grid.bStalled = Grid.bOnGrid = false;
	const auto After = Run(Hints, Grid, 4.5);
	TestTrue(TEXT("stuck counts from the start"), After.Num() == 1 && After[0].Value == EHint::Stuck && After[0].Key >= 3.95);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDriveHintsDeviceTest, "OSDS.Gameplay.DriveHints.DeviceWords", DriveHintsTestFlags)
bool FOsdsDriveHintsDeviceTest::RunTest(const FString& Parameters)
{
	auto All = [](EOsdsDriveDevice D)
	{
		TArray<FString> Out;
		for (const bool b : { false, true })
		{
			Out.Add(OsdsDriveHintText::Stalled(D, b));
			Out.Add(OsdsDriveHintText::Stuck(D, b));
			Out.Add(OsdsDriveHintText::Manual(D, b));
		}
		Out.Add(OsdsDriveHintText::Menus(D));
		Out.Add(OsdsDriveHintText::DriveOff(D));
		return Out;
	};
	const TCHAR* PadWords[] = { TEXT("D-pad"), TEXT("RT "), TEXT("RB"), TEXT("LB"), TEXT("hold A"), TEXT("View"), TEXT("Menu") };
	for (const EOsdsDriveDevice D : { EOsdsDriveDevice::Keyboard, EOsdsDriveDevice::Wheel })
	{
		for (const FString& T : All(D)) for (const TCHAR* W : PadWords) TestFalse(FString::Printf(TEXT("no pad button in '%s'"), *T), T.Contains(W, ESearchCase::CaseSensitive));
	}
	for (const FString& T : All(EOsdsDriveDevice::Pad)) for (const TCHAR* W : { TEXT("Tab"), TEXT("Shift "), TEXT("press I"), TEXT("Press R "), TEXT("F4"), TEXT("keyboard") })
	{
		TestFalse(FString::Printf(TEXT("no key in '%s'"), *T), T.Contains(W, ESearchCase::CaseSensitive));
	}
	// The gearbox list: three different choices, and the clutch has this device's own name in the last one and on the first drive's card.
	TestEqual(TEXT("automatic"), OsdsDriveHintText::GearboxOf(false, false), int32(OsdsDriveHintText::Automatic));
	TestEqual(TEXT("manual"), OsdsDriveHintText::GearboxOf(true, true), int32(OsdsDriveHintText::ManualAutoClutch));
	TestEqual(TEXT("manual with your clutch"), OsdsDriveHintText::GearboxOf(true, false), int32(OsdsDriveHintText::ManualOwnClutch));
	for (const EOsdsDriveDevice D : { EOsdsDriveDevice::Keyboard, EOsdsDriveDevice::Pad, EOsdsDriveDevice::Wheel })
	{
		TSet<FString> Names, Notes;
		for (int32 i = 0; i < OsdsDriveHintText::NumGearboxes; ++i)
		{
			Names.Add(OsdsDriveHintText::GearboxName(i));
			Notes.Add(OsdsDriveHintText::GearboxNote(i, D));
		}
		TestTrue(TEXT("three names, three notes"), Names.Num() == 3 && Notes.Num() == 3);
		const FString Clutch = OsdsDriveHintText::ClutchName(D);
		TestTrue(FString::Printf(TEXT("the clutch is named: '%s'"), *Clutch), !Clutch.IsEmpty() && OsdsDriveHintText::GearboxNote(OsdsDriveHintText::ManualOwnClutch, D).Contains(Clutch)
			&& OsdsDriveHintText::ManualHelp(D).Contains(Clutch));
	}
	TestTrue(TEXT("a wheel's clutch is its pedal"), OsdsDriveHintText::ClutchName(EOsdsDriveDevice::Wheel).Contains(TEXT("pedal")));
	// A wheel has no button the game reads for these: the text says where the key is.
	for (const FString& T : { OsdsDriveHintText::Stalled(EOsdsDriveDevice::Wheel, false), OsdsDriveHintText::Stalled(EOsdsDriveDevice::Wheel, true), OsdsDriveHintText::Stuck(EOsdsDriveDevice::Wheel, true) })
	{
		TestTrue(FString::Printf(TEXT("'%s' names the keyboard"), *T), T.Contains(TEXT("keyboard")));
	}
	return true;
}

#endif

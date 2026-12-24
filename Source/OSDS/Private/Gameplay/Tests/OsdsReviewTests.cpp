// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsReview.h"
#include "Presentation/OsdsPresentationProfile.h"

namespace OsdsReviewTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

/** The review's steering and gauge measures: the drawn ratio, lock to lock, and when a needle reads wrong. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsReviewRulesTest, "OSDS.Gameplay.Review.Rules", OsdsReviewTest::Flags)
bool FOsdsReviewRulesTest::RunTest(const FString& Parameters)
{
	// A 15:1 rack drawn both ways, with small angles near the centre left out.
	TArray<FVector2D> Samples;
	for (double Wheel = -30.0; Wheel <= 30.0; Wheel += 1.0)
	{
		Samples.Add(FVector2D(15.0 * Wheel, Wheel));
	}
	Samples.Add(FVector2D(40.0, 0.5));
	TestTrue(TEXT("ratio 15"), FMath::IsNearlyEqual(OsdsReviewRules::SteeringRatio(Samples), 15.0, 1e-6));
	TestEqual(TEXT("no turned samples: 0"), OsdsReviewRules::SteeringRatio({ FVector2D(10.0, 1.0) }), 0.0);
	// An NB Miata: 15:1 at about 36.6 deg of road-wheel lock is about 3.05 turns lock to lock.
	TestTrue(TEXT("lock to lock"), FMath::IsNearlyEqual(OsdsReviewRules::LockToLockTurns(36.6, 15.0), 3.05, 0.01));

	TestFalse(TEXT("1 mph off at 60 is right"), OsdsReviewRules::GaugeIsWrong(61.0, 60.0));
	TestTrue(TEXT("5 mph off at 60 is wrong"), OsdsReviewRules::GaugeIsWrong(65.0, 60.0));
	TestFalse(TEXT("1.5 off at 10 is inside the floor"), OsdsReviewRules::GaugeIsWrong(11.5, 10.0));
	TestTrue(TEXT("a needle at rest while driving is wrong"), OsdsReviewRules::GaugeIsWrong(0.0, 30.0));

	// The tachometer: a steady engine is judged, a revving one is not (the needle's own 0.04 s lag).
	const double Frame = 1.0 / 60.0;
	TestTrue(TEXT("400 rpm/s is steady"), OsdsReviewRules::RpmIsSteady(6000.0 + 400.0 * Frame, 6000.0, Frame));
	TestFalse(TEXT("wheelspin at 5000 rpm/s is not"), OsdsReviewRules::RpmIsSteady(6000.0 + 5000.0 * Frame, 6000.0, Frame));
	TestFalse(TEXT("nor is a lift at 5000 rpm/s"), OsdsReviewRules::RpmIsSteady(6000.0 - 5000.0 * Frame, 6000.0, Frame));
	TestFalse(TEXT("no time passed: not judged"), OsdsReviewRules::RpmIsSteady(6000.0, 6000.0, 0.0));
	TestFalse(TEXT("the lag left at a steady rate is not a wrong needle"), OsdsReviewRules::RpmGaugeIsWrong(6000.0 - 0.04 * OsdsReviewRules::MaxSteadyRpmRate, 6000.0));
	TestFalse(TEXT("140 rpm off at idle is inside the floor"), OsdsReviewRules::RpmGaugeIsWrong(940.0, 800.0));
	TestTrue(TEXT("400 rpm off at 6000 is wrong"), OsdsReviewRules::RpmGaugeIsWrong(5600.0, 6000.0));
	return true;
}

/** Which instruments a car has, from its data: a missing tachometer is not one that was never checked. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsReviewInstrumentsTest, "OSDS.Gameplay.Review.Instruments", OsdsReviewTest::Flags)
bool FOsdsReviewInstrumentsTest::RunTest(const FString& Parameters)
{
	const auto Check = [this](const TCHAR* Car, bool bSpeed, bool bRpm)
	{
		FOsdsCarPresentationProfile Profile;
		FString Error;
		const bool bLoaded = OsdsPresentationProfiles::Load(Car, Profile, Error);
		if (!TestTrue(FString::Printf(TEXT("%s loads: %s"), Car, *Error), bLoaded)) return;
		TestEqual(FString::Printf(TEXT("%s has a speedometer"), Car), OsdsReviewRules::HasSpeedometer(Profile), bSpeed);
		TestEqual(FString::Printf(TEXT("%s has a tachometer"), Car), OsdsReviewRules::HasTachometer(Profile), bRpm);
	};
	Check(TEXT("nb1999"), true, true);
	Check(TEXT("mustang65"), true, false);
	// The speed is on its small screen, the tachometer is a dial.
	Check(TEXT("porsche992"), true, true);
	// The race cars' own cabins (4.5): Otto's speedometer is a dial, Racecar's speed and rev bar are on its screen.
	Check(TEXT("stockcar"), true, true);
	Check(TEXT("nextgenstock"), true, true);
	Check(TEXT("driftcar"), true, true);
	return true;
}

#endif

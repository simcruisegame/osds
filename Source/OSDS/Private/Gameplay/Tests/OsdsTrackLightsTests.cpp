// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Algo/Reverse.h"
#include "Gameplay/OsdsTrackLights.h"
#include "HAL/IConsoleManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsTrackLightsTest, "OSDS.Gameplay.TrackLights",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsTrackLightsTest::RunTest(const FString& Parameters)
{
	TestNotNull(TEXT("osds.Race.TrackLights exists"), IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Race.TrackLights")));
	// Half a mile round and 12 m wide, counterclockwise and then the other way.
	constexpr double StraightM = 200.0, TurnM = 74.0, WidthM = 12.0;
	TArray<FVector2d> Loop;
	for (int32 k = 0; k < 40; ++k) Loop.Add(FVector2d(-0.5 * StraightM + StraightM * k / 40.0, -TurnM));
	for (int32 k = 0; k < 40; ++k) { const double A = -UE_DOUBLE_HALF_PI + UE_DOUBLE_PI * k / 40.0; Loop.Add(FVector2d(0.5 * StraightM + TurnM * FMath::Cos(A), TurnM * FMath::Sin(A))); }
	for (int32 k = 0; k < 40; ++k) Loop.Add(FVector2d(0.5 * StraightM - StraightM * k / 40.0, TurnM));
	for (int32 k = 0; k < 40; ++k) { const double A = UE_DOUBLE_HALF_PI + UE_DOUBLE_PI * k / 40.0; Loop.Add(FVector2d(-0.5 * StraightM + TurnM * FMath::Cos(A), TurnM * FMath::Sin(A))); }
	for (int32 Way = 0; Way < 2; ++Way)
	{
		const TArray<OsdsTrackLights::FLamp> Lamps = OsdsTrackLights::Place(Loop, WidthM);
		TestTrue(FString::Printf(TEXT("a lamp about every 60 m (%d)"), Lamps.Num()), Lamps.Num() >= 13 && Lamps.Num() <= 16);
		for (const OsdsTrackLights::FLamp& Lamp : Lamps)
		{
			const double X = FMath::Max(FMath::Abs(Lamp.AtM.X) - 0.5 * StraightM, 0.0);
			TestTrue(TEXT("each stands outside the track, off the road"), FVector2d(X, Lamp.AtM.Y).Size() > TurnM + 0.5 * WidthM + 3.0);
		}
		double Least = 1.0e9, Most = 0.0, Sum = 0.0;
		for (const FVector2d& P : Loop)
		{
			const double Lux = OsdsTrackLights::LuxAt(Lamps, P);
			Least = FMath::Min(Least, Lux);
			Most = FMath::Max(Most, Lux);
			Sum += Lux / Loop.Num();
		}
		AddInfo(FString::Printf(TEXT("TRACKLIGHTS %d lamps, %.0f lux along the middle, %.0f to %.0f"), Lamps.Num(), Sum, Least, Most));
		TestTrue(TEXT("the track's middle is lit as the eye is set to"), Sum > OsdsTrackLights::AdaptLux && Sum < 2.0 * OsdsTrackLights::AdaptLux);
		TestTrue(TEXT("evenly: no dark gap between two masts"), Least > 0.4 * Sum);
		Algo::Reverse(Loop);
	}
	TestEqual(TEXT("no loop, no lamps"), OsdsTrackLights::Place({}, WidthM).Num(), 0);
	return true;
}

#endif

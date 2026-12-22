// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Components/PostProcessComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsSeatExposure.h"
#include "Environment/OsdsSolarPosition.h"
#include "HAL/IConsoleManager.h"

namespace OsdsSeatExposureTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

// #286: each switch reaches the seat by day and nothing else; both off is the exposure of 4.2.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSeatExposureSwitchTest, "OSDS.Environment.Exposure.SeatSwitches", OsdsSeatExposureTest::Flags)
bool FOsdsSeatExposureSwitchTest::RunTest(const FString&)
{
	IConsoleVariable* Top = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Look.SeatCloseStops"));
	IConsoleVariable* Zero = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Look.SeatBiasZero"));
	if (!TestNotNull(TEXT("SeatCloseStops"), Top) || !TestNotNull(TEXT("SeatBiasZero"), Zero)) return false;
	TestEqual(TEXT("SeatCloseStops is off by default"), FCString::Atof(*Top->GetDefaultValue()), 0.0f);
	TestEqual(TEXT("SeatBiasZero is off by default"), FCString::Atoi(*Zero->GetDefaultValue()), 0);
	const float TopBefore = Top->GetFloat();
	const int32 ZeroBefore = Zero->GetInt();

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsSeatExposureTest"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	AOsdsEnvironment* Env = World->SpawnActor<AOsdsEnvironment>();
	if (TestNotNull(TEXT("environment"), Env))
	{
		struct FBand { float Low, High, Bias; };
		auto At = [&](bool bSeat, bool bDay, float Stops, int32 BiasZero)
		{
			Top->Set(Stops, ECVF_SetByConsole);
			Zero->Set(BiasZero, ECVF_SetByConsole);
			Env->SetDriverView(bSeat);
			// Midday, or night, on the Tail of the Dragon; setting the time sets the exposure.
			Env->SetUtcTime(bDay ? FDateTime(2026, 7, 12, 17, 0) : FDateTime(2026, 7, 13, 5, 0));
			const FPostProcessSettings& S = Env->Camera->Settings;
			return FBand{ S.AutoExposureMinBrightness, S.AutoExposureMaxBrightness, S.AutoExposureBias };
		};
		auto Same = [this](const TCHAR* What, const FBand& A, const FBand& B)
		{
			TestEqual(FString::Printf(TEXT("%s: band low"), What), A.Low, B.Low, 1e-4f);
			TestEqual(FString::Printf(TEXT("%s: band high"), What), A.High, B.High, 1e-4f);
			TestEqual(FString::Printf(TEXT("%s: bias"), What), A.Bias, B.Bias, 1e-4f);
		};
		Env->SetPlace(35.48, -83.93);
		const FBand Seat = At(true, true, 0.0f, 0);
		const FBand Raised = At(true, true, 0.7f, 0);
		TestEqual(TEXT("the seat's band ends 0.7 stops higher"), Raised.High - Seat.High, 0.7f, 1e-3f);
		TestEqual(TEXT("its low end stays"), Raised.Low, Seat.Low, 1e-4f);
		TestEqual(TEXT("its bias stays"), Raised.Bias, Seat.Bias, 1e-4f);
		const FBand NoBias = At(true, true, 0.0f, 1);
		TestEqual(TEXT("no bias from the seat"), NoBias.Bias, 0.0f, 1e-3f);
		TestEqual(TEXT("the band stays then"), NoBias.High, Seat.High, 1e-4f);
		Same(TEXT("outside by day"), At(false, true, 1.0f, 1), At(false, true, 0.0f, 0));
		Same(TEXT("the seat at night"), At(true, false, 1.0f, 1), At(true, false, 0.0f, 0));
	}
	Top->Set(TopBefore, ECVF_SetByConsole);
	Zero->Set(ZeroBefore, ECVF_SetByConsole);
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSeatExposureReadingTest, "OSDS.Environment.Exposure.Reading", OsdsSeatExposureTest::Flags)
bool FOsdsSeatExposureReadingTest::RunTest(const FString&)
{
	using namespace OsdsSeatExposure;
	// The engine's own sum for a scene of EV 14 on average, held at a band's top of 13, with 0.45 stops of bias.
	FReading R;
	R.BandLowEv = 11.5; R.BandHighEv = 13.0; R.BiasStops = 0.45;
	TestTrue(TEXT("a reading"), FromRenderer(FMath::Pow(2.0, 0.45 - 13.0), 0.18 * FMath::Pow(2.0, 14.0), R));
	TestEqual(TEXT("metered"), R.MeteredEv, 14.0, 1e-6);
	TestEqual(TEXT("final"), R.FinalEv, 13.0, 1e-6);
	TestTrue(TEXT("at the band's top: settled"), R.IsSettled());
	R.BandHighEv = 13.7;
	TestFalse(TEXT("the band just moved: not settled"), R.IsSettled());
	TestFalse(TEXT("nothing read back yet"), FromRenderer(0.0, 0.0, R));

	TestEqual(TEXT("across north"), AngleBetweenDeg(350.0, 20.0), 30.0, 1e-6);
	// A road's two directions share one time: the sun ahead of the one is behind the other. Any road in the states has
	// the sun near its line on that day, one way or the other.
	const FDateTime Day(2026, 10, 25);
	for (const FVector2d& Place : { FVector2d(26.30, -98.16), FVector2d(41.73, -93.60), FVector2d(46.90, -97.21) })
	{
		for (double Road = 110.0; Road < 260.0; Road += 30.0)
		{
			const FDateTime T = SunTime(Place.X, Place.Y, Day, Road, true);
			TestTrue(TEXT("one time for both ways"), T == SunTime(Place.X, Place.Y, Day, Road + 180.0, false));
			const FOsdsSkyPosition Sun = FOsdsSolarPosition::Sun(Place.X, Place.Y, T);
			TestTrue(FString::Printf(TEXT("%.1f N, road %.0f: sun %.0f, %.0f up"), Place.X, Road, Sun.AzimuthDeg, Sun.ApparentElevationDeg),
				AngleBetweenDeg(Sun.AzimuthDeg, Road) < 25.0 && Sun.ApparentElevationDeg >= 10.0 && Sun.ApparentElevationDeg <= 55.0);
		}
	}
	return true;
}

#endif

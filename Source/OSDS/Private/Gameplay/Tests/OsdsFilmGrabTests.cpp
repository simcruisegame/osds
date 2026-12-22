// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsFilmCamera.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFilmGrabTest, "OSDS.Gameplay.Film.GrabOnlyAtFullSize",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsFilmGrabTest::RunTest(const FString&)
{
	// The copy never leaves the texture it reads (it did: 1408x858 and 8x8 back buffers against 1920x1080, 2026-12-21),
	// and every picture of a shot has one size.
	const FIntPoint Shot(1920, 1080);
	for (const FIntPoint& Real : { FIntPoint(1920, 1080), FIntPoint(2560, 1440), FIntPoint(1921, 1081), FIntPoint(1408, 858), FIntPoint(1920, 858), FIntPoint(1408, 1440), FIntPoint(8, 8), FIntPoint::ZeroValue })
	{
		const FIntRect Rect = FOsdsFilmCamera::GrabRect(Shot, Real);
		const bool bFits = Real.X >= Shot.X && Real.Y >= Shot.Y;
		const FString What = FString::Printf(TEXT("a %dx%d back buffer"), Real.X, Real.Y);
		TestTrue(What + TEXT(": the shot's size or nothing"), Rect.Size() == (bFits ? Shot : FIntPoint::ZeroValue));
		TestTrue(What + TEXT(": inside the texture"), Rect.Min.X >= 0 && Rect.Min.Y >= 0 && Rect.Max.X <= Real.X && Rect.Max.Y <= Real.Y);
	}
	TestTrue(TEXT("a shot begun minimized takes nothing"), FOsdsFilmCamera::GrabRect(FIntPoint(8, 8), FIntPoint(8, 8)).IsEmpty());
	return true;
}

#endif

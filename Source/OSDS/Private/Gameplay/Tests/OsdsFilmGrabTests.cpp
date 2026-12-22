// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsFilmCamera.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFilmGrabTest, "OSDS.Gameplay.Film.GrabInsideTexture",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsFilmGrabTest::RunTest(const FString&)
{
	// The copy never leaves the texture it reads (it did: 1408x858 and 8x8 back buffers against 1920x1080, 2026-12-21),
	// and a window that changes size in a shot still gives a picture, in the shot's shape. Only a minimized one gives none.
	const FIntPoint Shot(1920, 1080);
	for (const FIntPoint& Real : { FIntPoint(1920, 1080), FIntPoint(2560, 1440), FIntPoint(1921, 1081), FIntPoint(1408, 858), FIntPoint(1920, 858), FIntPoint(1408, 1440), FIntPoint(8, 8), FIntPoint::ZeroValue })
	{
		const FIntRect Rect = FOsdsFilmCamera::GrabRect(Shot, Real);
		const FString What = FString::Printf(TEXT("a %dx%d back buffer"), Real.X, Real.Y);
		TestEqual(What + TEXT(": a picture unless minimized"), !Rect.IsEmpty(), Real.X > 8 && Real.Y > 8);
		if (!Rect.IsEmpty())
		{
			TestTrue(What + TEXT(": not stretched"), FMath::Abs(static_cast<double>(Rect.Width()) * Shot.Y / Shot.X - Rect.Height()) <= 1.0);
			TestTrue(What + TEXT(": as large as fits"), Rect.Width() == Real.X || Rect.Height() == Real.Y);
		}
		TestTrue(What + TEXT(": inside the texture"), Rect.Min.X >= 0 && Rect.Min.Y >= 0 && Rect.Max.X <= Real.X && Rect.Max.Y <= Real.Y);
	}
	TestTrue(TEXT("the shot's own size is taken whole"), FOsdsFilmCamera::GrabRect(Shot, Shot) == FIntRect(FIntPoint::ZeroValue, Shot));
	TestTrue(TEXT("a shot with no size yet takes the whole window"), FOsdsFilmCamera::GrabRect(FIntPoint::ZeroValue, FIntPoint(1408, 858)) == FIntRect(0, 0, 1408, 858));
	TestTrue(TEXT("a shot begun minimized waits for its size"), FOsdsFilmCamera::GrabRect(FIntPoint::ZeroValue, FIntPoint(8, 8)).IsEmpty());
	return true;
}

#endif

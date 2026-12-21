// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsFilmCamera.h"
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFilmGrabTest, "OSDS.Gameplay.Film.GrabOnlyAtFullSize",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsFilmGrabTest::RunTest(const FString&)
{
	// A minimized window's back buffer is 8 x 8: a 1920 x 1080 grab ran past it and crashed the RHI thread (2026-12-21).
	const FIntPoint Shot(1920, 1080);
	TestTrue(TEXT("the window at the shot's size: grab"), FOsdsFilmCamera::CanGrab(Shot, FIntPoint(1920, 1080)));
	TestTrue(TEXT("a bigger window: grab"), FOsdsFilmCamera::CanGrab(Shot, FIntPoint(2560, 1440)));
	TestFalse(TEXT("minimized (8 x 8): hold"), FOsdsFilmCamera::CanGrab(Shot, FIntPoint(8, 8)));
	TestFalse(TEXT("resized smaller (1408 x 719): hold"), FOsdsFilmCamera::CanGrab(Shot, FIntPoint(1408, 719)));
	TestFalse(TEXT("no viewport: hold"), FOsdsFilmCamera::CanGrab(Shot, FIntPoint::ZeroValue));
	return true;
}

#endif

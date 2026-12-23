// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsCameraModels.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLensTrueFovTest, "OSDS.Gameplay.Lens.TrueFov",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsLensTrueFovTest::RunTest(const FString& Parameters)
{
	using namespace OsdsLens;
	const double Aspect = 16.0 / 9.0;
	// A 15.6 in 16:9 laptop seen from 60 cm: 34.5 x 19.4 cm, 2 atan(17.27 / 60) = 32.1 deg across.
	TestEqual(TEXT("15.6 in 16:9 picture height"), ScreenHeightCm(15.6, Aspect), 19.42, 0.02);
	TestEqual(TEXT("15.6 in at 60 cm subtends 32.1 deg"), TrueHorizontalFovDeg(15.6, Aspect, 60.0), 32.11, 0.05);
	// A 27 in monitor at 70 cm and a 55 in TV at 2 m.
	TestEqual(TEXT("27 in at 70 cm"), TrueHorizontalFovDeg(27.0, Aspect, 70.0), FMath::RadiansToDegrees(2.0 * FMath::Atan(0.5 * 27.0 * 2.54 * 16.0 / FMath::Sqrt(337.0) / 70.0)), 1e-9);
	TestEqual(TEXT("a 55 in TV at 2 m subtends 33.9 deg"), TrueHorizontalFovDeg(55.0, Aspect, 200.0), 33.86, 0.05);
	// The camera takes the vertical angle and widens it by the window's aspect: the two must agree.
	for (const double A : {16.0 / 9.0, 16.0 / 10.0, 21.0 / 9.0, 4.0 / 3.0})
	{
		const double Height = ScreenHeightCm(15.6, A);
		const double Across = HorizontalFromVerticalDeg(VerticalFovDeg(EOsdsLens::Screen, Height, 60.0), A);
		TestEqual(FString::Printf(TEXT("true-FOV lens matches the geometry at aspect %.2f"), A), Across, TrueHorizontalFovDeg(15.6, A, 60.0), 0.01);
	}
	// The chase camera keeps its wider view.
	TestTrue(TEXT("chase view is wider than the true FOV"), HorizontalFromVerticalDeg(ChaseVerticalDeg, Aspect) > 60.0);
	return true;
}

// Film stands beside a mountain road stood inside the hill (Big Sur, the Blue Ridge, 2026-12-22): the bank was more than
// the probe's 2 m above the camera.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsCameraGroundTest, "OSDS.Gameplay.Camera.OnTheLand",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsCameraGroundTest::RunTest(const FString& Parameters)
{
	const double Bank = 900.0, Road = 0.0, Low = -500.0, Mountain = 6000.0;
	TestEqual(TEXT("a 9 m bank: on top of it"), OsdsCameraGround::EyeZ(75.0, &Bank, 0.0, &Road, 25.0), 925.0, 1e-9);
	TestEqual(TEXT("over falling ground: where it was"), OsdsCameraGround::EyeZ(75.0, &Low, 0.0, &Road, 25.0), 75.0, 1e-9);
	TestEqual(TEXT("in a tunnel: with the car"), OsdsCameraGround::EyeZ(75.0, &Mountain, 0.0, &Mountain, 25.0), 75.0, 1e-9);
	TestEqual(TEXT("no tile there: where it was"), OsdsCameraGround::EyeZ(75.0, nullptr, 0.0, &Road, 25.0), 75.0, 1e-9);
	return true;
}

#endif

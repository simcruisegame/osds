// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsCameraModels.h"

namespace OsdsDroneViewTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	using FDrone = FOsdsDroneFrame;
	constexpr double Dt = 1.0 / 60.0;

	FTransform At(const FVector2D& PosM, double YawDeg)
	{
		return FTransform(FRotator(0.0, YawDeg, 0.0), FVector(PosM.X * 100.0, PosM.Y * 100.0, 0.0));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDroneViewPlaceTest, "OSDS.Gameplay.DroneView.Place", OsdsDroneViewTest::Flags)
bool FOsdsDroneViewPlaceTest::RunTest(const FString& Parameters)
{
	using namespace OsdsDroneViewTest;
	FDrone Drone;
	FVector Loc, Look;
	double Bank = 0.0;
	// At rest: 5 m behind, 2.2 m up, on the centre line.
	Drone.Update(At(FVector2D(0, 0), 0.0), FVector::ZeroVector, Dt, 1.0, true, Loc, Look, Bank);
	TestEqual(TEXT("rest: 5 m behind"), Loc.X, -500.0, 1.0);
	TestEqual(TEXT("rest: on the centre line"), Loc.Y, 0.0, 1.0);
	TestEqual(TEXT("rest: 2.2 m up"), Loc.Z, 220.0, 1.0);
	TestEqual(TEXT("rest: looks 4 m ahead"), Look.X, 400.0, 1.0);
	// At a steady 40 m/s: 6 m behind, no offset, no bank.
	FVector2D Pos(0, 0);
	const FVector V(4000.0 / 100.0, 0.0, 0.0);
	Drone.Update(At(Pos, 0.0), V, Dt, 1.0, true, Loc, Look, Bank);
	for (int32 i = 0; i < 300; ++i)
	{
		Pos.X += V.X * Dt;
		Drone.Update(At(Pos, 0.0), V, Dt, 1.0, false, Loc, Look, Bank);
	}
	TestEqual(TEXT("fast: 6 m behind"), Loc.X - Pos.X * 100.0, -600.0, 2.0);
	TestEqual(TEXT("fast: level"), Bank, 0.0, 0.01);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDroneViewYawTest, "OSDS.Gameplay.DroneView.YawNoOvershoot", OsdsDroneViewTest::Flags)
bool FOsdsDroneViewYawTest::RunTest(const FString& Parameters)
{
	using namespace OsdsDroneViewTest;
	FDrone Drone;
	FVector Loc, Look;
	double Bank = 0.0;
	// A sudden 90 degree turn of the heading (the worst case) and a frame rate that jitters.
	Drone.Update(At(FVector2D(0, 0), 0.0), FVector::ZeroVector, Dt, 1.0, true, Loc, Look, Bank);
	double MaxDeg = 0.0, Settled = 0.0;
	for (int32 i = 0; i < 400; ++i)
	{
		const double Step = (i % 3 == 0) ? 1.0 / 30.0 : 1.0 / 144.0;
		Drone.Update(At(FVector2D(0, 0), 90.0), FVector::ZeroVector, Step, 1.0, false, Loc, Look, Bank);
		const double Deg = FMath::RadiansToDegrees(Drone.GetYawRad());
		MaxDeg = FMath::Max(MaxDeg, Deg);
		Settled = Deg;
	}
	TestTrue(FString::Printf(TEXT("the yaw never goes past the heading (max %.4f deg)"), MaxDeg), MaxDeg <= 90.0 + 1e-3);
	TestEqual(TEXT("the yaw arrives"), Settled, 90.0, 0.05);
	// Across the +-180 seam it takes the short way.
	Drone.Update(At(FVector2D(0, 0), 170.0), FVector::ZeroVector, Dt, 1.0, true, Loc, Look, Bank);
	for (int32 i = 0; i < 400; ++i) Drone.Update(At(FVector2D(0, 0), -170.0), FVector::ZeroVector, Dt, 1.0, false, Loc, Look, Bank);
	TestEqual(TEXT("across the seam: arrives at -170"), FMath::RadiansToDegrees(FMath::UnwindRadians(Drone.GetYawRad())), -170.0, 0.05);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDroneViewSpringTest, "OSDS.Gameplay.DroneView.SpringAndBankLimits", OsdsDroneViewTest::Flags)
bool FOsdsDroneViewSpringTest::RunTest(const FString& Parameters)
{
	using namespace OsdsDroneViewTest;
	for (const double Motion : { 1.0, 0.5, 0.0 })
	{
		FDrone Drone;
		FVector Loc, Look;
		double Bank = 0.0, MaxOffset = 0.0, MaxBank = 0.0, LastBank = 0.0;
		FVector2D Pos(0, 0);
		double Yaw = 0.0;
		FVector V(30.0, 0.0, 0.0);
		Drone.Update(At(Pos, Yaw), V, Dt, Motion, true, Loc, Look, Bank);
		// A hard right turn at 30 m/s (3 g, past any road car), then a 1.5 g stop.
		for (int32 i = 0; i < 600; ++i)
		{
			if (i < 300)
			{
				Yaw += FMath::RadiansToDegrees(3.0 * 9.80665 / 30.0) * Dt;
				V = FRotator(0.0, Yaw, 0.0).RotateVector(FVector(30.0, 0.0, 0.0));
			}
			else
			{
				V = V.GetSafeNormal() * FMath::Max(V.Size() - 1.5 * 9.80665 * Dt, 0.0);
			}
			Pos += FVector2D(V.X, V.Y) * Dt;
			Drone.Update(At(Pos, Yaw), V, Dt, Motion, false, Loc, Look, Bank);
			MaxOffset = FMath::Max(MaxOffset, Drone.GetSprungM().Size());
			MaxBank = FMath::Max(MaxBank, FMath::Abs(Bank));
			if (i == 250) LastBank = Bank;
		}
		const FString Tag = FString::Printf(TEXT("motion %.1f"), Motion);
		TestTrue(FString::Printf(TEXT("%s: offset %.3f m within %.2f m"), *Tag, MaxOffset, 0.6 * Motion), MaxOffset <= 0.6 * Motion + 1e-6);
		TestTrue(FString::Printf(TEXT("%s: bank %.3f deg within %.1f deg"), *Tag, MaxBank, 4.0 * Motion), MaxBank <= 4.0 * Motion + 1e-6);
		if (Motion > 0.0)
		{
			TestTrue(FString::Printf(TEXT("%s: banks right into the right turn (%.2f deg)"), *Tag, LastBank), LastBank > 0.5 * Motion);
			TestTrue(FString::Printf(TEXT("%s: the spring moves (%.3f m)"), *Tag, MaxOffset), MaxOffset > 0.2 * Motion);
		}
		else
		{
			TestEqual(TEXT("motion 0: no offset"), MaxOffset, 0.0, 1e-9);
			TestEqual(TEXT("motion 0: no bank"), MaxBank, 0.0, 1e-9);
		}
	}
	return true;
}

#endif

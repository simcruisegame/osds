// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "Vehicle/OsdsWaterForces.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehicleWaterTest, "OSDS.Vehicle.Water",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsVehicleWaterTest::RunTest(const FString& Parameters)
{
	using namespace OsdsWaterForces;
	TestNearlyEqual(TEXT("32 psi rides up at 58.5 mph (NASA TN D-2056)"), AquaplaneSpeedMps(32.0) / 0.44704, 58.5, 0.1);
	TestEqual(TEXT("a dry road: nothing changes at any speed"), AquaplaneGrip(80.0, 32.0, 0.0, false), 1.0);
	TestEqual(TEXT("a damp road: the tread clears it"), AquaplaneGrip(40.0, 32.0, 0.5, false), 1.0);
	TestEqual(TEXT("soaked at 40 mph: holds"), AquaplaneGrip(40.0 * 0.44704, 32.0, 1.0, false), 1.0);
	const double Fast = AquaplaneGrip(80.0 * 0.44704, 32.0, 1.0, false);
	TestTrue(FString::Printf(TEXT("soaked at 80 mph: much is gone (%.2f left)"), Fast), Fast < 0.65 && Fast > 0.5);
	TestTrue(TEXT("soft tyres go first"), AquaplaneGrip(27.0, 22.0, 1.0, false) < AquaplaneGrip(27.0, 36.0, 1.0, false));
	TestTrue(TEXT("the fronts go before the rears"), Fast < AquaplaneGrip(80.0 * 0.44704, 32.0, 1.0, true));

	TestTrue(TEXT("no water, no force"), DragN(FVector3d(20.0, 0.0, 0.0), 0.0, 1200.0, 0.01).IsZero() && LiftN(0.0, 1200.0) == 0.0);
	// Into a lake 0.6 m deep at 20 m/s: down to a crawl within a few seconds and some tens of metres, never backwards.
	double V = 20.0, X = 0.0;
	for (int32 I = 0; I < 300; ++I)
	{
		V += DragN(FVector3d(V, 0.0, 0.0), 0.6, 1200.0, 0.01).X / 1200.0 * 0.01;
		X += V * 0.01;
		if (V < 0.0) break;
	}
	TestTrue(FString::Printf(TEXT("a lake stops a car (%.1f m/s after 3 s, %.1f m)"), V, X), V > 0.0 && V < 2.0 && X < 15.0);
	const FVector3d Hard = DragN(FVector3d(80.0, 0.0, 0.0), 1.4, 1200.0, 1.0 / 60.0);
	TestTrue(TEXT("a slow frame at full speed stays stable"), -Hard.X / 1200.0 / 60.0 <= 40.0 + 1e-6);
	TestTrue(TEXT("the water never carries the whole car"), LiftN(3.0, 1200.0) <= 0.5 * 1200.0 * 9.81 + 1e-6);
	return true;
}

#endif

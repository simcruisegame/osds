// Copyright OSDS contributors. All Rights Reserved.

#include "Flight/OsdsSportJet.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

namespace
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
	constexpr double Dt = 1.0 / 120.0;
	constexpr double SeaLevelDensity = 1.225;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsJetGroundRollTest, "OSDS.Flight.SportJet.GroundRoll", Flags)
bool FOsdsJetGroundRollTest::RunTest(const FString&)
{
	FOsdsSportJet Jet;
	FOsdsJetControls Controls;
	const FOsdsJetStep AtRest = Jet.Step(Controls, true, SeaLevelDensity, FVector::ZeroVector, Dt);
	TestEqual(TEXT("a stationary jet has no lift"), AtRest.LiftN, 0.0);
	TestTrue(TEXT("the runway supports the aircraft at rest"), Jet.VelocityMps.IsNearlyZero());

	Controls.Throttle = 1.0;
	Controls.Pitch = 0.7;
	bool bLifted = false;
	double RunM = 0.0;
	double RotationSpeed = 0.0;
	for (int32 I = 0; I < 120 * 32; ++I)
	{
		const FOsdsJetStep Step = Jet.Step(Controls, !bLifted, SeaLevelDensity, FVector::ZeroVector, Dt);
		RunM += Jet.VelocityMps.X * Dt;
		if (Step.LiftN > Jet.WeightN())
		{
			bLifted = true;
			RotationSpeed = Step.AirspeedMps;
			break;
		}
	}
	TestTrue(TEXT("the jet rotates and lifts off with a positive pitch command"), bLifted);
	TestTrue(TEXT("rotation speed is consistent with a light jet"), RotationSpeed > 40.0 && RotationSpeed < 90.0);
	TestTrue(TEXT("takeoff is well inside the runway length"), RunM < 1800.0);

	FOsdsSportJet Landing;
	Landing.VelocityMps = FVector(58.0, 0.0, 0.0);
	FOsdsSportJet Unbraked = Landing;
	Controls = {};
	for (int32 I = 0; I < 120 * 5; ++I)
	{
		Controls.bBrake = true;
		Landing.Step(Controls, true, SeaLevelDensity, FVector::ZeroVector, Dt);
		Controls.bBrake = false;
		Unbraked.Step(Controls, true, SeaLevelDensity, FVector::ZeroVector, Dt);
	}
	TestTrue(TEXT("wheel braking slows a landing rollout"), Landing.VelocityMps.X < Unbraked.VelocityMps.X - 8.0);
	TestTrue(TEXT("braking cannot reverse the jet"), Landing.VelocityMps.X >= 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsJetAerodynamicsTest, "OSDS.Flight.SportJet.Aerodynamics", Flags)
bool FOsdsJetAerodynamicsTest::RunTest(const FString&)
{
	FOsdsSportJet Jet;
	Jet.VelocityMps = FVector(68.0, 0.0, 0.0);
	Jet.Attitude = FRotator(8.0, 0.0, 0.0).Quaternion();
	FOsdsSportJet Stalled = Jet;
	Stalled.Attitude = FRotator(35.0, 0.0, 0.0).Quaternion();
	const FOsdsJetStep Flying = Jet.Step({}, false, SeaLevelDensity, FVector::ZeroVector, Dt);
	const FOsdsJetStep DeepStall = Stalled.Step({}, false, SeaLevelDensity, FVector::ZeroVector, Dt);
	TestTrue(TEXT("a normal angle of attack produces lift"), Flying.LiftN > Jet.WeightN());
	TestTrue(TEXT("deep stall loses lift"), DeepStall.LiftN < Flying.LiftN * 0.6);
	TestTrue(TEXT("deep stall has more drag"), DeepStall.DragN > Flying.DragN);

	FOsdsSportJet Headwind;
	Headwind.VelocityMps = FVector(90.0, 0.0, 0.0);
	const FOsdsJetStep Wind = Headwind.Step({}, false, SeaLevelDensity, FVector(-15.0, 0.0, 0.0), Dt);
	TestTrue(TEXT("airspeed is relative to wind"), FMath::IsNearlyEqual(Wind.AirspeedMps, 105.0));

	FOsdsSportJet Cruise;
	Cruise.VelocityMps = FVector(130.0, 0.0, 0.0);
	FOsdsJetControls Controls;
	Controls.Throttle = 1.0;
	for (int32 I = 0; I < 120 * 10; ++I)
	{
		Cruise.Step(Controls, false, SeaLevelDensity, FVector::ZeroVector, Dt);
	}
	TestTrue(TEXT("the jet accelerates beyond 150 m/s"), Cruise.VelocityMps.X > 150.0);
	TestTrue(TEXT("sustained flight keeps finite velocity"), !Cruise.VelocityMps.ContainsNaN());
	return true;
}

#endif

// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsPhysicsViewRules.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"

namespace
{
	constexpr EAutomationTestFlags PhysicsViewFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPhysicsViewRulesTest, "OSDS.Gameplay.PhysicsView.Rules", PhysicsViewFlags)
bool FOsdsPhysicsViewRulesTest::RunTest(const FString& Parameters)
{
	using namespace OsdsPhysicsViewRules;
	// The limit in a direction.
	TestNearlyEqual(TEXT("straight ahead"), LimitToward(-3.0, 0.0, 4000.0, 3600.0), 4000.0, 0.01);
	TestNearlyEqual(TEXT("straight across"), LimitToward(0.0, 2.0, 4000.0, 3600.0), 3600.0, 0.01);
	TestNearlyEqual(TEXT("a round limit at 45 deg"), LimitToward(1.0, 1.0, 4000.0, 4000.0), 4000.0, 0.01);
	// The share used.
	TestNearlyEqual(TEXT("half"), LimitShare(2000.0, 0.0, 4000.0, 3600.0, 0.02, 0.1, 0.0, 8.0), 0.5, 1e-6);
	TestNearlyEqual(TEXT("a wheel in the air uses nothing"), LimitShare(0.0, 0.0, 0.0, 0.0, 3.0, 0.1, 30.0, 8.0), 0.0, 1e-6);
	TestNearlyEqual(TEXT("a spinning wheel is at the limit, its force below the peak"), LimitShare(3000.0, 0.0, 4000.0, 3600.0, 1.5, 0.1, 0.0, 8.0), 1.0, 1e-6);
	TestNearlyEqual(TEXT("sliding sideways too"), LimitShare(0.0, -3000.0, 4000.0, 3600.0, 0.0, 0.1, -40.0, 8.0), 1.0, 1e-6);
	TestTrue(TEXT("just under the peak: not at the limit"), LimitShare(0.0, 3300.0, 4000.0, 3600.0, 0.0, 0.1, 6.0, 8.0) < AtLimit);
	// Red at the limit only; the colours differ in brightness too, for a colour-blind eye.
	TestTrue(TEXT("red at the limit"), ShareColor(1.0).Equals(LimitRed()));
	TestFalse(TEXT("no red under it"), ShareColor(AtLimit - 0.001).Equals(LimitRed(), 0.05f));
	TestTrue(TEXT("blue with grip to spare"), ShareColor(0.2).Equals(SkyBlue()));
	TestTrue(TEXT("amber is clearly brighter than blue"), LaneAmber().GetLuminance() > 1.4f * SkyBlue().GetLuminance());
	TestTrue(TEXT("red is clearly darker than amber"), LimitRed().GetLuminance() < 0.6f * LaneAmber().GetLuminance());
	// The drawing's smoothing.
	TestNearlyEqual(TEXT("paused: it holds"), Follow(3.0, 9.0, 0.0, 0.1), 3.0, 1e-9);
	TestNearlyEqual(TEXT("the same after one long frame as after two short ones"), Follow(0.0, 1.0, 0.04, 0.1), Follow(Follow(0.0, 1.0, 0.02, 0.1), 1.0, 0.02, 0.1), 1e-9);
	// Labels.
	TestEqual(TEXT("pounds"), ForceText(2850.0, EOsdsSpeedUnits::Mph), FString(TEXT("640 lb")));
	TestEqual(TEXT("kilograms"), ForceText(2850.0, EOsdsSpeedUnits::Kmh), FString(TEXT("290 kg")));
	TestEqual(TEXT("Fahrenheit"), TempText(85.0, EOsdsSpeedUnits::Mph), FString(TEXT("185\u00B0F")));
	TestEqual(TEXT("a small slip is not worth a label"), SlipText(-1.4), FString());
	TestEqual(TEXT("slip has no sign"), SlipText(-12.3), FString(TEXT("SLIP 12\u00B0")));
	TestEqual(TEXT("total"), TotalText(9000.0, 1000.0), FString(TEXT("FORCE 0.9 g")));
	TestEqual(TEXT("clean air"), WakeText(1.0), FString());
	TestEqual(TEXT("wake"), WakeText(0.72), FString(TEXT("SLIPSTREAM 28% LESS DRAG")));
	for (const FString& Text : { ForceText(2850.0, EOsdsSpeedUnits::Mph), SlipText(12.0), TotalText(9000.0, 1000.0), WakeText(0.7) })
	{
		TArray<FString> Words;
		Text.ParseIntoArrayWS(Words);
		TestTrue(TEXT("two to five words: ") + Text, Words.Num() >= 2 && Words.Num() <= 5);
	}
	return true;
}

/** The numbers the view draws are the physics' own: they add up to what the car does. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPhysicsViewTelemetryTest, "OSDS.Gameplay.PhysicsView.Telemetry", PhysicsViewFlags)
bool FOsdsPhysicsViewTelemetryTest::RunTest(const FString& Parameters)
{
	using namespace OsdsPhysicsViewRules;
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("formulacar"), Car)) return false;
	// The view's sums against plain physics: the downforce without its ride-height gain (4.3), and the
	// car's mass with its start fuel aboard (a few seconds burn well under 1 kg).
	Car.AeroRideHeightExponent = { 0.0, 0.0 };
	const double CarMassKg = Car.MassKg - Car.FuelInMassKg + Car.FuelStartKg;
	FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
	AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.05), nullptr, false);
	if (!TestNotNull(TEXT("vehicle"), Vehicle)) return false;
	UOsdsVehicleMovementComponent* Movement = Vehicle->GetVehicleMovement();
	auto WaitSim = [&Bench, Movement](double Seconds)
	{
		const double Until = Movement->GetTelemetry().SimTimeS + Seconds;
		Bench.RunUntil([Movement, Until]() { return Movement->GetTelemetry().SimTimeS >= Until; }, Seconds * 4.0 + 2.0);
	};
	const double WeightN = CarMassKg * 9.80665;
	WaitSim(3.0);
	{
		const FOsdsVehicleTelemetry T = Movement->GetTelemetry();
		double Load = 0.0;
		for (const FOsdsWheelTelemetry& W : T.Wheels) Load += W.LoadN;
		TestNearlyEqual(TEXT("parked: the four loads are the weight"), Load, WeightN, 0.02 * WeightN);
		TestTrue(TEXT("parked: no force left over"), T.TotalForceN.Size() < 0.02 * WeightN);
		TestNearlyEqual(TEXT("parked: no downforce"), T.DownforceFrontN + T.DownforceRearN, 0.0, 1.0);
		TestNearlyEqual(TEXT("clean air"), T.DragShare, 1.0, 1e-9);
	}
	Vehicle->SetThrottle(1.f);
	WaitSim(6.0);
	// The total force is the mass times the change of speed it makes.
	const FOsdsVehicleTelemetry A = Movement->GetTelemetry();
	WaitSim(0.1);
	const FOsdsVehicleTelemetry B = Movement->GetTelemetry();
	const double Measured = CarMassKg * (B.ForwardSpeedMps - A.ForwardSpeedMps) / (B.SimTimeS - A.SimTimeS);
	const double Shown = 0.5 * (A.TotalForceN.X + B.TotalForceN.X);
	AddInfo(FString::Printf(TEXT("PHYSVIEW formulacar at %.0f m/s: total %.0f N shown, %.0f N measured; downforce %.0f + %.0f N, drag %.0f N; limits FL %.0f/%.0f N at load %.0f N"),
		B.ForwardSpeedMps, Shown, Measured, B.DownforceFrontN, B.DownforceRearN, B.DragForceN.Size(), B.Wheels[0].LimitForwardN, B.Wheels[0].LimitSideN, B.Wheels[0].LoadN));
	TestNearlyEqual(TEXT("total force = mass x acceleration"), Shown, Measured, FMath::Max(0.1 * FMath::Abs(Measured), 250.0));
	const double Q = 0.5 * 1.225 * FMath::Square(B.ForwardSpeedMps);
	TestNearlyEqual(TEXT("downforce at the front axle"), B.DownforceFrontN, Q * Car.DownforceAreaM2ByAxle[0], 0.05 * Q * Car.DownforceAreaM2ByAxle[0] + 20.0);
	TestNearlyEqual(TEXT("drag"), B.DragForceN.Size(), Q * Car.DragAreaM2, 0.05 * Q * Car.DragAreaM2 + 20.0);
	TestTrue(TEXT("drag points back"), B.DragForceN.X < 0.0);
	// No tyre gives more than the limit it is drawn with (camber adds a little side force on its own).
	Vehicle->SetSteer(0.5f);
	double Most = 0.0;
	for (int32 i = 0; i < 30; ++i)
	{
		WaitSim(0.05);
		for (const FOsdsWheelTelemetry& W : Movement->GetTelemetry().Wheels)
		{
			if (!W.bContact || W.LoadN < 200.0) continue;
			Most = FMath::Max(Most, FMath::Sqrt(FMath::Square(W.LongitudinalForceN) + FMath::Square(W.LateralForceN)) / LimitToward(W.LongitudinalForceN, W.LateralForceN, W.LimitForwardN, W.LimitSideN));
		}
	}
	AddInfo(FString::Printf(TEXT("PHYSVIEW most force over its limit in a turn: %.3f"), Most));
	TestTrue(TEXT("the tyres work hard in the turn"), Most > 0.5);
	TestTrue(TEXT("the arrow stays in the ring"), Most < 1.06);
	return true;
}

#endif

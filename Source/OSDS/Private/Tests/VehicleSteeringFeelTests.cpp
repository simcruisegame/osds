// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsWheelDevice.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"

namespace
{
	constexpr EAutomationTestFlags SteeringFeelTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	// Both cars' on-centre ratio, as Content/Vehicles/CarPresentation.json has it (the bench loads no car model).
	constexpr double BenchSteeringRatio = 15.0;
}

/**
 * What a force-feedback wheel is sent, in a steady turn each way: the tyres' aligning torque pulls
 * the rim back toward centre, and its size at the rim (torque / steering ratio, no power assist) is
 * logged against the wheel's 2.5 N m default full scale. It judges the number sent, not the device:
 * the direction on a real wheel is untried. Size band (estimate): 2 to 40 N m.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehicleSteeringFeelTest, "OSDS.Vehicle.Chassis.SteeringTorque", SteeringFeelTestFlags)
bool FOsdsVehicleSteeringFeelTest::RunTest(const FString& Parameters)
{
	for (const TCHAR* CarId : { TEXT("nb2001"), TEXT("porsche992") })
	{
		for (const float Steer : { 0.07f, -0.07f })
		{
			FOsdsCarDefinition Car;
			if (!OsdsLoadBenchCar(*this, CarId, Car))
			{
				return false;
			}
			FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
			AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.05), nullptr, false);
			if (!TestNotNull(TEXT("vehicle"), Vehicle))
			{
				return false;
			}
			UOsdsVehicleMovementComponent* Movement = Vehicle->GetVehicleMovement();
			auto WaitSim = [&Bench, Movement](double Seconds)
			{
				const double Until = Movement->GetTelemetry().SimTimeS + Seconds;
				Bench.RunUntil([Movement, Until]() { return Movement->GetTelemetry().SimTimeS >= Until; }, Seconds * 4.0 + 2.0);
			};
			WaitSim(1.5);
			Vehicle->SetThrottle(1.f);
			WaitSim(5.0);
			Vehicle->SetThrottle(0.25f);
			Vehicle->SetSteer(Steer);
			WaitSim(2.0);
			const FOsdsVehicleTelemetry T = Movement->GetTelemetry();
			const double RimNm = T.RackAligningTorqueNm / BenchSteeringRatio;
			AddInfo(FString::Printf(TEXT("STEERTORQUE %s steer %+.2f at %.1f m/s: rack %.0f N m, rim %.1f N m (ratio %.1f), %.1f x the 2.5 N m full scale"),
				CarId, Steer, T.ForwardSpeedMps, T.RackAligningTorqueNm, RimNm, BenchSteeringRatio, FMath::Abs(RimNm) / 2.5));
			const double Force = OsdsWheelForce(RimNm, 2.5);
			TestTrue(TEXT("force opposes steering and leaves headroom"), Force * Steer < 0.0 && FMath::Abs(Force) < 1.0);
			TestTrue(TEXT("a 20 percent drop in load still reaches the rim"), FMath::Abs(OsdsWheelForce(0.8 * RimNm, 2.5)) < FMath::Abs(Force));
			// Positive steer and positive torque are both to the right: the torque must oppose the steer.
			TestTrue(FString::Printf(TEXT("%s steer %+.2f: the torque returns the rim toward centre"), CarId, Steer), RimNm * Steer < 0.0);
			TestTrue(FString::Printf(TEXT("%s steer %+.2f: rim torque %.1f N m inside 2 to 40"), CarId, Steer, RimNm), FMath::Abs(RimNm) > 2.0 && FMath::Abs(RimNm) < 40.0);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWheelCurveTest, "OSDS.Vehicle.Chassis.WheelCurve", SteeringFeelTestFlags)
bool FOsdsWheelCurveTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("zero load"), OsdsWheelForce(0.0, 2.5), 0.0);
	TestEqual(TEXT("light steering stays linear"), OsdsWheelForce(0.5, 2.5), 0.2);
	for (double Rating : { 2.5, 5.0, 25.0 })
	{
		double Last = 0.0;
		for (int32 I = 1; I <= 400; ++I)
		{
			const double Torque = I * 0.1;
			const double Force = OsdsWheelForce(Torque, Rating);
			TestTrue(TEXT("increasing and bounded"), Force > Last && Force < 1.0);
			TestEqual(TEXT("symmetric"), OsdsWheelForce(-Torque, Rating), -Force);
			Last = Force;
		}
	}
	return true;
}

#endif

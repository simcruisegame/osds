// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"

namespace
{
	constexpr EAutomationTestFlags ChassisTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	struct FDive
	{
		/** Mean front suspension length while braking, cm. */
		double FrontCm = 0.0;
		/** Mean left minus right front road-wheel angle while braking, deg (the toe pair). */
		double FrontToeDeg = 0.0;
	};

	// Full throttle for 6 s, then 60 % brake: the means over the second from 0.5 s of braking.
	bool MeasureDive(FAutomationTestBase& Test, const FOsdsCarDefinition& Car, FDive& Out)
	{
		FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
		AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.05), nullptr, true);
		if (!Test.TestNotNull(TEXT("vehicle"), Vehicle))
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
		WaitSim(6.0);
		Vehicle->SetThrottle(0.f);
		Vehicle->SetBrake(0.6f);
		WaitSim(0.5);
		constexpr int32 Samples = 20;
		for (int32 i = 0; i < Samples; ++i)
		{
			WaitSim(0.05);
			const FOsdsVehicleTelemetry T = Movement->GetTelemetry();
			if (!Test.TestTrue(TEXT("four wheels in telemetry"), T.Wheels.Num() == 4))
			{
				return false;
			}
			Out.FrontCm += 0.5 * (T.Wheels[0].SuspensionLengthCm + T.Wheels[1].SuspensionLengthCm) / Samples;
			Out.FrontToeDeg += (T.Wheels[0].SteerAngleDeg - T.Wheels[1].SteerAngleDeg) / Samples;
		}
		return true;
	}
}

/** Anti-dive holds the nose up under braking; bump steer changes the toe as the nose dives. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehicleChassisTest, "OSDS.Vehicle.Chassis.AntiDiveAndBumpSteer", ChassisTestFlags)
bool FOsdsVehicleChassisTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb2001"), Car))
	{
		return false;
	}
	FOsdsCarDefinition Changed = Car;
	Changed.AntiDiveFractionByAxle = {0.6, 0.6};
	Changed.BumpSteerDegPerMByAxle = {10.0, 0.0};
	FDive Plain, Linked;
	if (!MeasureDive(*this, Car, Plain) || !MeasureDive(*this, Changed, Linked))
	{
		return false;
	}
	const double StaticCm = Car.StaticSuspensionLengthM * 100.0;
	const double PlainDive = StaticCm - Plain.FrontCm;
	const double LinkedDive = StaticCm - Linked.FrontCm;
	AddInfo(FString::Printf(TEXT("CHASSIS front dive %.2f cm plain, %.2f cm with anti-dive; toe pair %.3f and %.3f deg"),
		PlainDive, LinkedDive, Plain.FrontToeDeg, Linked.FrontToeDeg));
	TestTrue(TEXT("the car dives under braking"), PlainDive > 1.0);
	TestTrue(TEXT("anti-dive takes at least a quarter off the dive"), LinkedDive < 0.75 * PlainDive);
	TestTrue(TEXT("bump steer changes the front toe in the dive"), FMath::Abs(Linked.FrontToeDeg - Plain.FrontToeDeg) > 0.1);
	return true;
}

#endif

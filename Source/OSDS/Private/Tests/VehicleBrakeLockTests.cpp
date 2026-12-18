// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"

namespace
{
	constexpr EAutomationTestFlags BrakeLockTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	// Full lock and full throttle from rest for 4 s: the mean amount one front wheel's surface outruns the other, m/s.
	bool MeasureFlare(FAutomationTestBase& Test, const FOsdsCarDefinition& Car, double& OutMps)
	{
		FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
		AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.05), nullptr, false);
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
		Vehicle->SetSteer(1.f);
		Vehicle->SetThrottle(1.f);
		constexpr int32 Samples = 80;
		OutMps = 0.0;
		for (int32 i = 0; i < Samples; ++i)
		{
			WaitSim(0.05);
			const FOsdsVehicleTelemetry T = Movement->GetTelemetry();
			if (!Test.TestTrue(TEXT("four wheels in telemetry"), T.Wheels.Num() == 4))
			{
				return false;
			}
			OutMps += FMath::Abs(T.Wheels[0].AngularSpeedRadPerSecond - T.Wheels[1].AngularSpeedRadPerSecond) * Car.TireFreeRadiusM() / Samples;
		}
		return true;
	}
}

/** The brake-based differential lock holds the Mini's spinning inside front wheel. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehicleBrakeLockTest, "OSDS.Vehicle.Chassis.BrakeDiffLock", BrakeLockTestFlags)
bool FOsdsVehicleBrakeLockTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("mini15s"), Car))
	{
		return false;
	}
	TestTrue(TEXT("the Mini's car file has the brake lock"), Car.bBrakeDifferentialLock);
	// Traction control would cut the throttle and hide the wheel's flare.
	Car.bTractionControlEnabled = false;
	Car.bStabilityControlEnabled = false;
	FOsdsCarDefinition Open = Car;
	Open.bBrakeDifferentialLock = false;
	double OpenMps = 0.0, LockedMps = 0.0;
	if (!MeasureFlare(*this, Open, OpenMps) || !MeasureFlare(*this, Car, LockedMps))
	{
		return false;
	}
	AddInfo(FString::Printf(TEXT("BRAKELOCK front wheel speed difference %.2f m/s open, %.2f m/s with the lock"), OpenMps, LockedMps));
	TestTrue(TEXT("the open differential lets a front wheel flare"), OpenMps > 2.0);
	TestTrue(TEXT("the lock takes at least a quarter off"), LockedMps < 0.75 * OpenMps);
	return true;
}

#endif

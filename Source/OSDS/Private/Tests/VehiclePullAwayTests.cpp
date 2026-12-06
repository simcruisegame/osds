// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"

namespace
{
	constexpr EAutomationTestFlags PullAwayTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	// The right trigger's default pedal curve (osds.TriggerGamma, OsdsShaping::DefaultTriggerGamma).
	double PedalFromTrigger(double Trigger) { return FMath::Pow(Trigger, 1.8); }
}

/**
 * Every Drivable car pulls away from rest on a gentle and on a half squeeze of the right trigger,
 * in the default automatic mode, on flat ground. Issue 206: the 3.0.0 Miata stayed at 0 mph on a
 * 45 % squeeze (its engine at idle) while the other cars drove off.
 * Pass bar (estimate): 1.5 m/s within 4 s on 30 % trigger; 4 m/s within 6 s on 45 % trigger.
 * A real driver pulls a road car away on a light pedal without trouble.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehiclePullAwayTest, "OSDS.Vehicle.PullAway", PullAwayTestFlags)
bool FOsdsVehiclePullAwayTest::RunTest(const FString& Parameters)
{
	static const TCHAR* Cars[] = { TEXT("nb2001"), TEXT("nb2001_lowered"), TEXT("meridian_z"), TEXT("mini15s"), TEXT("porsche992") };
	struct FCase { double Trigger; double Seconds; double MinMps; };
	static const FCase Cases[] = { { 0.30, 4.0, 1.5 }, { 0.45, 6.0, 4.0 } };

	for (const TCHAR* CarId : Cars)
	{
		for (const FCase& Case : Cases)
		{
			FOsdsCarDefinition Car;
			if (!OsdsLoadBenchCar(*this, CarId, Car))
			{
				return false;
			}
			FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
			AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.05), nullptr, true);
			if (!TestNotNull(TEXT("vehicle"), Vehicle))
			{
				return false;
			}
			UOsdsVehicleMovementComponent* Movement = Vehicle->GetVehicleMovement();
			auto Telemetry = [Movement]() { return Movement->GetTelemetry(); };
			auto WaitSim = [&Bench, &Telemetry](double Seconds)
			{
				const double Until = Telemetry().SimTimeS + Seconds;
				Bench.RunUntil([&Telemetry, Until]() { return Telemetry().SimTimeS >= Until; }, Seconds * 4.0 + 2.0);
			};

			WaitSim(1.5);
			Vehicle->SetThrottle(static_cast<float>(PedalFromTrigger(Case.Trigger)));
			double PeakRpm = 0.0;
			const double Start = Telemetry().SimTimeS;
			while (Telemetry().SimTimeS < Start + Case.Seconds)
			{
				WaitSim(0.25);
				PeakRpm = FMath::Max(PeakRpm, static_cast<double>(Telemetry().EngineRpm));
			}
			const FOsdsVehicleTelemetry T = Telemetry();
			const FString Line = FString::Printf(TEXT("PULLAWAY %s trigger %.0f %%: %.2f m/s after %.0f s, gear %s, %.0f rpm (peak %.0f), clutch %.2f, stalled %d"),
				CarId, Case.Trigger * 100.0, T.ForwardSpeedMps, Case.Seconds, *T.GearText, T.EngineRpm, PeakRpm, T.ClutchPedal, T.bStalled ? 1 : 0);
			UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
			AddInfo(Line);
			TestFalse(FString::Printf(TEXT("%s: no stall at %.0f %% trigger"), CarId, Case.Trigger * 100.0), T.bStalled);
			TestTrue(FString::Printf(TEXT("%s: pulls away at %.0f %% trigger"), CarId, Case.Trigger * 100.0), T.ForwardSpeedMps >= Case.MinMps);
		}
	}
	return true;
}

#endif

// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsVehicleDynamics.h"
#include "Vehicle/OsdsVehicle.h"
#include <atomic>

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsMiataRollingHandbrake, "OSDS.Vehicle.MiataRollingHandbrake",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FOsdsMiataRollingHandbrake::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb2001_lowered"), Car)) return false;

	// Accelerate on the dry bench, settle into a bend, then hold the throttle throughout the pull.
	struct FTrial
	{
		std::atomic<bool> Done{ false };
		int32 EntryGear = -1, MinGear = 99;
		double TurnS = -1.0;
		double EntryMps = 0.0, EntryYaw = 0.0, EntryRatio = 0.0;
		double LockS = -1.0, MinRatio = 1.0, PeakYaw = 0.0;
		bool bStalled = false;
	};
	const TSharedRef<FTrial> Trial = MakeShared<FTrial>();
	FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS);
	if (!Bench.IsValid()) return false;
	auto Drive = [Trial](FOsdsVehicleDriverContext& C)
	{
		C.Controls = FOsdsVehicleControls();
		if (Trial->Done.load()) return;
		C.Controls.bDirectRack = true;
		const double Road = C.Body.LinearVelocityMps.Size2D();
		if (Trial->TurnS < 0.0)
		{
			if (C.SimTimeS < 0.5) return;
			if (Road < 75.0 / 3.6)
			{
				C.Controls.Throttle = 0.6;
				return;
			}
			Trial->TurnS = 0.0;
		}
		const double T = Trial->TurnS;
		Trial->TurnS += OsdsShippingFixedStepS;
		C.Controls.Throttle = 0.25;
		C.Controls.RackAngleRad = -FMath::DegreesToRadians(2.0) * FMath::Min(T / 0.2, 1.0);
		if (T < 2.1) return;
		const double PullS = T - 2.1;
		C.Controls.bHandbrake = PullS < 0.8;
		const double Yaw = FMath::Abs(FMath::RadiansToDegrees(C.Body.AngularVelocityRadPerSecond.Z));
		const double Ratio = FMath::Min(FMath::Abs(C.Sim.State.Wheels[2].AngularSpeedRadPerSecond),
			FMath::Abs(C.Sim.State.Wheels[3].AngularSpeedRadPerSecond)) * C.Sim.GetTireRadiusM() / FMath::Max(Road, 0.5);
		if (PullS < OsdsShippingFixedStepS)
		{
			Trial->EntryGear = C.Sim.State.Gear;
			Trial->EntryMps = Road;
			Trial->EntryYaw = Yaw;
			Trial->EntryRatio = Ratio;
		}
		Trial->MinGear = FMath::Min(Trial->MinGear, int32(C.Sim.State.Gear));
		Trial->PeakYaw = FMath::Max(Trial->PeakYaw, Yaw);
		Trial->MinRatio = FMath::Min(Trial->MinRatio, Ratio);
		// Same rear slide criterion as OSDS.Vehicle.HandbrakeTurn.
		if (Trial->LockS < 0.0 && Ratio < 0.5) Trial->LockS = PullS;
		Trial->bStalled |= C.Sim.State.bStalled;
		if (PullS >= 0.9) Trial->Done.store(true);
	};
	if (!TestNotNull(TEXT("Miata"), Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.15), Drive))) return false;
	if (!TestTrue(TEXT("Completed rolling pull"), Bench.RunUntil([Trial]() { return Trial->Done.load(); }, 30.0))) return false;
	const FString Line = FString::Printf(TEXT("MIATA_ROLLING_HANDBRAKE throttle 25%% entry %.1f km/h yaw %.1f deg/s rear/road %.3f min %.3f slide %.3f s peak yaw %.1f deg/s gear %d minGear %d stalled %d"),
		Trial->EntryMps * 3.6, Trial->EntryYaw, Trial->EntryRatio, Trial->MinRatio, Trial->LockS, Trial->PeakYaw, Trial->EntryGear+1, Trial->MinGear+1, int32(Trial->bStalled));
	UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
	AddInfo(Line);
	TestTrue(TEXT("Rolling in a corner before pull"), Trial->EntryMps > 0.0 && Trial->EntryYaw > 0.0 && Trial->EntryRatio >= 0.5);
	TestTrue(TEXT("Rear tyre slides with throttle held"), Trial->LockS >= 0.0);
	TestTrue(TEXT("Starts above first gear"), Trial->EntryGear > 0);
	TestEqual(TEXT("No downshift during pull or lever release"), Trial->MinGear, Trial->EntryGear);
	TestFalse(TEXT("Engine stalled"), Trial->bStalled);
	return true;
}

#endif

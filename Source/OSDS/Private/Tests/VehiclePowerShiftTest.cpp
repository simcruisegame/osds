// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsVehicle.h"

#include <atomic>

namespace OsdsPowerShiftTest
{
	constexpr double WatchS = 1.6;

	/** A standing start on one steady pedal, and the push of the rear tyres from the 1-2 change on. */
	struct FRun
	{
		double Pedal = 0.0;
		double T = 0.0, ShiftAtS = -1.0, EndsS = -1.0;
		double BeforeN = 0.0, LastN = 0.0, LowInN = 1.0e9, PeakN = 0.0, LowAfterN = 1.0e9;
		std::atomic<bool> bDone{ false };

		void Step(FOsdsVehicleDriverContext& C)
		{
			C.Controls = FOsdsVehicleControls();
			if (bDone) return;
			T += C.DeltaTimeS;
			if (T < 1.0) return;
			C.Controls.Throttle = Pedal;
			// What the step before this one did.
			const FOsdsVehicleSimState& S = C.Sim.State;
			const double PushN = S.Wheels[2].LongitudinalForceN + S.Wheels[3].LongitudinalForceN;
			if (ShiftAtS < 0.0)
			{
				if (S.Gear == 0)
				{
					BeforeN = PushN;
					return;
				}
				ShiftAtS = T;
			}
			LastN = PushN;
			PeakN = FMath::Max(PeakN, PushN);
			if (S.ShiftTimeS > 0.0 && EndsS < 0.0)
			{
				LowInN = FMath::Min(LowInN, PushN);
			}
			else
			{
				if (EndsS < 0.0) EndsS = T - ShiftAtS;
				LowAfterN = FMath::Min(LowAfterN, PushN);
			}
			if (T - ShiftAtS >= WatchS) bDone = true;
		}
	};
}

/**
 * The Camaro's automatic changes from 1st to 2nd on a light pedal: the push first falls by the step between the gears,
 * then the slowing engine brings it back to about what it was, and after the change there is no hole.
 * lab/cars/straight_line.py gives, at 15 and 25 % pedal: before 1427 and 2978 N, low 839 and 1761, peak 1626 and 3406,
 * over in 0.64 and 0.40 s. The marks are ours (estimates) around those. The change as it was first written pulled the
 * engine down to the axle's speed: at 15 % its peak was 1.7 times the push before, and the push after fell to 0.86 (15 %)
 * and 0.91 (25 %) of what it came back to.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehiclePowerShiftTest, "OSDS.Vehicle.PowerShift.camaro87",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsVehiclePowerShiftTest::RunTest(const FString& Parameters)
{
	using namespace OsdsPowerShiftTest;
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("camaro87"), Car)) return false;
	TestTrue(TEXT("its gearbox changes up under power"), Car.bShiftUnderPower);
	for (const double Pedal : { 0.15, 0.25 })
	{
		TSharedRef<FRun> R = MakeShared<FRun>();
		R->Pedal = Pedal;
		FOsdsVehicleBenchWorld World(OsdsShippingFixedStepS);
		if (!TestTrue(TEXT("bench"), World.IsValid() && World.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.03), [R](FOsdsVehicleDriverContext& C) { R->Step(C); }) != nullptr)) return false;
		World.RunUntil([&R]() { return R->bDone.load(); }, 30.0);
		const FString Name = FString::Printf(TEXT("%.0f %% pedal"), 100.0 * Pedal);
		if (!TestTrue(Name + TEXT(": it changed up"), R->bDone.load() && R->EndsS >= 0.0)) continue;
		const FString Line = FString::Printf(TEXT("POWERSHIFT camaro87 %s 1-2: push %.0f N before, low %.0f and peak %.0f in the change, over in %.2f s, low after %.0f, at the end %.0f"),
			*Name, R->BeforeN, R->LowInN, R->PeakN, R->EndsS, R->LowAfterN, R->LastN);
		UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
		AddInfo(Line);
		TestTrue(Name + TEXT(": the push first falls by the step between the gears"), R->LowInN < 0.75 * R->BeforeN);
		TestTrue(Name + TEXT(": but the drive is never let go"), R->LowInN > 0.4 * R->BeforeN);
		TestTrue(Name + TEXT(": no shove (peak under 1.25 of the push before)"), R->PeakN < 1.25 * R->BeforeN);
		TestTrue(Name + TEXT(": no hole after the change"), R->LowAfterN > 0.95 * R->LastN);
		TestTrue(Name + TEXT(": the change is over within a second"), R->EndsS < 1.0);
	}
	return true;
}

#endif

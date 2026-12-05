// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Async/TaskGraphInterfaces.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"
#include "Vehicle/OsdsVehicleTelemetry.h"

namespace OsdsFrameRateTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/** Settle, pull away, then a steady turn on a part throttle. */
	constexpr double SettleS = 0.5;
	constexpr double TurnS = 3.5;
	constexpr double EndS = 6.5;

	FOsdsVehicleControls ScriptAt(double SimTimeS)
	{
		FOsdsVehicleControls C;
		if (SimTimeS < SettleS)
		{
			return C;
		}
		if (SimTimeS < TurnS)
		{
			C.Throttle = 0.6;
			return C;
		}
		C.Throttle = 0.35;
		C.Steer = 0.25;
		return C;
	}

	struct FResult
	{
		double FrameS = 0.0;
		bool bReached = false;
		FVector3d PositionM = FVector3d::ZeroVector;
		double SpeedMps = 0.0;
		double YawDeg = 0.0;
		double YawRateDegPerS = 0.0;
		/** Physics time over game time: 1 when no fixed step is dropped. */
		double RealTimeRatio = 0.0;
		int64 Steps = 0;
	};

	/**
	 * One run at a given game frame time. bGameThreadControls: the controls come from the game
	 * thread once per frame, as the driving shell sends them; otherwise a physics-thread driver
	 * applies them on the exact step. Either way the state is read on the physics step at EndS.
	 */
	FResult Run(FAutomationTestBase& Test, const FOsdsCarDefinition& Car, double FrameS, bool bGameThreadControls)
	{
		FResult R;
		R.FrameS = FrameS;
		FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0);
		AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.03),
			[&R, bGameThreadControls](FOsdsVehicleDriverContext& C)
			{
				if (!bGameThreadControls)
				{
					C.Controls = ScriptAt(C.SimTimeS);
				}
				if (!R.bReached && C.SimTimeS >= EndS)
				{
					R.bReached = true;
					R.PositionM = C.Body.PositionM;
					R.SpeedMps = C.Body.LinearVelocityMps.Size();
					R.YawDeg = C.Body.Rotation.Rotator().Yaw;
					R.YawRateDegPerS = FMath::RadiansToDegrees(C.Body.AngularVelocityRadPerSecond.Z);
					R.Steps = C.StepIndex;
				}
			});
		if (!Test.TestNotNull(TEXT("bench car"), Vehicle))
		{
			return R;
		}
		UOsdsVehicleMovementComponent* Movement = Vehicle->GetVehicleMovement();
		int64 Frames = 0;
		Bench.RunUntil([&]()
		{
			FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
			if (bGameThreadControls)
			{
				Movement->SetDriverControls(ScriptAt(Movement->GetTelemetry().SimTimeS));
			}
			++Frames;
			return R.bReached;
		}, EndS * 3.0 + 2.0, FrameS);
		const double GameS = (Frames - 1) * FrameS;
		R.RealTimeRatio = GameS > 0.0 ? Movement->GetTelemetry().SimTimeS / GameS : 0.0;
		return R;
	}
}

using namespace OsdsFrameRateTest;

/**
 * The frame-rate matrix: the same drive at 15, 30, 50 and 144 frames per second ends in the same
 * place. The vehicle runs on Chaos's fixed asynchronous step (1/360 s), so the game frame rate must
 * not change the car; a slow frame must not drop physics steps (slow motion) either.
 * Pass bars:
 * - controls on the physics step: the same state to 1 mm and 0.001 m/s (the steps are identical);
 * - controls from the game thread: within one frame of input delay at 15 fps (estimate: 0.8 m,
 *   0.3 m/s and 2 degrees after a 6 s drive);
 * - physics time keeps up with game time within 2 % at every frame rate.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehicleFrameRateMatrixTest, "OSDS.Vehicle.FrameRateMatrix", OsdsFrameRateTest::Flags)
bool FOsdsVehicleFrameRateMatrixTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb2001"), Car))
	{
		return false;
	}
	const double FrameTimes[] = { 1.0 / 144.0, 1.0 / 50.0, 1.0 / 30.0, 1.0 / 15.0 };
	for (const bool bGameThread : { false, true })
	{
		const TCHAR* Mode = bGameThread ? TEXT("game-thread controls") : TEXT("physics-step controls");
		TArray<FResult> Results;
		for (const double FrameS : FrameTimes)
		{
			Results.Add(Run(*this, Car, FrameS, bGameThread));
		}
		const FResult& Ref = Results[0];
		for (const FResult& R : Results)
		{
			const double DistM = FVector3d::Dist(R.PositionM, Ref.PositionM);
			const double DSpeed = FMath::Abs(R.SpeedMps - Ref.SpeedMps);
			const double DYaw = FMath::Abs(FMath::FindDeltaAngleDegrees(R.YawDeg, Ref.YawDeg));
			const FString Line = FString::Printf(
				TEXT("FRAMERATE %s %5.1f fps: reached %d, pos (%.3f, %.3f) m, %.3f m/s, yaw %.2f deg, yaw rate %.2f deg/s, step %lld, physics/game time %.4f; off the 144 fps run by %.4f m, %.4f m/s, %.3f deg"),
				Mode, 1.0 / R.FrameS, R.bReached ? 1 : 0, R.PositionM.X, R.PositionM.Y, R.SpeedMps, R.YawDeg, R.YawRateDegPerS,
				R.Steps, R.RealTimeRatio, DistM, DSpeed, DYaw);
			UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
			AddInfo(Line);
			TestTrue(FString::Printf(TEXT("%s %.0f fps: the drive reached %.1f s"), Mode, 1.0 / R.FrameS, EndS), R.bReached);
			TestTrue(FString::Printf(TEXT("%s %.0f fps: physics keeps up with game time"), Mode, 1.0 / R.FrameS),
				FMath::Abs(R.RealTimeRatio - 1.0) < 0.02);
			const double MaxDist = bGameThread ? 0.8 : 0.001;
			const double MaxSpeed = bGameThread ? 0.3 : 0.001;
			const double MaxYaw = bGameThread ? 2.0 : 0.01;
			TestTrue(FString::Printf(TEXT("%s %.0f fps: same place (%.4f m)"), Mode, 1.0 / R.FrameS, DistM), DistM <= MaxDist);
			TestTrue(FString::Printf(TEXT("%s %.0f fps: same speed (%.4f m/s)"), Mode, 1.0 / R.FrameS, DSpeed), DSpeed <= MaxSpeed);
			TestTrue(FString::Printf(TEXT("%s %.0f fps: same heading (%.3f deg)"), Mode, 1.0 / R.FrameS, DYaw), DYaw <= MaxYaw);
		}
		TestTrue(FString::Printf(TEXT("%s: the car moved and turned"), Mode), Ref.SpeedMps > 5.0 && FMath::Abs(Ref.YawDeg) > 5.0);
	}
	return true;
}

#endif

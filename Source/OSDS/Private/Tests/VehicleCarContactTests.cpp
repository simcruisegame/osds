// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include <atomic>

#include "Components/BoxComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Vehicle/OsdsUnits.h"
#include "HAL/IConsoleManager.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"

/**
 * Race cars that touch must come apart: the Owner saw cars stick to each other in a race
 * (2026-12-20). Two cars on a flat bench at about 30 m/s (108 km/h):
 *
 *  - swipe: side by side 0.2 m apart, the left car is knocked 3 m/s sideways into the right one;
 *    both drivers then hold their own lane. The touch is brief and the cars end apart.
 *  - lean and brake: the left car keeps steering a little into the right one (a driver fighting
 *    for the lane) while the right one brakes hard. The braking car drops back freely and the
 *    pushing car is not dragged down with it.
 *  - tap: nose to tail, the car behind closes at 4 m/s and lifts when it hits. The car in front
 *    takes speed from the hit and the two come apart.
 */
namespace
{
	constexpr EAutomationTestFlags CarContactTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	constexpr double ContactSpeedMps = 30.0;
	constexpr double StartGapM = 0.2;

	enum class ECase : int32 { Swipe, LeanAndBrake, Tap };

	/** What the game thread asks of the two physics-thread drivers. */
	struct FContactPlan
	{
		std::atomic<bool> bGo{ false };
		std::atomic<bool> bKicked{ false };
		std::atomic<bool> bLean{ false };
		std::atomic<bool> bBrake{ false };
		std::atomic<bool> bLift{ false };
	};

	/** Hold a speed on the throttle, and the lane at LaneY (m) unless Steer is given. */
	void Drive(FOsdsVehicleDriverContext& C, double TargetMps, double LaneY, TOptional<double> Steer = {})
	{
		const double Speed = C.Body.LinearVelocityMps.Size();
		C.Controls.Throttle = FMath::Clamp((TargetMps + 0.5 - Speed) * 0.6, 0.0, 1.0);
		C.Controls.Brake = 0.0;
		C.Controls.bThumbstickSteer = false;
		// A calm driver back to the lane: positive steer is right (+Y).
		C.Controls.Steer = Steer.IsSet() ? Steer.GetValue()
			: FMath::Clamp(-0.12 * (C.Body.PositionM.Y - LaneY) - 0.08 * C.Body.LinearVelocityMps.Y, -0.08, 0.08);
	}

	bool RunCarContactTest(FAutomationTestBase& Test, const TCHAR* CarId)
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(Test, CarId, Car))
		{
			return false;
		}
		// Godot's collision_box is (width, height, length).
		const double WidthM = Car.CollisionBoxSizeM.X;
		const double LengthM = Car.CollisionBoxSizeM.Z;

		// The A/B: each case once with the old contact guard (logged only), then as shipped (judged).
		IConsoleVariable* KnockVar = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Vehicle.KnockBudget"));
		const int32 KnockShipped = KnockVar ? KnockVar->GetInt() : 1;
		ON_SCOPE_EXIT { if (KnockVar) KnockVar->Set(KnockShipped, ECVF_SetByCode); };
		for (int32 Run = 0; Run < 6; ++Run)
		{
		const ECase Case = static_cast<ECase>(Run % 3);
		const bool bJudged = Run >= 3;
		if (KnockVar) KnockVar->Set(bJudged ? KnockShipped : 0, ECVF_SetByCode);
		auto Check = [&Test, bJudged](const FString& What, bool bOk) { if (bJudged) Test.TestTrue(What, bOk); };
		{
			const TCHAR* CaseName = Case == ECase::Swipe ? TEXT("swipe") : Case == ECase::LeanAndBrake ? TEXT("lean and brake") : TEXT("tap");
			FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
			if (!Test.TestTrue(TEXT("bench world"), Bench.IsValid()))
			{
				return false;
			}
			// The first car is on the left (swipe, lean) or behind (tap); the second on the right or in front.
			const bool bTap = Case == ECase::Tap;
			const FVector3d FirstAtM(0.0, 0.0, 0.05);
			const FVector3d SecondAtM = bTap ? FVector3d(LengthM + 1.0, 0.0, 0.05) : FVector3d(0.0, WidthM + StartGapM, 0.05);
			const double FirstMps = bTap ? ContactSpeedMps + 4.0 : ContactSpeedMps;
			TSharedRef<FContactPlan> Plan = MakeShared<FContactPlan>();
			AOsdsVehicle* First = Bench.SpawnVehicle(Car, FirstAtM, [Plan, Case, FirstMps, FirstAtM](FOsdsVehicleDriverContext& C)
			{
				TOptional<double> Steer;
				if (Plan->bLean.load()) Steer = 0.06;
				// The car behind closes only once the case starts.
				Drive(C, Plan->bGo.load() ? FirstMps : ContactSpeedMps, FirstAtM.Y, Steer);
				if (Plan->bLift.load())
				{
					C.Controls.Throttle = 0.0;
				}
				if (Case == ECase::Swipe && Plan->bGo.load() && !Plan->bKicked.exchange(true))
				{
					// The knock: 3 m/s toward the right-hand car.
					C.Body.LinearVelocityMps.Y += 3.0;
					C.bBodyStateChanged = true;
				}
			}, true);
			AOsdsVehicle* Second = Bench.SpawnVehicle(Car, SecondAtM, [Plan, SecondAtM](FOsdsVehicleDriverContext& C)
			{
				Drive(C, ContactSpeedMps, SecondAtM.Y);
				if (Plan->bBrake.load())
				{
					C.Controls.Throttle = 0.0;
					C.Controls.Brake = 1.0;
				}
			}, true);
			if (!Test.TestNotNull(TEXT("first car"), First) || !Test.TestNotNull(TEXT("second car"), Second))
			{
				return false;
			}
			UOsdsVehicleMovementComponent* FirstMove = First->GetVehicleMovement();
			UOsdsVehicleMovementComponent* SecondMove = Second->GetVehicleMovement();
			auto Time = [FirstMove]() { return FirstMove->GetTelemetry().SimTimeS; };
			Bench.RunUntil([&]() { return Time() > 1.0; }, 5.0);
			FirstMove->ResetVehicleRolling(First->GetActorTransform(), ContactSpeedMps);
			SecondMove->ResetVehicleRolling(Second->GetActorTransform(), ContactSpeedMps);
			// Settle at speed (and give the contact guard's knock budget time to fill, as in a race).
			const double RollAt = Time();
			Bench.RunUntil([&]() { return Time() > RollAt + 4.0; }, 10.0);

			// The gap between the bodies: sideways for side by side, along the road for the tap.
			auto Gap = [&]()
			{
				return bTap ? (Second->GetActorLocation().X - First->GetActorLocation().X) / 100.0 - LengthM
				            : (Second->GetActorLocation().Y - First->GetActorLocation().Y) / 100.0 - WidthM;
			};
			// Overlapping along the other axis by this share of the car: 1 for touching, 0.5 to judge an overlap
			// (a yawed box near the end of the other one can come closer than its width without touching).
			auto Alongside = [&](double Share)
			{
				return bTap ? FMath::Abs(Second->GetActorLocation().Y - First->GetActorLocation().Y) / 100.0 < WidthM * Share
				            : FMath::Abs(Second->GetActorLocation().X - First->GetActorLocation().X) / 100.0 < LengthM * Share;
			};
			const double StartS = Time();
			// The car in front's speed before the hit (the touch is seen a frame after the solver's impulse).
			const double SecondMpsBefore = SecondMove->GetTelemetry().ForwardSpeedMps;
			Plan->bGo = true;
			Plan->bLean = Case == ECase::LeanAndBrake;

			double FirstContactS = -1.0, LongestS = 0.0, RunS = 0.0, MinGapM = 1.0e9, GapAfterM = -1.0;
			double LastS = StartS, BrakeFromS = -1.0, FirstMpsAtBrake = 0.0, AheadAtBrakeM = 0.0;
			double SecondPeakGainMps = 0.0;
			bool bFinite = true;
			// Roll or pitch, either car (deg): a touch at race pace does not tip a car over.
			double PeakTiltDeg = 0.0;
			Bench.RunUntil([&]()
			{
				const FOsdsVehicleTelemetry T1 = FirstMove->GetTelemetry();
				const FOsdsVehicleTelemetry T2 = SecondMove->GetTelemetry();
				if (First->GetActorLocation().ContainsNaN() || Second->GetActorLocation().ContainsNaN() || !FMath::IsFinite(T1.ForwardSpeedMps) || !FMath::IsFinite(T2.ForwardSpeedMps))
				{
					bFinite = false;
					return true;
				}
				for (const AOsdsVehicle* V : { First, Second })
				{
					PeakTiltDeg = FMath::Max(PeakTiltDeg, FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(V->GetActorUpVector().Z, -1.0, 1.0))));
				}
				const double Now = T1.SimTimeS;
				const double Dt = Now - LastS;
				LastS = Now;
				const bool bAlongside = Alongside(1.0);
				const double G = Gap();
				// Within 3 cm: touching.
				const bool bTouch = bAlongside && G < 0.03;
				if (Alongside(0.5)) MinGapM = FMath::Min(MinGapM, G);
				if (bTouch)
				{
					if (FirstContactS < 0.0)
					{
						FirstContactS = Now;
						if (bTap) Plan->bLift = true;
					}
					RunS += Dt;
					LongestS = FMath::Max(LongestS, RunS);
				}
				else
				{
					RunS = 0.0;
				}
				if (FirstContactS > 0.0) SecondPeakGainMps = FMath::Max(SecondPeakGainMps, T2.ForwardSpeedMps - SecondMpsBefore);
				if (Case == ECase::LeanAndBrake)
				{
					if (FirstContactS > 0.0 && BrakeFromS < 0.0 && Now - FirstContactS > 0.3)
					{
						// Pressed together for 0.3 s: the right car brakes.
						BrakeFromS = Now;
						FirstMpsAtBrake = T1.ForwardSpeedMps;
						AheadAtBrakeM = (First->GetActorLocation().X - Second->GetActorLocation().X) / 100.0;
						Plan->bBrake = true;
					}
					// Past it, the leaning driver straightens up.
					if (BrakeFromS > 0.0 && !bAlongside) Plan->bLean = false;
					return (BrakeFromS > 0.0 && Now - BrakeFromS > 2.0) || Now - StartS > 12.0;
				}
				if (FirstContactS > 0.0 && GapAfterM < -0.5 && Now - FirstContactS > 1.5)
				{
					GapAfterM = G;
				}
				return (FirstContactS > 0.0 && Now - FirstContactS > 3.0) || Now - StartS > 12.0;
			}, 20.0);
			const double EndGapM = Gap();
			Check(FString::Printf(TEXT("%s: neither car tips over (peak tilt %.1f deg)"), CaseName, PeakTiltDeg), PeakTiltDeg < 20.0);

			FString Line = FString::Printf(TEXT("CONTACT %s %-12s %-14s first %.2f s, longest touch %.2f s, min gap %.3f m, gap 1.5 s after %.3f m, end gap %.3f m, peak tilt %.1f deg, finite %d"),
				bJudged ? TEXT("shipped  ") : TEXT("old guard"), CarId, CaseName, FirstContactS > 0.0 ? FirstContactS - StartS : -1.0, LongestS, MinGapM, GapAfterM, EndGapM, PeakTiltDeg, bFinite ? 1 : 0);
			Check(FString::Printf(TEXT("%s: the cars touched"), CaseName), FirstContactS > 0.0);
			Check(FString::Printf(TEXT("%s: the state stays finite"), CaseName), bFinite);
			Check(FString::Printf(TEXT("%s: the cars do not pass into each other (min gap %.3f m)"), CaseName, MinGapM), MinGapM > -0.25);
			if (Case == ECase::LeanAndBrake)
			{
				const double DroppedBackM = (First->GetActorLocation().X - Second->GetActorLocation().X) / 100.0 - AheadAtBrakeM;
				const double FirstLostMps = FirstMpsAtBrake - FirstMove->GetTelemetry().ForwardSpeedMps;
				Line += FString::Printf(TEXT(", braking car dropped back %.1f m, pushing car lost %.1f m/s"), DroppedBackM, FirstLostMps);
				Check(FString::Printf(TEXT("%s: the right car braked"), CaseName), BrakeFromS > 0.0);
				// Free of each other, 2 s of hard braking (about 1 g, estimate) leaves the braking car some 20 m behind.
				Check(FString::Printf(TEXT("%s: the braking car drops back (%.1f m)"), CaseName, DroppedBackM), DroppedBackM > 8.0);
				Check(FString::Printf(TEXT("%s: the pushing car is not dragged down (lost %.1f m/s)"), CaseName, FirstLostMps), FirstLostMps < 4.0);
			}
			else
			{
				Check(FString::Printf(TEXT("%s: the touch is brief (%.2f s)"), CaseName, LongestS), LongestS < 1.0);
				Check(FString::Printf(TEXT("%s: apart 1.5 s after the touch (gap %.3f m)"), CaseName, GapAfterM), GapAfterM > 0.05);
				Check(FString::Printf(TEXT("%s: the cars end apart (gap %.3f m)"), CaseName, EndGapM), EndGapM > 0.05);
				if (bTap)
				{
					// Equal cars closing at 4 m/s: the one in front takes about 2 m/s (estimate, half the closing speed).
					Line += FString::Printf(TEXT(", car in front gained %.2f m/s"), SecondPeakGainMps);
					Check(FString::Printf(TEXT("tap: the car in front takes speed from the hit (%.2f m/s)"), SecondPeakGainMps), SecondPeakGainMps > 1.2);
				}
			}
			UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
			Test.AddInfo(Line);
		}
		}
		return true;
	}
}

namespace
{
	/**
	 * A car at 40 m/s (90 mph) glances a concrete wall 1 m high at 12 degrees, as a stock car brushes
	 * the wall at Bristol. It scrapes along and may spin, but it does not roll over (the Owner saw
	 * a stock car on its side there, 2026-12-20). Old contact guard logged, shipped one judged.
	 */
	bool RunWallGlanceTest(FAutomationTestBase& Test, const TCHAR* CarId)
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(Test, CarId, Car))
		{
			return false;
		}
		IConsoleVariable* KnockVar = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Vehicle.KnockBudget"));
		const int32 KnockShipped = KnockVar ? KnockVar->GetInt() : 1;
		ON_SCOPE_EXIT { if (KnockVar) KnockVar->Set(KnockShipped, ECVF_SetByCode); };
		for (int32 Run = 0; Run < 2; ++Run)
		{
			const bool bJudged = Run == 1;
			if (KnockVar) KnockVar->Set(bJudged ? KnockShipped : 0, ECVF_SetByCode);
			FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
			if (!Test.TestTrue(TEXT("bench world"), Bench.IsValid()))
			{
				return false;
			}
			// The wall's face crosses the car's path at X = 80 m, turned 12 degrees.
			{
				FActorSpawnParameters Params;
				Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				AActor* Wall = Bench.GetWorld()->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
				UBoxComponent* Box = NewObject<UBoxComponent>(Wall, TEXT("Wall"));
				Box->SetBoxExtent(OsdsUnits::ToUnrealLength(FVector3d(150.0, 0.3, 0.5)), false);
				Box->SetMobility(EComponentMobility::Static);
				Box->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
				Wall->SetRootComponent(Box);
				const FVector3d Centre(80.0, 0.0, 0.5);
				Box->SetWorldLocationAndRotation(OsdsUnits::ToUnrealLength(Centre), FRotator(0.0, -12.0, 0.0));
				Box->RegisterComponent();
			}
			AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.05), [](FOsdsVehicleDriverContext& C)
			{
				Drive(C, 40.0, C.Body.PositionM.Y, 0.0);
			}, true);
			if (!Test.TestNotNull(TEXT("car"), Vehicle))
			{
				return false;
			}
			UOsdsVehicleMovementComponent* Move = Vehicle->GetVehicleMovement();
			auto Time = [Move]() { return Move->GetTelemetry().SimTimeS; };
			Bench.RunUntil([&]() { return Time() > 1.0; }, 5.0);
			Move->ResetVehicleRolling(Vehicle->GetActorTransform(), 40.0);
			const double StartS = Time();
			double PeakTiltDeg = 0.0, HitS = -1.0;
			bool bFinite = true;
			Bench.RunUntil([&]()
			{
				const FOsdsVehicleTelemetry T = Move->GetTelemetry();
				if (Vehicle->GetActorLocation().ContainsNaN() || !FMath::IsFinite(T.ForwardSpeedMps))
				{
					bFinite = false;
					return true;
				}
				PeakTiltDeg = FMath::Max(PeakTiltDeg, FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(Vehicle->GetActorUpVector().Z, -1.0, 1.0))));
				if (HitS < 0.0 && FMath::Abs(Vehicle->GetActorRotation().Yaw) > 2.0) HitS = T.SimTimeS;
				return (HitS > 0.0 && T.SimTimeS - HitS > 3.0) || T.SimTimeS - StartS > 8.0;
			}, 12.0);
			const FString Line = FString::Printf(TEXT("CONTACT %s %-12s wall glance    hit %.2f s, peak tilt %.1f deg, finite %d"),
				bJudged ? TEXT("shipped  ") : TEXT("old guard"), CarId, HitS > 0.0 ? HitS - StartS : -1.0, PeakTiltDeg, bFinite ? 1 : 0);
			UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
			Test.AddInfo(Line);
			if (bJudged)
			{
				Test.TestTrue(TEXT("wall glance: the car met the wall"), HitS > 0.0);
				Test.TestTrue(TEXT("wall glance: finite"), bFinite);
				Test.TestTrue(FString::Printf(TEXT("wall glance: the car does not roll over (peak tilt %.1f deg)"), PeakTiltDeg), PeakTiltDeg < 30.0);
			}
		}
		return true;
	}
}

namespace
{
	/** A static box in the bench world; centre in metres, half size in metres. */
	UBoxComponent* SpawnBlock(UWorld* World, const FVector3d& CentreM, const FVector3d& HalfM, const FQuat& Rotation)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AActor* Actor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
		UBoxComponent* Box = NewObject<UBoxComponent>(Actor, TEXT("Block"));
		Box->SetBoxExtent(OsdsUnits::ToUnrealLength(HalfM), false);
		Box->SetMobility(EComponentMobility::Static);
		Box->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		Actor->SetRootComponent(Box);
		Box->SetWorldLocationAndRotation(OsdsUnits::ToUnrealLength(CentreM), Rotation);
		Box->RegisterComponent();
		return Box;
	}

	/**
	 * An oval's turn: a banking of 24 degrees (Bristol, whose published figure is 24-28) or 31 (the
	 * steepest of the big ovals, Daytona and Talladega, about 31-33) with a vertical wall at the top.
	 * A car at 30 or 60 m/s runs along the top lane and its driver leans it into the wall for 4 s,
	 * scraping it. Neither the wheels' rays (they lean out toward the wall with the banking) nor the
	 * body's edges may catch the wall: the car stays within 20 degrees of the banking and its spin
	 * under 3 rad/s. Each case runs first with the plain box body (logged), then as shipped (judged).
	 */
	struct FBankedResult
	{
		double WallS = 0.0, PeakTiltDeg = 0.0, PeakSpin = 0.0, EndMps = 0.0;
		bool bFinite = true;
	};

	FBankedResult RunBankedWallCase(FAutomationTestBase& Test, const FOsdsCarDefinition& Car, double BankDeg, double SpeedMps)
	{
		FBankedResult R;
		FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
		if (!Test.TestTrue(TEXT("bench world"), Bench.IsValid()))
		{
			R.bFinite = false;
			return R;
		}
		const double Bank = FMath::DegreesToRadians(BankDeg);
		const FVector3d Normal(0.0, -FMath::Sin(Bank), FMath::Cos(Bank));
		auto SurfaceZ = [Bank](double Y) { return 3.0 + Y * FMath::Tan(Bank); };
		// The banking rises toward +Y; its top surface passes through (x, 0, 3 m). 800 m long for 60 m/s.
		SpawnBlock(Bench.GetWorld(), FVector3d(380.0, 0.0, 3.0) - Normal * 1.0, FVector3d(450.0, 15.0, 1.0), FRotationMatrix::MakeFromXZ(FVector::XAxisVector, FVector(Normal)).ToQuat());
		// The wall: its face at Y = 12 m, 1.1 m above the banking's edge and sunk 0.5 m into it.
		constexpr double WallFaceY = 12.0;
		SpawnBlock(Bench.GetWorld(), FVector3d(380.0, WallFaceY + 0.3, SurfaceZ(WallFaceY) + 0.3), FVector3d(450.0, 0.3, 0.8), FQuat::Identity);

		const double HalfWidthM = Car.CollisionBoxSizeM.X * 0.5;
		const double StartY = WallFaceY - HalfWidthM - 0.15;
		// Settled on the flat far from the banking, then put on the banking at its ride height, square to it.
		TSharedRef<std::atomic<bool>> Go = MakeShared<std::atomic<bool>>(false);
		AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, -200.0, 0.05), [WallFaceY, Go, SpeedMps](FOsdsVehicleDriverContext& C)
		{
			if (!Go->load())
			{
				C.Controls = FOsdsVehicleControls();
				C.Controls.Brake = 1.0;
				return;
			}
			const double Speed = C.Body.LinearVelocityMps.Size();
			C.Controls.Throttle = FMath::Clamp((SpeedMps + 0.5 - Speed) * 0.6, 0.0, 1.0);
			C.Controls.Brake = 0.0;
			C.Controls.bThumbstickSteer = false;
			// Aim half a metre into the wall. The car's own steering already limits lock at speed.
			constexpr double Cap = 0.3;
			C.Controls.Steer = FMath::Clamp(Cap * ((WallFaceY + 0.5 - C.Body.PositionM.Y) - C.Body.LinearVelocityMps.Y), -Cap, Cap);
		}, true);
		if (!Test.TestNotNull(TEXT("car"), Vehicle))
		{
			R.bFinite = false;
			return R;
		}
		UOsdsVehicleMovementComponent* Move = Vehicle->GetVehicleMovement();
		auto Time = [Move]() { return Move->GetTelemetry().SimTimeS; };
		Bench.RunUntil([&]() { return Time() > 1.5; }, 5.0);
		const double RideM = Vehicle->GetActorLocation().Z / 100.0;
		const FVector3d OnBankM = FVector3d(0.0, StartY, SurfaceZ(StartY)) + Normal * RideM;
		const FVector Approach = FQuat(FVector(Normal), FMath::DegreesToRadians(1.0)).RotateVector(FVector::XAxisVector);
		Move->ResetVehicleRolling(FTransform(FRotationMatrix::MakeFromXZ(Approach, FVector(Normal)).ToQuat(), OsdsUnits::ToUnrealLength(OnBankM)), SpeedMps);
		*Go = true;
		const double StartS = Time();
		double LastS = StartS;
		Bench.RunUntil([&]()
		{
			const FOsdsVehicleTelemetry T = Move->GetTelemetry();
			if (Vehicle->GetActorLocation().ContainsNaN() || !FMath::IsFinite(T.ForwardSpeedMps))
			{
				R.bFinite = false;
				return true;
			}
			// From 0.2 s on: the move onto the banking lands a step after the reset is asked for.
			if (T.SimTimeS - StartS > 0.2)
			{
				// Tilt from the banking's normal, not from the vertical.
				R.PeakTiltDeg = FMath::Max(R.PeakTiltDeg, FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector3d(Vehicle->GetActorUpVector()) | Normal, -1.0, 1.0))));
				R.PeakSpin = FMath::Max(R.PeakSpin, FVector3d(Vehicle->GetBody()->GetPhysicsAngularVelocityInRadians()).Size());
			}
			const FBoxSphereBounds Hull = Vehicle->GetBody()->Bounds;
			if ((Hull.Origin.Y + Hull.BoxExtent.Y) / 100.0 > WallFaceY - 0.1) R.WallS += T.SimTimeS - LastS;
			LastS = T.SimTimeS;
			return T.SimTimeS - StartS > 6.0;
		}, 10.0);
		R.EndMps = Move->GetTelemetry().ForwardSpeedMps;
		return R;
	}

	bool RunBankedWallTest(FAutomationTestBase& Test, const TCHAR* CarId)
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(Test, CarId, Car))
		{
			return false;
		}
		IConsoleVariable* BodyVar = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Vehicle.RoundedBody"));
		const int32 BodyShipped = BodyVar ? BodyVar->GetInt() : 1;
		ON_SCOPE_EXIT { if (BodyVar) BodyVar->Set(BodyShipped, ECVF_SetByCode); };
		for (const double BankDeg : { 24.0, 31.0 })
		{
			for (const double SpeedMps : { 30.0, 60.0 })
			{
				for (int32 Run = 0; Run < 2; ++Run)
				{
					const bool bJudged = Run == 1;
					if (BodyVar) BodyVar->Set(bJudged ? BodyShipped : 0, ECVF_SetByCode);
					const FBankedResult R = RunBankedWallCase(Test, Car, BankDeg, SpeedMps);
					const FString Line = FString::Printf(TEXT("CONTACT %s %-12s banked wall %2.0f deg %2.0f m/s: against the wall %.2f s, peak tilt from the banking %.1f deg, peak spin %.2f rad/s, end speed %.1f m/s, finite %d"),
						bJudged ? TEXT("shipped  ") : TEXT("box body "), CarId, BankDeg, SpeedMps, R.WallS, R.PeakTiltDeg, R.PeakSpin, R.EndMps, R.bFinite ? 1 : 0);
					UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
					Test.AddInfo(Line);
					if (bJudged)
					{
						const FString Case = FString::Printf(TEXT("banked wall %.0f deg %.0f m/s"), BankDeg, SpeedMps);
						Test.TestTrue(Case + TEXT(": finite"), R.bFinite);
						Test.TestTrue(FString::Printf(TEXT("%s: the car scraped the wall (%.2f s)"), *Case, R.WallS), R.WallS > 1.0);
						Test.TestTrue(FString::Printf(TEXT("%s: the car stays on its wheels (peak tilt %.1f deg)"), *Case, R.PeakTiltDeg), R.PeakTiltDeg < 20.0);
						Test.TestTrue(FString::Printf(TEXT("%s: no spin from the scrape (peak %.2f rad/s)"), *Case, R.PeakSpin), R.PeakSpin < 3.0);
					}
				}
			}
		}
		return true;
	}
}

#define OSDS_VEHICLE_BANKED_WALL(CarIdent) \
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehicleBankedWall_##CarIdent, "OSDS.Vehicle.CarContact.BankedWall." #CarIdent, CarContactTestFlags) \
	bool FOsdsVehicleBankedWall_##CarIdent::RunTest(const FString& Parameters) { return RunBankedWallTest(*this, TEXT(#CarIdent)); }

OSDS_VEHICLE_BANKED_WALL(stockcar)
OSDS_VEHICLE_BANKED_WALL(formulacar)
OSDS_VEHICLE_BANKED_WALL(nextgenstock)

#define OSDS_VEHICLE_WALL_GLANCE(CarIdent) \
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehicleWallGlance_##CarIdent, "OSDS.Vehicle.CarContact.Wall." #CarIdent, CarContactTestFlags) \
	bool FOsdsVehicleWallGlance_##CarIdent::RunTest(const FString& Parameters) { return RunWallGlanceTest(*this, TEXT(#CarIdent)); }

OSDS_VEHICLE_WALL_GLANCE(stockcar)
OSDS_VEHICLE_WALL_GLANCE(formulacar)
OSDS_VEHICLE_WALL_GLANCE(nextgenstock)

#define OSDS_VEHICLE_CAR_CONTACT(CarIdent) \
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehicleCarContact_##CarIdent, "OSDS.Vehicle.CarContact." #CarIdent, CarContactTestFlags) \
	bool FOsdsVehicleCarContact_##CarIdent::RunTest(const FString& Parameters) { return RunCarContactTest(*this, TEXT(#CarIdent)); }

OSDS_VEHICLE_CAR_CONTACT(formulacar)
OSDS_VEHICLE_CAR_CONTACT(stockcar)
OSDS_VEHICLE_CAR_CONTACT(nb2001)
OSDS_VEHICLE_CAR_CONTACT(nextgenstock)

#endif

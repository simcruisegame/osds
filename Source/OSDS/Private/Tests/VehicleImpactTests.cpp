// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include <atomic>

#include "Components/BoxComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsUnits.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"

/**
 * How hits move cars, against plain mechanics (after the Codex contact review, 2026-12-21):
 *
 *  - momentum: equal cars, nose to tail, closing at 1, 4 and 8 m/s and coasting. The car in front takes
 *    (1 + e) / 2 of the closing speed, e the restitution (0.1 shipped: about 55 %), and the pair keeps its
 *    momentum. A second hit 0.6 s after the first behaves the same (the contact guard must not eat it).
 *  - yaw impulse: 1,000 N s across the car, 1.5 m behind its centre of mass, turns a stock car at
 *    J r / Izz = 1000 x 1.5 / 3450 = 0.435 rad/s (Izz from data/cars/stockcar.json).
 *  - wall hits: 2, 5 and 12 degrees at 40 and 80 m/s into a concrete wall. Little bounce, no roll over.
 *  - squeeze: three cars side by side, the outer two lean in for 1.5 s; the middle one is not launched
 *    and all three come apart when the outer drivers straighten.
 */
namespace
{
	constexpr EAutomationTestFlags ImpactTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	/** Hold a lane (m) at a speed (m/s), or coast; a steer overrides the lane keeping. */
	void HoldLane(FOsdsVehicleDriverContext& C, double TargetMps, double LaneY, bool bCoast, TOptional<double> Steer = {})
	{
		const double Speed = C.Body.LinearVelocityMps.Size();
		C.Controls.Throttle = bCoast ? 0.0 : FMath::Clamp((TargetMps + 0.5 - Speed) * 0.6, 0.0, 1.0);
		C.Controls.Brake = 0.0;
		C.Controls.bThumbstickSteer = false;
		C.Controls.Steer = Steer.IsSet() ? Steer.GetValue()
			: FMath::Clamp(-0.12 * (C.Body.PositionM.Y - LaneY) - 0.08 * C.Body.LinearVelocityMps.Y, -0.08, 0.08);
	}

	double TiltDeg(const AOsdsVehicle* V)
	{
		return FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(V->GetActorUpVector().Z, -1.0, 1.0)));
	}

	struct FTapResult
	{
		double GainShare[2] = { -1.0, -1.0 };
		double MomentumShare[2] = { 1.0, 1.0 };
		double PeakTiltDeg = 0.0;
		bool bFinite = true;
	};

	/** Two coasting cars, the one behind closing at ClosingMps; with bRepeat a second hit 0.6 s after the first. */
	FTapResult RunTap(FAutomationTestBase& Test, const FOsdsCarDefinition& Car, double ClosingMps, bool bRepeat)
	{
		FTapResult R;
		constexpr double BaseMps = 30.0;
		const double LengthM = Car.CollisionBoxSizeM.Z;
		FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
		if (!Test.TestTrue(TEXT("bench world"), Bench.IsValid()))
		{
			R.bFinite = false;
			return R;
		}
		TSharedRef<std::atomic<bool>> Coast = MakeShared<std::atomic<bool>>(false);
		AOsdsVehicle* Back = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.05), [Coast](FOsdsVehicleDriverContext& C) { HoldLane(C, BaseMps, 0.0, Coast->load()); }, true);
		AOsdsVehicle* Front = Bench.SpawnVehicle(Car, FVector3d(LengthM + 1.0, 0.0, 0.05), [Coast](FOsdsVehicleDriverContext& C) { HoldLane(C, BaseMps, 0.0, Coast->load()); }, true);
		if (!Test.TestNotNull(TEXT("cars"), Back) || !Front)
		{
			R.bFinite = false;
			return R;
		}
		UOsdsVehicleMovementComponent* BackMove = Back->GetVehicleMovement();
		UOsdsVehicleMovementComponent* FrontMove = Front->GetVehicleMovement();
		auto Time = [BackMove]() { return BackMove->GetTelemetry().SimTimeS; };
		Bench.RunUntil([&]() { return Time() > 1.0; }, 5.0);
		BackMove->ResetVehicleRolling(Back->GetActorTransform(), BaseMps);
		FrontMove->ResetVehicleRolling(Front->GetActorTransform(), BaseMps);
		const double SettleAt = Time();
		Bench.RunUntil([&]() { return Time() > SettleAt + 2.0; }, 6.0);

		auto Gap = [&]() { return (Front->GetActorLocation().X - Back->GetActorLocation().X) / 100.0 - LengthM; };
		auto SpeedOf = [](const AOsdsVehicle* V) { return FVector3d(V->GetVelocity()).X / 100.0; };
		for (int32 Hit = 0; Hit < (bRepeat ? 2 : 1); ++Hit)
		{
			const double FrontNow = SpeedOf(Front);
			BackMove->ResetVehicleRolling(Back->GetActorTransform(), FrontNow + ClosingMps);
			*Coast = true;
			const double From = Time();
			double BackBefore = 0.0, FrontBefore = 0.0, TouchS = -1.0;
			Bench.RunUntil([&]()
			{
				if (Back->GetActorLocation().ContainsNaN() || Front->GetActorLocation().ContainsNaN())
				{
					R.bFinite = false;
					return true;
				}
				R.PeakTiltDeg = FMath::Max3(R.PeakTiltDeg, TiltDeg(Back), TiltDeg(Front));
				const double Now = Time();
				// From a step after the reset (it lands a step late) until the touch: the speeds just before.
				if (TouchS < 0.0 && Now - From > 0.02)
				{
					if (Gap() < 0.03) TouchS = Now;
					else { BackBefore = SpeedOf(Back); FrontBefore = SpeedOf(Front); }
				}
				return (TouchS > 0.0 && Now - TouchS > 0.3) || Now - From > 6.0;
			}, 10.0);
			if (TouchS < 0.0 || BackBefore <= 0.0)
			{
				return R;
			}
			const double Closing = BackBefore - FrontBefore;
			// Both cars coast and slow alike (drag, engine braking): half the difference of their changes is what the
			// hit passed on, free of that common slowdown (at 1 m/s closing it was a third of the answer).
			const double FrontChange = SpeedOf(Front) - FrontBefore, BackChange = SpeedOf(Back) - BackBefore;
			R.GainShare[Hit] = 0.5 * (FrontChange - BackChange) / FMath::Max(Closing, 0.1);
			// The pair's momentum against the total (equal masses, so speeds stand for it).
			R.MomentumShare[Hit] = (SpeedOf(Front) + SpeedOf(Back)) / (FrontBefore + BackBefore);
			if (bRepeat && Hit == 0)
			{
				// Back on the throttle for 0.45 s, then the second hit.
				*Coast = false;
				const double Wait = Time();
				Bench.RunUntil([&]() { return Time() > Wait + 0.45; }, 2.0);
			}
		}
		return R;
	}

	bool RunMomentumTest(FAutomationTestBase& Test, const TCHAR* CarId)
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(Test, CarId, Car))
		{
			return false;
		}
		for (const double Closing : { 1.0, 4.0, 8.0 })
		{
			for (const bool bRepeat : { false, true })
			{
				if (bRepeat && Closing != 8.0) continue;
				const FTapResult R = RunTap(Test, Car, Closing, bRepeat);
				const FString Case = FString::Printf(TEXT("%s closing %.0f m/s%s"), CarId, Closing, bRepeat ? TEXT(" twice") : TEXT(""));
				const FString Line = FString::Printf(TEXT("IMPACT %s: front car took %.2f / %.2f of the closing speed, pair kept %.4f / %.4f of its momentum, peak tilt %.1f deg, finite %d"),
					*Case, R.GainShare[0], R.GainShare[1], R.MomentumShare[0], R.MomentumShare[1], R.PeakTiltDeg, R.bFinite ? 1 : 0);
				UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
				Test.AddInfo(Line);
				Test.TestTrue(Case + TEXT(": finite"), R.bFinite);
				for (int32 Hit = 0; Hit < (bRepeat ? 2 : 1); ++Hit)
				{
					// (1 + e) / 2 for e from 0 to 0.3 (estimate): 0.5 to 0.65; a little either side for the coasting.
					Test.TestTrue(FString::Printf(TEXT("%s, hit %d: the front car takes about half the closing speed (%.2f)"), *Case, Hit + 1, R.GainShare[Hit]),
						R.GainShare[Hit] > 0.42 && R.GainShare[Hit] < 0.72);
					Test.TestTrue(FString::Printf(TEXT("%s, hit %d: momentum within 2 %% (%.4f)"), *Case, Hit + 1, R.MomentumShare[Hit]),
						FMath::Abs(R.MomentumShare[Hit] - 1.0) < 0.02);
				}
				Test.TestTrue(FString::Printf(TEXT("%s: no car tips (%.1f deg)"), *Case, R.PeakTiltDeg), R.PeakTiltDeg < 10.0);
			}
		}
		return true;
	}

	bool RunYawImpulseTest(FAutomationTestBase& Test, const TCHAR* CarId)
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(Test, CarId, Car))
		{
			return false;
		}
		for (const double Sign : { 1.0, -1.0 })
		{
			FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
			if (!Test.TestTrue(TEXT("bench world"), Bench.IsValid()))
			{
				return false;
			}
			AOsdsVehicle* V = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.05), [](FOsdsVehicleDriverContext& C) { HoldLane(C, 20.0, 0.0, false, 0.0); }, true);
			if (!Test.TestNotNull(TEXT("car"), V))
			{
				return false;
			}
			UOsdsVehicleMovementComponent* Move = V->GetVehicleMovement();
			auto Time = [Move]() { return Move->GetTelemetry().SimTimeS; };
			Bench.RunUntil([&]() { return Time() > 1.0; }, 5.0);
			Move->ResetVehicleRolling(V->GetActorTransform(), 20.0);
			const double At = Time();
			Bench.RunUntil([&]() { return Time() > At + 1.0; }, 3.0);
			UPrimitiveComponent* Body = V->GetBody();
			// The rigid body's own yaw inertia (kg cm^2 in its principal frame) against the car data.
			const double BodyIzz = Body->GetInertiaTensor().Z / 1.0e4;
			const double YawBefore = FVector3d(Body->GetPhysicsAngularVelocityInRadians()).Z;
			const FVector Forward = V->GetActorForwardVector();
			const FVector Right = V->GetActorRightVector();
			// 1,000 N s = 1,000 kg m/s = 100,000 kg cm/s, across the car, 1.5 m behind the centre of mass.
			Body->AddImpulseAtLocation(Right * (Sign * 100000.0), Body->GetCenterOfMass() - Forward * 150.0);
			const double Hit = Time();
			// Read back after a few game frames (the game thread's copy of the body lags the physics thread).
			Bench.RunUntil([&]() { return Time() > Hit + 0.03; }, 1.0);
			const double Change = FMath::Abs(FVector3d(Body->GetPhysicsAngularVelocityInRadians()).Z - YawBefore);
			// The car data keeps Godot's axes (y up): yaw is Unreal's z after the swap.
			const double Izz = OsdsUnits::GodotInertiaToUnrealAxes(Car.InertiaKgM2).Z;
			const double Expected = 1000.0 * 1.5 / Izz;
			const FString Line = FString::Printf(TEXT("IMPACT %s yaw impulse %s: yaw rate changed %.3f rad/s, expected %.3f (Izz %.0f kg m2 in the data, %.0f in the rigid body)"),
				CarId, Sign > 0.0 ? TEXT("right") : TEXT("left"), Change, Expected, Izz, BodyIzz);
			UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
			Test.AddInfo(Line);
			Test.TestTrue(FString::Printf(TEXT("the rigid body's yaw inertia is the car's (%.0f against %.0f kg m2)"), BodyIzz, Izz), FMath::Abs(BodyIzz - Izz) < 0.02 * Izz);
			// The tyres fight the turn for the 30 ms it takes to read it back (estimate): within 25 %.
			Test.TestTrue(Line, FMath::Abs(Change - Expected) < 0.25 * Expected);
		}
		return true;
	}

	bool RunWallHitTest(FAutomationTestBase& Test, const TCHAR* CarId)
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(Test, CarId, Car))
		{
			return false;
		}
		for (const double AngleDeg : { 2.0, 5.0, 12.0 })
		{
			for (const double SpeedMps : { 40.0, 80.0 })
			{
				FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
				if (!Test.TestTrue(TEXT("bench world"), Bench.IsValid()))
				{
					return false;
				}
				// A concrete wall 1 m high whose face crosses the car's path at X = 80 m.
				const double A = FMath::DegreesToRadians(AngleDeg);
				{
					FActorSpawnParameters Params;
					Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
					AActor* Wall = Bench.GetWorld()->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
					UBoxComponent* Box = NewObject<UBoxComponent>(Wall, TEXT("Wall"));
					Box->SetBoxExtent(OsdsUnits::ToUnrealLength(FVector3d(200.0, 0.3, 0.5)), false);
					Box->SetMobility(EComponentMobility::Static);
					Box->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
					Wall->SetRootComponent(Box);
					// The face toward the car passes through (80, 0): the box's centre sits 0.3 m behind it.
					const FVector3d Normal(FMath::Sin(A), FMath::Cos(A), 0.0);
					Box->SetWorldLocationAndRotation(OsdsUnits::ToUnrealLength(FVector3d(80.0, 0.0, 0.5) + Normal * 0.3), FRotator(0.0, -AngleDeg, 0.0));
					Box->RegisterComponent();
				}
				AOsdsVehicle* V = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.05), [SpeedMps](FOsdsVehicleDriverContext& C) { HoldLane(C, SpeedMps, 0.0, false, 0.0); }, true);
				if (!Test.TestNotNull(TEXT("car"), V))
				{
					return false;
				}
				UOsdsVehicleMovementComponent* Move = V->GetVehicleMovement();
				auto Time = [Move]() { return Move->GetTelemetry().SimTimeS; };
				Bench.RunUntil([&]() { return Time() > 1.0; }, 5.0);
				Move->ResetVehicleRolling(V->GetActorTransform(), SpeedMps);
				const FVector3d Normal(FMath::Sin(A), FMath::Cos(A), 0.0);
				const double Into = SpeedMps * FMath::Sin(A);
				const double StartS = Time();
				double HitS = -1.0, PeakTiltDeg = 0.0, MinNormalMps = 0.0, AlongBefore = SpeedMps, AlongAfter = 0.0, PeakUpMps = 0.0;
				bool bFinite = true;
				Bench.RunUntil([&]()
				{
					if (V->GetActorLocation().ContainsNaN())
					{
						bFinite = false;
						return true;
					}
					const double Now = Time();
					const FVector3d Vel = FVector3d(V->GetVelocity()) / 100.0;
					const double N = Vel | Normal;
					const double Along = Vel | FVector3d(FMath::Cos(A), -FMath::Sin(A), 0.0);
					PeakTiltDeg = FMath::Max(PeakTiltDeg, TiltDeg(V));
					PeakUpMps = FMath::Max(PeakUpMps, Vel.Z);
					if (HitS < 0.0 && Now - StartS > 0.05)
					{
						if (N < 0.5 * Into) HitS = Now;
						else AlongBefore = Along;
					}
					if (HitS > 0.0 && Now - HitS < 0.5) MinNormalMps = FMath::Min(MinNormalMps, N);
					if (HitS > 0.0 && Now - HitS < 0.5) AlongAfter = Along;
					return (HitS > 0.0 && Now - HitS > 1.5) || Now - StartS > 6.0;
				}, 10.0);
				const double Rebound = -MinNormalMps / FMath::Max(Into, 0.1);
				const FString Case = FString::Printf(TEXT("%s wall %.0f deg %.0f m/s"), CarId, AngleDeg, SpeedMps);
				const FString Line = FString::Printf(TEXT("IMPACT %s: hit %.2f s, into the wall %.1f m/s, bounced back %.2f of it, along the wall %.1f -> %.1f m/s, peak tilt %.1f deg, peak rise %.2f m/s, finite %d"),
					*Case, HitS > 0.0 ? HitS - StartS : -1.0, Into, Rebound, AlongBefore, AlongAfter, PeakTiltDeg, PeakUpMps, bFinite ? 1 : 0);
				UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
				Test.AddInfo(Line);
				Test.TestTrue(Case + TEXT(": met the wall"), HitS > 0.0);
				Test.TestTrue(Case + TEXT(": finite"), bFinite);
				// Restitution 0.1, and the car turned away by the hit: the bounce stays small (estimate).
				Test.TestTrue(FString::Printf(TEXT("%s: little bounce (%.2f)"), *Case, Rebound), Rebound < 0.5);
				Test.TestTrue(FString::Printf(TEXT("%s: stays on its wheels (%.1f deg)"), *Case, PeakTiltDeg), PeakTiltDeg < (AngleDeg < 10.0 ? 20.0 : 35.0));
				Test.TestTrue(FString::Printf(TEXT("%s: not launched (%.2f m/s up)"), *Case, PeakUpMps), PeakUpMps < 2.0);
			}
		}
		return true;
	}

	bool RunSqueezeTest(FAutomationTestBase& Test, const TCHAR* CarId)
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(Test, CarId, Car))
		{
			return false;
		}
		const double WidthM = Car.CollisionBoxSizeM.X;
		const double LaneM = WidthM + 0.2;
		FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
		if (!Test.TestTrue(TEXT("bench world"), Bench.IsValid()))
		{
			return false;
		}
		TSharedRef<std::atomic<bool>> Squeeze = MakeShared<std::atomic<bool>>(false);
		AOsdsVehicle* Cars[3];
		for (int32 i = 0; i < 3; ++i)
		{
			const double Lane = i * LaneM;
			// Positive steer is right (+Y): the left car leans right, the right car left.
			const double In = i == 0 ? 0.05 : i == 2 ? -0.05 : 0.0;
			Cars[i] = Bench.SpawnVehicle(Car, FVector3d(0.0, Lane, 0.05), [Squeeze, Lane, In](FOsdsVehicleDriverContext& C)
			{
				TOptional<double> Steer;
				if (Squeeze->load() && In != 0.0) Steer = In;
				HoldLane(C, 30.0, Lane, false, Steer);
			}, true);
			if (!Test.TestNotNull(TEXT("car"), Cars[i]))
			{
				return false;
			}
		}
		auto Time = [&]() { return Cars[0]->GetVehicleMovement()->GetTelemetry().SimTimeS; };
		Bench.RunUntil([&]() { return Time() > 1.0; }, 5.0);
		for (AOsdsVehicle* V : Cars) V->GetVehicleMovement()->ResetVehicleRolling(V->GetActorTransform(), 30.0);
		const double SettleAt = Time();
		Bench.RunUntil([&]() { return Time() > SettleAt + 2.0; }, 5.0);
		auto GapAt = [&](int32 i) { return (Cars[i + 1]->GetActorLocation().Y - Cars[i]->GetActorLocation().Y) / 100.0 - WidthM; };
		*Squeeze = true;
		const double StartS = Time();
		double MinGap = 1.0e9, PeakTilt = 0.0, PeakUp = 0.0;
		bool bFinite = true, bTouched = false, bReleased = false;
		Bench.RunUntil([&]()
		{
			const double Now = Time();
			for (const AOsdsVehicle* V : Cars)
			{
				if (V->GetActorLocation().ContainsNaN()) bFinite = false;
				PeakTilt = FMath::Max(PeakTilt, TiltDeg(V));
				PeakUp = FMath::Max(PeakUp, V->GetVelocity().Z / 100.0);
			}
			for (int32 i = 0; i < 2; ++i)
			{
				const double G = GapAt(i);
				MinGap = FMath::Min(MinGap, G);
				if (G < 0.03) bTouched = true;
			}
			if (!bReleased && Now - StartS > 1.5)
			{
				*Squeeze = false;
				bReleased = true;
			}
			return !bFinite || Now - StartS > 5.0;
		}, 10.0);
		const double EndGap = FMath::Min(GapAt(0), GapAt(1));
		const FString Line = FString::Printf(TEXT("IMPACT %s three-car squeeze: touched %d, min gap %.3f m, end gap %.3f m, peak tilt %.1f deg, peak rise %.2f m/s, finite %d"),
			CarId, bTouched ? 1 : 0, MinGap, EndGap, PeakTilt, PeakUp, bFinite ? 1 : 0);
		UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
		Test.AddInfo(Line);
		Test.TestTrue(TEXT("squeeze: the cars touched"), bTouched);
		Test.TestTrue(TEXT("squeeze: finite"), bFinite);
		Test.TestTrue(FString::Printf(TEXT("squeeze: no car passes into another (%.3f m)"), MinGap), MinGap > -0.25);
		Test.TestTrue(FString::Printf(TEXT("squeeze: no car tips (%.1f deg)"), PeakTilt), PeakTilt < 20.0);
		Test.TestTrue(FString::Printf(TEXT("squeeze: the middle car is not launched (%.2f m/s up)"), PeakUp), PeakUp < 1.5);
		Test.TestTrue(FString::Printf(TEXT("squeeze: apart once released (%.3f m)"), EndGap), EndGap > 0.02);
		return true;
	}
}

namespace
{
	/**
	 * Logged only: the square 50 km/h hit into a braked car (OSDS.Vehicle.Crash) under the old and new panel
	 * material and the old and new knock budget, to see which one lets small cars pass through each other.
	 */
	bool RunCrashAbTest(FAutomationTestBase& Test, const TCHAR* CarId)
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(Test, CarId, Car))
		{
			return false;
		}
		IConsoleVariable* KnockVar = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Vehicle.KnockMps"));
		const float KnockShipped = KnockVar ? KnockVar->GetFloat() : 8.f;
		ON_SCOPE_EXIT { if (KnockVar) KnockVar->Set(KnockShipped, ECVF_SetByCode); };
		for (int32 Mix = 0; Mix < 4; ++Mix)
		{
			const bool bOldMaterial = (Mix & 1) != 0;
			const bool bOldBudget = (Mix & 2) != 0;
			if (KnockVar) KnockVar->Set(bOldBudget ? 4.f : KnockShipped, ECVF_SetByCode);
			if (IConsoleVariable* Refill = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Vehicle.KnockRefillMps"))) Refill->Set(bOldBudget ? 1.f : 8.f, ECVF_SetByCode);
			FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, false);
			AOsdsVehicle* Striker = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.05), nullptr, true);
			AOsdsVehicle* Parked = Bench.SpawnVehicle(Car, FVector3d(80.0, 0.0, 0.05), nullptr, true);
			if (!Striker || !Parked)
			{
				return false;
			}
			// The new panels come from the switch; the old ones are set by hand below.
			if (IConsoleVariable* Panels = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Vehicle.SaferPanels"))) Panels->Set(bOldMaterial ? 0 : 1, ECVF_SetByCode);
			if (bOldMaterial)
			{
				UPhysicalMaterial* Old = NewObject<UPhysicalMaterial>(GetTransientPackage());
				Old->Friction = 0.3f;
				Old->bOverrideFrictionCombineMode = true;
				Old->FrictionCombineMode = EFrictionCombineMode::Min;
				Old->Restitution = 0.25f;
				Striker->GetBody()->SetPhysMaterialOverride(Old);
				Parked->GetBody()->SetPhysMaterialOverride(Old);
			}
			UOsdsVehicleMovementComponent* Move = Striker->GetVehicleMovement();
			auto Time = [Move]() { return Move->GetTelemetry().SimTimeS; };
			Bench.RunUntil([&]() { return Time() > 1.0; }, 5.0);
			Parked->SetBrake(1.0f);
			Striker->SetThrottle(1.0f);
			bool bAtSpeed = false, bThrough = false;
			double MinGap = 1.0e9, Impact = -1.0;
			Bench.RunUntil([&]()
			{
				const FOsdsVehicleTelemetry T = Move->GetTelemetry();
				if (!bAtSpeed && T.SpeedKph >= 50.0)
				{
					bAtSpeed = true;
					Striker->SetThrottle(0.0f);
				}
				if (bAtSpeed && Impact < 0.0 && T.SpeedKph < 40.0) Impact = T.SimTimeS;
				bThrough |= Striker->GetActorLocation().X > Parked->GetActorLocation().X;
				MinGap = FMath::Min(MinGap, (Parked->GetActorLocation().X - Striker->GetActorLocation().X) / 100.0);
				return Impact > 0.0 && T.SimTimeS - Impact > 3.0;
			}, 60.0);
			const FString Line = FString::Printf(TEXT("IMPACT %s crash A/B, %s material, %s budget: closest centres %.2f m (length %.2f m)%s"),
				CarId, bOldMaterial ? TEXT("old") : TEXT("new"), bOldBudget ? TEXT("old 4 m/s") : TEXT("new"), MinGap, Car.CollisionBoxSizeM.Z, bThrough ? TEXT(", PASSED THROUGH") : TEXT(""));
			UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
			Test.AddInfo(Line);
		}
		return true;
	}
}

namespace
{
	/** The settings under test (off in 4.3): the emergency-cap knock budget and the low-bounce panels. */
	struct FUnderTest
	{
		TArray<TPair<IConsoleVariable*, FString>> Saved;
		explicit FUnderTest(bool bPanels)
		{
			const TPair<const TCHAR*, const TCHAR*> Values[] = { { TEXT("osds.Vehicle.KnockMps"), TEXT("8") }, { TEXT("osds.Vehicle.KnockRadPerS"), TEXT("3") },
				{ TEXT("osds.Vehicle.KnockRefillMps"), TEXT("8") }, { TEXT("osds.Vehicle.KnockRefillRadPerS"), TEXT("3") }, { TEXT("osds.Vehicle.SaferPanels"), bPanels ? TEXT("1") : TEXT("0") } };
			for (const auto& V : Values)
			{
				if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(V.Key))
				{
					Saved.Emplace(Var, Var->GetString());
					Var->Set(V.Value, ECVF_SetByCode);
				}
			}
		}
		~FUnderTest()
		{
			for (const auto& S : Saved) S.Key->Set(*S.Value, ECVF_SetByCode);
		}
	};
}

#define OSDS_VEHICLE_IMPACT(Name, Runner, CarIdent) \
	IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehicleImpact_##Name##_##CarIdent, "OSDS.Vehicle.CarContact." #Name "." #CarIdent, ImpactTestFlags) \
	bool FOsdsVehicleImpact_##Name##_##CarIdent::RunTest(const FString&) { FUnderTest UnderTest(FCString::Strcmp(TEXT(#Name), TEXT("CrashAB")) != 0); return Runner(*this, TEXT(#CarIdent)); }

OSDS_VEHICLE_IMPACT(Momentum, RunMomentumTest, stockcar)
OSDS_VEHICLE_IMPACT(Momentum, RunMomentumTest, nextgenstock)
OSDS_VEHICLE_IMPACT(YawImpulse, RunYawImpulseTest, stockcar)
OSDS_VEHICLE_IMPACT(WallHit, RunWallHitTest, stockcar)
OSDS_VEHICLE_IMPACT(WallHit, RunWallHitTest, nextgenstock)
OSDS_VEHICLE_IMPACT(Squeeze, RunSqueezeTest, stockcar)
OSDS_VEHICLE_IMPACT(Squeeze, RunSqueezeTest, nextgenstock)
OSDS_VEHICLE_IMPACT(CrashAB, RunCrashAbTest, nb2001)
OSDS_VEHICLE_IMPACT(CrashAB, RunCrashAbTest, mustang65)

#endif

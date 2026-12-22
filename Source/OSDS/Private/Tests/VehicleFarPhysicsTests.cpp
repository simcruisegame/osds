// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Components/BoxComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Misc/ScopeExit.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsFarPhysics.h"
#include "Vehicle/OsdsPhysicsClock.h"
#include "Vehicle/OsdsUnits.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"

namespace OsdsFarPhysicsTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;
	using EFarMode = OsdsFarPhysics::EMode;

	/** The drive: settle, pull away, cruise through a gentle bend each way, brake. */
	constexpr double FarEndS = 16.0;

	FOsdsVehicleControls FarScriptAt(double SimTimeS, double PullAway)
	{
		FOsdsVehicleControls C;
		if (SimTimeS < 0.5) return C;
		C.Throttle = SimTimeS < 7.0 ? PullAway : SimTimeS < 13.0 ? 0.25 : 0.0;
		C.Steer = SimTimeS > 8.0 && SimTimeS < 10.0 ? 0.1 : SimTimeS > 10.0 && SimTimeS < 12.0 ? -0.1 : 0.0;
		C.Brake = SimTimeS > 13.5 ? 0.4 : 0.0;
		return C;
	}

	struct FFarDrive
	{
		bool bReached = false;
		TArray<FOsdsStepPose> Poses;
		TArray<FOsdsVehicleTelemetry> Frames;
		FOsdsVehicleTelemetry End;
	};

	/** One drive; RateAt says what the game would tell the physics at that time. */
	FFarDrive DriveFar(FAutomationTestBase& Test, const FOsdsCarDefinition& Car, TFunctionRef<EFarMode(double)> RateAt)
	{
		FFarDrive R;
		FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0);
		// A tank to burn means a race car: a light foot, so its wheels do not spin.
		const double PullAway = Car.FuelStartKg > 0.0 ? 0.25 : 0.8;
		AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.03),
			[PullAway](FOsdsVehicleDriverContext& C) { C.Controls = FarScriptAt(C.SimTimeS, PullAway); });
		if (!Test.TestNotNull(TEXT("bench car"), Vehicle)) return R;
		const UOsdsVehicleMovementComponent* Read = Vehicle->GetVehicleMovement();
		UOsdsVehicleMovementComponent* Move = Vehicle->GetVehicleMovement();
		Read->SetPoseTrace(true);
		Bench.RunUntil([&]()
		{
			TArray<FOsdsStepPose> Some;
			Read->TakeStepPoses(Some);
			R.Poses.Append(Some);
			R.End = Read->GetTelemetry();
			R.Frames.Add(R.End);
			Move->SetFarPhysics(RateAt(R.End.SimTimeS));
			R.bReached = R.End.SimTimeS >= FarEndS;
			return R.bReached;
		}, FarEndS + 5.0);
		return R;
	}

	/** The largest acceleration between steps (m/s^2), from where the body was on each: a jump in place or speed shows here. */
	double FarWorstStepMps2(const TArray<FOsdsStepPose>& Poses, double FromS, bool& bOutWhole)
	{
		double Worst = 0.0;
		bOutWhole = Poses.Num() > 100;
		for (int32 i = 2; i < Poses.Num(); ++i)
		{
			if (Poses[i].Step != Poses[i - 1].Step + 1) bOutWhole = false;
			if (Poses[i].Step * Poses[i].StepS < FromS) continue;
			const FVector3d Second = Poses[i].PositionM - 2.0 * Poses[i - 1].PositionM + Poses[i - 2].PositionM;
			Worst = FMath::Max(Worst, Second.Size() / FMath::Square(Poses[i].StepS));
		}
		return Worst;
	}

	double FarMeanTreadC(const FOsdsVehicleTelemetry& T)
	{
		double Sum = 0.0;
		for (const FOsdsWheelTelemetry& W : T.Wheels) Sum += W.TreadC;
		return T.Wheels.Num() > 0 ? Sum / T.Wheels.Num() : 0.0;
	}

	/** osds.Vehicle.FarRays for one part of a test. */
	void SetFarRays(int32 Rays)
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Vehicle.FarRays"))) Var->Set(Rays, ECVF_SetByCode);
	}

	void SpawnFarWall(UWorld* World, const FVector3d& CentreM, const FVector3d& HalfM, double YawDeg = 0.0)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AActor* Actor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
		UBoxComponent* Box = NewObject<UBoxComponent>(Actor, TEXT("Wall"));
		Box->SetBoxExtent(OsdsUnits::ToUnrealLength(HalfM), false);
		Box->SetMobility(EComponentMobility::Static);
		Box->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		Actor->SetRootComponent(Box);
		Box->SetWorldLocationAndRotation(OsdsUnits::ToUnrealLength(CentreM), FRotator(0.0, YawDeg, 0.0));
		Box->RegisterComponent();
	}
}

using namespace OsdsFarPhysicsTest;

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFarPhysicsRuleTest, "OSDS.Vehicle.FarPhysics.Rule", OsdsFarPhysicsTest::Flags)
bool FOsdsFarPhysicsRuleTest::RunTest(const FString& Parameters)
{
	using namespace OsdsFarPhysics;
	const FVector3d Here = FVector3d::ZeroVector, V60(60.0, 0.0, 0.0);
	// Two 5 m cars.
	auto Near = [&](const FVector3d& Apart, const FVector3d& OtherMps) { return AreCarsNear(Here, V60, 2.5, Here + Apart, OtherMps, 2.5); };
	TestTrue(TEXT("side by side is near"), Near(FVector3d(0.0, 2.2, 0.0), V60));
	TestTrue(TEXT("nose to tail is near"), Near(FVector3d(7.0, 0.0, 0.0), V60));
	TestFalse(TEXT("20 m ahead at the same speed is far"), Near(FVector3d(20.0, 0.0, 0.0), V60));
	TestTrue(TEXT("20 m ahead and 30 m/s slower is near: it closes 15 m in half a second"), Near(FVector3d(20.0, 0.0, 0.0), FVector3d(30.0, 0.0, 0.0)));
	TestFalse(TEXT("20 m ahead and pulling away is far"), Near(FVector3d(20.0, 0.0, 0.0), FVector3d(90.0, 0.0, 0.0)));
	TestTrue(TEXT("a stopped car 35 m ahead at 60 m/s is near"), Near(FVector3d(35.0, 0.0, 0.0), FVector3d::ZeroVector));
	TestFalse(TEXT("a stopped car 60 m ahead is not yet"), Near(FVector3d(60.0, 0.0, 0.0), FVector3d::ZeroVector));
	// Whoever asks, the answer is the same.
	TestEqual(TEXT("the rule is the same both ways"), AreCarsNear(FVector3d(35.0, 0.0, 0.0), FVector3d::ZeroVector, 2.5, Here, V60, 2.5), true);
	// Two far cars cannot touch before the game looks again: a slow frame is 0.1 s, and each can pull 2 g more.
	TestTrue(TEXT("the look ahead covers a slow frame five times"), LookAheadS >= 0.5);
	TestTrue(TEXT("the margin covers 2 g over the look ahead"), CarMarginM >= 0.5 * 2.0 * 9.80665 * LookAheadS * LookAheadS);

	// 55 m/s round a 74 m circle, turning to the right (+Y): the middle of the turn is at (0, 74).
	const double RadiusM = 74.0;
	const FVector3d V55(55.0, 0.0, 0.0), Round(0.0, 0.0, 55.0 / RadiusM), Nose(1.0, 0.0, 0.0), Corner(2.3, -0.9, 0.0), Middle(0.0, RadiusM, 0.0);
	const double AheadS = AheadReachM(55.0) / 55.0, CornerM = FVector3d::Dist(Corner, Middle);
	const double CurvedM = FVector3d::Dist(Corner + PathM(Corner, V55, PathTurn(V55, Nose, Round), AheadS), Middle);
	const double StraightM = FVector3d::Dist(Corner + PathM(Corner, V55, FVector3d::ZeroVector, AheadS), Middle);
	TestTrue(FString::Printf(TEXT("the look ahead stays on the circle (%.2f m off)"), CurvedM - CornerM), FMath::Abs(CurvedM - CornerM) < 0.2);
	TestTrue(FString::Printf(TEXT("a straight one leaves it (%.2f m)"), StraightM - CornerM), StraightM - CornerM > 2.0);
	TestTrue(TEXT("a car that slides 20 degrees off its nose is looked at straight ahead"), PathTurn(V55.RotateAngleAxis(20.0, FVector3d::UnitZ()), Nose, Round).IsZero());
	TestTrue(TEXT("and so is one going backwards"), PathTurn(-V55, Nose, Round).IsZero());

	const double Step = 1.0 / 360.0;
	TestFalse(TEXT("the speed its own forces give is no touch"), WasTouched(V60, V60 + FVector3d(0.0, 0.0, 0.0001), Step));
	TestTrue(TEXT("a 1 cm/s knock in a step is a touch"), WasTouched(V60, V60 + FVector3d(0.0, 0.01, 0.0), Step));
	return true;
}

/** The game's side of the rule on a bench: other cars, walls beside and ahead, the road itself. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFarPhysicsNearTest, "OSDS.Vehicle.FarPhysics.Near", OsdsFarPhysicsTest::Flags)
bool FOsdsFarPhysicsNearTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb2001"), Car)) return false;
	FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0);
	if (!TestTrue(TEXT("bench world"), Bench.IsValid())) return false;
	// The full brake holds a car still. The brake pedal alone, at a standstill, is reverse gear with that much throttle:
	// the cars went backwards at 2.7 m/s when the walls were asked for, so "ahead" was behind them.
	auto Parked = [](FOsdsVehicleDriverContext& C) { C.Controls = FOsdsVehicleControls(); C.Controls.bFullBrake = true; };
	auto Reverse = [](FOsdsVehicleDriverContext& C) { C.Controls = FOsdsVehicleControls(); C.Controls.Brake = 1.0; };
	const double HalfWidthM = 0.5 * Car.CollisionBoxSizeM.X, HalfLengthM = 0.5 * Car.CollisionBoxSizeM.Z;
	AOsdsVehicle* Alone = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.03), Parked);
	AOsdsVehicle* PairA = Bench.SpawnVehicle(Car, FVector3d(200.0, 0.0, 0.03), Parked);
	// Bumper to bumper, half a metre inside the margin of the rule and half a metre outside it. (8 m between the middles
	// was the old spot: 4.35 m between two cars of 3.65 m, outside the margin of 3.5 m.)
	const double InsideM = OsdsFarPhysics::CarMarginM - 0.5, OutsideM = OsdsFarPhysics::CarMarginM + 0.5;
	AOsdsVehicle* PairB = Bench.SpawnVehicle(Car, FVector3d(200.0 + 2.0 * HalfLengthM + InsideM, 0.0, 0.03), Parked);
	AOsdsVehicle* ApartA = Bench.SpawnVehicle(Car, FVector3d(300.0, 0.0, 0.03), Parked);
	AOsdsVehicle* ApartB = Bench.SpawnVehicle(Car, FVector3d(300.0 + 2.0 * HalfLengthM + OutsideM, 0.0, 0.03), Parked);
	AOsdsVehicle* Beside = Bench.SpawnVehicle(Car, FVector3d(400.0, 0.0, 0.03), Parked);
	AOsdsVehicle* Ahead = Bench.SpawnVehicle(Car, FVector3d(600.0, 0.0, 0.03), Parked);
	AOsdsVehicle* Turning = Bench.SpawnVehicle(Car, FVector3d(900.0, 0.0, 0.03), Parked);
	AOsdsVehicle* NoseDown = Bench.SpawnVehicle(Car, FVector3d(1200.0, 0.0, 0.03), Reverse);
	if (!TestTrue(TEXT("cars"), Alone && PairA && PairB && ApartA && ApartB && Beside && Ahead && Turning && NoseDown)) return false;
	// The outer wall of a 74 m turn to the right, 1.5 m from the car's side.
	const double TurnM = 74.0;
	for (double AtDeg = -4.0; AtDeg <= 30.0; AtDeg += 2.0)
	{
		const double At = FMath::DegreesToRadians(AtDeg), WallM = TurnM + HalfWidthM + 1.5 + 0.2;
		SpawnFarWall(Bench.GetWorld(), FVector3d(900.0 + WallM * FMath::Sin(At), TurnM - WallM * FMath::Cos(At), 0.5), FVector3d(1.4, 0.2, 0.5), AtDeg);
	}
	SpawnFarWall(Bench.GetWorld(), FVector3d(400.0, HalfWidthM + 0.6 + 0.2, 0.5), FVector3d(20.0, 0.2, 0.5));
	SpawnFarWall(Bench.GetWorld(), FVector3d(600.0 + HalfLengthM + 2.0 + 0.2, 0.0, 0.5), FVector3d(0.2, 5.0, 0.5));
	SpawnFarWall(Bench.GetWorld(), FVector3d(1200.0 + HalfLengthM + 15.0 + 0.2, 0.0, 0.5), FVector3d(0.2, 5.0, 0.5));
	Bench.RunUntil([&]() { return Alone->GetVehicleMovement()->GetTelemetry().SimTimeS > 1.0; }, 5.0);
	TestFalse(TEXT("alone on the road: no car near"), Alone->IsNearAnotherCar());
	TestFalse(TEXT("alone on the road: the road is not a wall"), Alone->IsNearWall());
	TestTrue(FString::Printf(TEXT("%.1f m between the bumpers: near, seen from the first"), InsideM), PairA->IsNearAnotherCar());
	TestTrue(FString::Printf(TEXT("%.1f m between the bumpers: near, seen from the second"), InsideM), PairB->IsNearAnotherCar());
	TestFalse(FString::Printf(TEXT("%.1f m between the bumpers, standing: not near"), OutsideM), ApartA->IsNearAnotherCar());
	TestTrue(TEXT("a wall 0.6 m beside the car is near"), Beside->IsNearWall());
	TestTrue(TEXT("a wall 2 m ahead of the car is near"), Ahead->IsNearWall());
	TestFalse(TEXT("walls are not cars"), Beside->IsNearAnotherCar());
	const FVector3d V55(55.0, 0.0, 0.0), Round(0.0, 0.0, 55.0 / TurnM);
	TestFalse(TEXT("55 m/s round a turn, 1.5 m inside its outer wall: the wall is not ahead"), Turning->IsWallNearAt(V55, Round));
	TestTrue(TEXT("the same car when it stops turning: it is"), Turning->IsWallNearAt(V55, FVector3d::ZeroVector));
	// It pulls away backwards, which puts its nose down as braking does.
	const double NoseDownDeg = -FMath::RadiansToDegrees(FMath::Asin(NoseDown->GetActorForwardVector().Z));
	// Far enough down for the case to mean something: a look along the body, from the same place, meets the road before
	// the wall (from about 1.2 degrees). An angle alone would go stale with the car's springs.
	const FVector NoseWay = NoseDown->GetActorForwardVector();
	const FVector NoseFrom = NoseDown->GetActorLocation() - NoseDown->GetActorUpVector() * (0.4 * 0.5 * OsdsUnits::ToUnrealLength(Car.CollisionBoxSizeM.Y));
	FHitResult AlongBody;
	const bool bAlongBody = Bench.GetWorld()->LineTraceSingleByChannel(AlongBody, NoseFrom, NoseFrom + NoseWay * OsdsUnits::ToUnrealLength(HalfLengthM + OsdsFarPhysics::AheadReachM(55.0)),
		ECC_Vehicle, FCollisionQueryParams(SCENE_QUERY_STAT(OsdsFarNoseDown), false, NoseDown));
	TestTrue(FString::Printf(TEXT("the reversing car's nose is down (%.2f deg): along its body the road comes before the wall"), NoseDownDeg), bAlongBody && AlongBody.ImpactNormal.Z > 0.5);
	TestTrue(TEXT("55 m/s with the nose down, a wall 15 to 17 m ahead: it is near"), NoseDown->IsWallNearAt(V55, FVector3d::ZeroVector));
	TestTrue(TEXT("and when it drifts out at 2 m/s while it turns"), Turning->IsWallNearAt(V55 + FVector3d(0.0, -2.0, 0.0), Round));
	return true;
}

/**
 * The same drive at the full rate and with the car going far and near again every 0.7 s. The change of rate shows
 * nowhere: no step without its place, no jump in place or speed, and the same tyres and tank at the end. The bars
 * are estimates: 0.3 m/s, 1 % of the distance, 1 C and 1 % of the fuel burned after 16 s.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFarPhysicsNoJumpTest, "OSDS.Vehicle.FarPhysics.NoJump", OsdsFarPhysicsTest::Flags)
bool FOsdsFarPhysicsNoJumpTest::RunTest(const FString& Parameters)
{
	// A road car and a stock car with a modelled tank.
	for (const TCHAR* CarId : { TEXT("nb2001"), TEXT("nextgenstock") })
	{
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(*this, CarId, Car)) return false;
		const FFarDrive Full = DriveFar(*this, Car, [](double) { return EFarMode::Near; });
		const FFarDrive Mixed = DriveFar(*this, Car, [](double S) { return FMath::FloorToInt(S / 0.7) % 2 == 1 ? EFarMode::Far : EFarMode::Near; });
		const FFarDrive Far = DriveFar(*this, Car, [](double) { return EFarMode::Far; });
		SetFarRays(1);
		const FFarDrive OneRay = DriveFar(*this, Car, [](double) { return EFarMode::Far; });
		SetFarRays(3);
		if (!TestTrue(FString::Printf(TEXT("%s: the drives ran to the end"), CarId), Full.bReached && Mixed.bReached && Far.bReached && OneRay.bReached)) return false;

		TestEqual(FString::Printf(TEXT("%s: full rate runs the model on every step"), CarId), Full.End.ModelRuns, Full.End.PhysicsSteps);
		// Only while the car goes faster than MinSpeedMps: below it the full rate is the rule, and how much of the drive
		// that is depends on the car (the Miata 1.9 s of 16, the stock car on its light foot 4.4 s, 0.52 of all steps).
		// A touch that was none would add 0.5 s at the full rate, 0.024 to 0.029 here.
		int64 FarRuns = 0, FarSteps = 0;
		for (int32 i = 1; i < Far.Frames.Num(); ++i)
		{
			const FOsdsVehicleTelemetry& From = Far.Frames[i - 1];
			const FOsdsVehicleTelemetry& To = Far.Frames[i];
			if (FMath::Min(From.ForwardSpeedMps, To.ForwardSpeedMps) < OsdsFarPhysics::MinSpeedMps + 0.2) continue;
			FarRuns += To.ModelRuns - From.ModelRuns;
			FarSteps += To.PhysicsSteps - From.PhysicsSteps;
		}
		const double FarShare = static_cast<double>(FarRuns) / FMath::Max<int64>(FarSteps, 1);
		TestTrue(FString::Printf(TEXT("%s: most of the drive is fast enough to be far (%lld of %lld steps)"), CarId, FarSteps, Far.End.PhysicsSteps), 2 * FarSteps > Far.End.PhysicsSteps);
		TestTrue(FString::Printf(TEXT("%s: far and over %.0f m/s, the model runs on a third of the steps (%.3f)"), CarId, OsdsFarPhysics::MinSpeedMps, FarShare), FarShare < 0.355);

		bool bWholeFull = false, bWholeMixed = false, bWholeFar = false, bWholeOneRay = false;
		// From 1 s: the car has settled on its springs.
		const double AFull = FarWorstStepMps2(Full.Poses, 1.0, bWholeFull);
		const double AMixed = FarWorstStepMps2(Mixed.Poses, 1.0, bWholeMixed);
		const double AFar = FarWorstStepMps2(Far.Poses, 1.0, bWholeFar);
		const double AOneRay = FarWorstStepMps2(OneRay.Poses, 1.0, bWholeOneRay);
		TestTrue(FString::Printf(TEXT("%s: every step has its place"), CarId), bWholeFull && bWholeMixed && bWholeFar && bWholeOneRay);
		TestTrue(FString::Printf(TEXT("%s: no jump between steps (%.1f m/s2 changing rate, %.1f at the full rate)"), CarId, AMixed, AFull), AMixed < AFull + 3.0);
		TestTrue(FString::Printf(TEXT("%s: no hop or chatter in a long drive at the low rate (%.1f m/s2 far, %.1f at the full rate)"), CarId, AFar, AFull), AFar < AFull + 3.0);
		TestTrue(FString::Printf(TEXT("%s: nor with one ground ray a tyre (%.1f m/s2)"), CarId, AOneRay), AOneRay < AFull + 3.0);

		for (const FFarDrive* R : { &Mixed, &Far, &OneRay })
		{
			const TCHAR* Name = R == &Mixed ? TEXT("changing rate") : R == &Far ? TEXT("far") : TEXT("far, one ray");
			// From frame to frame the tread's heat and the tank move as they do at the full rate.
			double TreadStep = 0.0, FuelStep = 0.0, TreadStepFull = 0.0, FuelStepFull = 0.0;
			auto Steps = [](const TArray<FOsdsVehicleTelemetry>& Frames, double& Tread, double& Fuel)
			{
				for (int32 i = 1; i < Frames.Num(); ++i)
				{
					if (Frames[i - 1].SimTimeS < 1.0) continue;
					Tread = FMath::Max(Tread, FMath::Abs(FarMeanTreadC(Frames[i]) - FarMeanTreadC(Frames[i - 1])));
					Fuel = FMath::Max(Fuel, FMath::Abs(Frames[i].FuelKg - Frames[i - 1].FuelKg));
				}
			};
			Steps(Full.Frames, TreadStepFull, FuelStepFull);
			Steps(R->Frames, TreadStep, FuelStep);
			const double DistM = Full.Poses.Last().PositionM.X;
			const double OffM = FVector3d::Dist(R->Poses.Last().PositionM, Full.Poses.Last().PositionM);
			const double OffMps = FMath::Abs(R->End.SpeedMps - Full.End.SpeedMps);
			const double OffC = FMath::Abs(FarMeanTreadC(R->End) - FarMeanTreadC(Full.End));
			// From the car file's tank: the first game frame can come before the first physics step, and reads 0 kg.
			const double BurnedFull = Car.FuelStartKg - Full.End.FuelKg, Burned = Car.FuelStartKg - R->End.FuelKg;
			const FString Line = FString::Printf(TEXT("FARPHYSICS %s %-13s off the full rate after %.0f s: %.3f m of %.0f, %.3f m/s of %.1f, tread %.2f C, fuel %.4f against %.4f kg; worst frame step tread %.3f C (%.3f full), fuel %.5f kg (%.5f full); model runs %lld of %lld; step cost %.1f us (%.1f full)"),
				CarId, Name, FarEndS, OffM, DistM, OffMps, Full.End.SpeedMps, OffC, Burned, BurnedFull, TreadStep, TreadStepFull, FuelStep, FuelStepFull,
				R->End.ModelRuns, R->End.PhysicsSteps, R->End.MeanStepMicroseconds, Full.End.MeanStepMicroseconds);
			UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
			AddInfo(Line);
			TestTrue(FString::Printf(TEXT("%s %s: same speed (%.3f m/s off)"), CarId, Name, OffMps), OffMps < 0.3);
			TestTrue(FString::Printf(TEXT("%s %s: same place (%.2f m off in %.0f)"), CarId, Name, OffM, DistM), OffM < 0.01 * DistM);
			TestTrue(FString::Printf(TEXT("%s %s: same tyre heat (%.2f C off)"), CarId, Name, OffC), OffC < 1.0);
			TestTrue(FString::Printf(TEXT("%s %s: no jump in tyre heat"), CarId, Name), TreadStep < 1.5 * TreadStepFull + 0.05);
			if (Car.FuelStartKg > 0.0)
			{
				TestTrue(FString::Printf(TEXT("%s %s: fuel was burned (%.4f kg)"), CarId, Name, BurnedFull), BurnedFull > 0.0);
				TestTrue(FString::Printf(TEXT("%s %s: same fuel burned"), CarId, Name), FMath::Abs(Burned - BurnedFull) < 0.01 * BurnedFull);
				// A frame may hold two model runs of three steps where the full rate has six of one, or start in a run: one run more.
				TestTrue(FString::Printf(TEXT("%s %s: no jump in the tank"), CarId, Name), FuelStep < 1.6 * FuelStepFull);
			}
		}
	}
	return true;
}

/**
 * A far car runs into a wall the game never told it about: it is at the full rate once the held steps are
 * used up (at most two), and it ends no worse than a car at the full rate all along.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFarPhysicsTouchTest, "OSDS.Vehicle.FarPhysics.Touch", OsdsFarPhysicsTest::Flags)
bool FOsdsFarPhysicsTouchTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nextgenstock"), Car)) return false;
	double PeakTiltDeg[2] = { 0.0, 0.0 }, EndMps[2] = { 0.0, 0.0 };
	for (int32 Case = 0; Case < 2; ++Case)
	{
		const bool bFar = Case == 1;
		FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0);
		if (!TestTrue(TEXT("bench world"), Bench.IsValid())) return false;
		// The car goes 30 m/s along a wall 0.2 m beside it and is knocked 3 m/s toward it (the tyres stop a slide within half a metre).
		const double HalfWidthM = 0.5 * Car.CollisionBoxSizeM.X;
		SpawnFarWall(Bench.GetWorld(), FVector3d(150.0, HalfWidthM + 0.2 + 0.3, 0.5), FVector3d(400.0, 0.3, 0.6));
		TSharedRef<bool> Kick = MakeShared<bool>(false);
		AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.03), [Kick](FOsdsVehicleDriverContext& C)
		{
			C.Controls = FOsdsVehicleControls();
			C.Controls.Throttle = 0.3;
			if (*Kick)
			{
				C.Body.LinearVelocityMps.Y = 3.0;
				C.bBodyStateChanged = true;
				*Kick = false;
			}
		});
		if (!TestNotNull(TEXT("car"), Vehicle)) return false;
		UOsdsVehicleMovementComponent* Move = Vehicle->GetVehicleMovement();
		Bench.RunUntil([&]() { return Move->GetTelemetry().SimTimeS > 1.0; }, 5.0);
		Move->SetFarPhysics(bFar ? EFarMode::Far : EFarMode::Near);
		Move->ResetVehicleRolling(Vehicle->GetActorTransform(), 30.0);
		const FOsdsVehicleTelemetry Roll = Move->GetTelemetry();
		Bench.RunUntil([&]() { return Move->GetTelemetry().SimTimeS > Roll.SimTimeS + 0.5; }, 5.0);
		// Which rate it was at when it met the wall: without this a car that was never far passes too.
		const FOsdsVehicleTelemetry Before = Move->GetTelemetry();
		const int64 RunsBefore = Before.ModelRuns - Roll.ModelRuns, StepsBefore = Before.PhysicsSteps - Roll.PhysicsSteps;
		TestTrue(FString::Printf(TEXT("%s before the touch: %lld model runs in %lld steps"), bFar ? TEXT("far") : TEXT("full rate"), RunsBefore, StepsBefore),
			StepsBefore > 100 && (bFar ? 2 * RunsBefore < StepsBefore : RunsBefore == StepsBefore));
		*Kick = true;
		double TouchedAt = -1.0;
		int64 RunsAtTouch = 0, StepsAtTouch = 0;
		int64 RunsAfter = 0, StepsAfter = 0;
		Bench.RunUntil([&]()
		{
			const FOsdsVehicleTelemetry T = Move->GetTelemetry();
			PeakTiltDeg[Case] = FMath::Max(PeakTiltDeg[Case], FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(Vehicle->GetActorUpVector().Z, -1.0, 1.0))));
			const double GapM = 0.2 - Vehicle->GetActorLocation().Y / 100.0;
			if (TouchedAt < 0.0 && GapM < 0.02)
			{
				TouchedAt = T.SimTimeS;
				RunsAtTouch = T.ModelRuns;
				StepsAtTouch = T.PhysicsSteps;
			}
			// The quarter second after the touch.
			if (TouchedAt > 0.0 && T.SimTimeS < TouchedAt + 0.25)
			{
				RunsAfter = T.ModelRuns - RunsAtTouch;
				StepsAfter = T.PhysicsSteps - StepsAtTouch;
			}
			return TouchedAt > 0.0 && T.SimTimeS > TouchedAt + 1.5;
		}, 10.0);
		EndMps[Case] = Move->GetTelemetry().SpeedMps;
		const TCHAR* Name = bFar ? TEXT("far") : TEXT("full rate");
		TestTrue(FString::Printf(TEXT("%s: the car met the wall"), Name), TouchedAt > 0.0);
		AddInfo(FString::Printf(TEXT("FARPHYSICS touch %s: %lld model runs in the %lld steps after it, peak tilt %.1f deg, %.1f m/s at the end"), Name, RunsAfter, StepsAfter, PeakTiltDeg[Case], EndMps[Case]));
		// Two held steps, and the few before the bodies meet (within 2 cm counts as met here).
		TestTrue(FString::Printf(TEXT("%s: the full rate after the touch (%lld runs in %lld steps)"), Name, RunsAfter, StepsAfter), StepsAfter > 0 && RunsAfter >= StepsAfter - 8);
	}
	TestTrue(TEXT("a far car does not tip more on the wall"), PeakTiltDeg[1] < PeakTiltDeg[0] + 5.0);
	TestTrue(FString::Printf(TEXT("a far car leaves the wall at about the same speed (%.1f, %.1f m/s)"), EndMps[1], EndMps[0]), FMath::Abs(EndMps[1] - EndMps[0]) < 3.0);
	return true;
}

/** A far car with one ground ray a tyre (osds.Vehicle.FarRays 1) still finds a kerb that only a shoulder of the tyre meets. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFarPhysicsKerbTest, "OSDS.Vehicle.FarPhysics.Kerb", OsdsFarPhysicsTest::Flags)
bool FOsdsFarPhysicsKerbTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nextgenstock"), Car)) return false;
	SetFarRays(1);
	ON_SCOPE_EXIT { SetFarRays(3); };
	FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0);
	if (!TestTrue(TEXT("bench world"), Bench.IsValid())) return false;
	// 4 cm high, from halfway between the right front tyre's centre and its outer ray outward, 15 m ahead.
	const double EdgeM = 0.5 * Car.FrontTrackM + 0.2 * Car.TireSectionWidthM;
	SpawnFarWall(Bench.GetWorld(), FVector3d(45.0, EdgeM + 0.3, 0.0), FVector3d(30.0, 0.3, 0.04));
	AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.03), [](FOsdsVehicleDriverContext& C) { C.Controls = FOsdsVehicleControls(); });
	if (!TestNotNull(TEXT("car"), Vehicle)) return false;
	UOsdsVehicleMovementComponent* Move = Vehicle->GetVehicleMovement();
	Bench.RunUntil([&]() { return Move->GetTelemetry().SimTimeS > 1.0; }, 5.0);
	Move->SetFarPhysics(EFarMode::Far);
	Move->ResetVehicleRolling(Vehicle->GetActorTransform(), 30.0);
	const FOsdsVehicleTelemetry Roll = Move->GetTelemetry();
	Bench.RunUntil([&]() { return Move->GetTelemetry().SimTimeS > Roll.SimTimeS + 0.25; }, 5.0);
	FOsdsVehicleTelemetry Last = Move->GetTelemetry();
	TestTrue(FString::Printf(TEXT("far before the kerb (%lld model runs in %lld steps)"), Last.ModelRuns - Roll.ModelRuns, Last.PhysicsSteps - Roll.PhysicsSteps),
		2 * (Last.ModelRuns - Roll.ModelRuns) < Last.PhysicsSteps - Roll.PhysicsSteps);
	bool bKerb = false, bFullRate = false;
	Bench.RunUntil([&]()
	{
		const FOsdsVehicleTelemetry T = Move->GetTelemetry();
		// A game frame that began on the kerb: its model ran on every step.
		if (bKerb && T.PhysicsSteps > Last.PhysicsSteps && T.ModelRuns - Last.ModelRuns == T.PhysicsSteps - Last.PhysicsSteps) bFullRate = true;
		for (const FOsdsWheelTelemetry& W : T.Wheels) bKerb |= W.bKerb;
		Last = T;
		return bFullRate || T.SimTimeS > Roll.SimTimeS + 1.5;
	}, 5.0);
	TestTrue(TEXT("the kerb under one shoulder was found"), bKerb);
	TestTrue(TEXT("and the car is at the full rate on it"), bFullRate);
	return true;
}

/** The whole physics step's clock: it runs, and the cars' own models are a part of it. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsFarPhysicsClockTest, "OSDS.Vehicle.FarPhysics.Clock", OsdsFarPhysicsTest::Flags)
bool FOsdsFarPhysicsClockTest::RunTest(const FString& Parameters)
{
	FOsdsCarDefinition Car;
	if (!OsdsLoadBenchCar(*this, TEXT("nb2001"), Car)) return false;
	FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0);
	if (!TestTrue(TEXT("bench world"), Bench.IsValid())) return false;
	AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, 0.03), [](FOsdsVehicleDriverContext& C) { C.Controls = FOsdsVehicleControls(); });
	const TSharedPtr<FOsdsPhysicsClock> Clock = FOsdsPhysicsClock::Start(*Bench.GetWorld());
	if (!TestTrue(TEXT("car and clock"), Vehicle && Clock.IsValid())) return false;
	const UOsdsVehicleMovementComponent* Move = Vehicle->GetVehicleMovement();
	Bench.RunUntil([&]() { return Move->GetTelemetry().SimTimeS > 0.2; }, 5.0);
	const double ModelFromS = Move->GetTelemetry().StepSecondsTotal, FromS = Clock->TotalS();
	Bench.RunUntil([&]() { return Move->GetTelemetry().SimTimeS > 1.2; }, 5.0);
	const double ModelS = Move->GetTelemetry().StepSecondsTotal - ModelFromS, WholeS = Clock->TotalS() - FromS;
	AddInfo(FString::Printf(TEXT("FARPHYSICS clock: one car, one second: all of the physics %.4f s, its model %.4f s"), WholeS, ModelS));
	TestTrue(TEXT("the model took time"), ModelS > 0.0);
	TestTrue(FString::Printf(TEXT("the whole step holds the model and the solver (%.4f s, %.4f s)"), WholeS, ModelS), WholeS > ModelS);
	return true;
}

#endif

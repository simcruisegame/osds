// Copyright OSDS contributors. All Rights Reserved.

#include "Flight/OsdsSportJetPawn.h"

#include "Camera/CameraTypes.h"
#include "Components/SphereComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Flight/OsdsSportJet.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsGameMode.h"
#include "HAL/FileManager.h"
#include "InputCoreTypes.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "World/OsdsWorldStreamer.h"

AOsdsSportJetPawn::AOsdsSportJetPawn()
{
	PrimaryActorTick.bCanEverTick = true;
	Body = CreateDefaultSubobject<USphereComponent>(TEXT("AirframeCollision"));
	Body->InitSphereRadius(85.f);
	Body->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Body->SetCollisionObjectType(ECC_Pawn);
	Body->SetCollisionResponseToAllChannels(ECR_Ignore);
	Body->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Block);
	SetRootComponent(Body);
}

void AOsdsSportJetPawn::BeginPlay()
{
	Super::BeginPlay();
	BuildAirframe();
}

void AOsdsSportJetPawn::StartOnRunway(AOsdsWorldStreamer& InStreamer)
{
	Streamer = &InStreamer;
	Jet.Attitude = GetActorQuat();
	RunwayHeightCm = GetActorLocation().Z;
	bTakeoffTest = FParse::Value(FCommandLine::Get(), TEXT("OsdsJetTakeoffTest="), TakeoffShotPath);
}

void AOsdsSportJetPawn::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	APlayerController* Player = Cast<APlayerController>(GetController());
	if (!Player || !Streamer.IsValid())
	{
		return;
	}
	if (Player->WasInputKeyJustPressed(EKeys::R) || Player->WasInputKeyJustPressed(EKeys::Gamepad_FaceButton_Top))
	{
		if (AOsdsGameMode* Mode = GetWorld()->GetAuthGameMode<AOsdsGameMode>())
		{
			Mode->StartSportJet();
		}
		return;
	}
	if (bCrashed)
	{
		if (bTakeoffTest) CheckTakeoff();
		return;
	}
	const auto Keys = [Player](FKey Positive, FKey Negative)
	{
		return double(Player->IsInputKeyDown(Positive)) - double(Player->IsInputKeyDown(Negative));
	};
	const auto Axis = [Player](FKey Key)
	{
		const double Value = Player->GetInputAnalogKeyState(Key);
		return FMath::Abs(Value) >= 0.13 ? Value : 0.0;
	};
	const double ThrottleInput = Keys(EKeys::W, EKeys::S) + Axis(EKeys::Gamepad_RightTriggerAxis) - Axis(EKeys::Gamepad_LeftTriggerAxis);
	Throttle = FMath::Clamp(Throttle + FMath::Clamp(ThrottleInput, -1.0, 1.0) * DeltaSeconds * 0.65, 0.0, 1.0);
	FOsdsJetControls Controls;
	Controls.Throttle = Throttle;
	Controls.Pitch = FMath::Clamp(Keys(EKeys::Down, EKeys::Up) - Axis(EKeys::Gamepad_LeftY), -1.0, 1.0);
	Controls.Roll = FMath::Clamp(Keys(EKeys::Right, EKeys::Left) + Axis(EKeys::Gamepad_LeftX), -1.0, 1.0);
	Controls.Yaw = FMath::Clamp(Keys(EKeys::E, EKeys::Q) + Keys(EKeys::Gamepad_RightShoulder, EKeys::Gamepad_LeftShoulder), -1.0, 1.0);
	Controls.bBrake = Player->IsInputKeyDown(EKeys::SpaceBar) || Player->IsInputKeyDown(EKeys::Gamepad_FaceButton_Bottom);
	if (bTakeoffTest)
	{
		const int32 PriorSecond = FMath::FloorToInt(TakeoffTestTime);
		TakeoffTestTime += DeltaSeconds;
		Controls = {};
		Controls.Throttle = Throttle = 1.0;
		Controls.Pitch = bOnGround ? 0.7 : FMath::Clamp((9.0 - Jet.Attitude.Rotator().Pitch) * 0.13, -1.0, 1.0);
		const int32 Second = FMath::FloorToInt(TakeoffTestTime);
		if (Second != PriorSecond && Second % 3 == 0)
		{
			UE_LOG(LogTemp, Display, TEXT("SPORT JET takeoff t=%d IAS=%.1f kt pitch=%.1f vz=%.1f m/s lift=%.0f N ground=%d"),
				Second, AirspeedKnots(), Jet.Attitude.Rotator().Pitch, Jet.VelocityMps.Z, Flight.LiftN, bOnGround ? 1 : 0);
		}
	}

	constexpr double PhysicsDt = 1.0 / 120.0;
	Accumulator += FMath::Min(static_cast<double>(DeltaSeconds), 0.10);
	while (Accumulator >= PhysicsDt && !bCrashed)
	{
		StepFlight(Controls, PhysicsDt);
		Accumulator -= PhysicsDt;
	}
	if (bTakeoffTest) CheckTakeoff();
}

void AOsdsSportJetPawn::CheckTakeoff()
{
	if (bCrashed || TakeoffTestTime > 45.0)
	{
		UE_LOG(LogTemp, Error, TEXT("SPORT JET TAKEOFF FAILED at %.1f kt and %.1f m above runway; crashed=%d"),
			AirspeedKnots(), (GetActorLocation().Z - RunwayHeightCm) * 0.01, bCrashed ? 1 : 0);
		FPlatformMisc::RequestExitWithStatus(false, 1);
		return;
	}
	if (TakeoffShotFrame)
	{
		if (GFrameCounter >= TakeoffShotFrame + 5 && IFileManager::Get().FileSize(*TakeoffShotPath) > 0)
		{
			UE_LOG(LogTemp, Display, TEXT("SPORT JET TAKEOFF PASSED at %.1f kt and %.1f m above runway"),
				AirspeedKnots(), (GetActorLocation().Z - RunwayHeightCm) * 0.01);
			FPlatformMisc::RequestExitWithStatus(false, 0);
		}
	}
	else if (!bOnGround && GetActorLocation().Z > RunwayHeightCm + 3500.0 && Flight.AirspeedMps > 78.0)
	{
		FScreenshotRequest::RequestScreenshot(TakeoffShotPath, true, false);
		TakeoffShotFrame = GFrameCounter;
	}
}

void AOsdsSportJetPawn::StepFlight(const FOsdsJetControls& Controls, double Dt)
{
	const FVector Position = GetActorLocation();
	const double Density = 1.225 * FMath::Exp(-FMath::Max(Position.Z * 0.01, 0.0) / 8500.0);
	Flight = Jet.Step(Controls, bOnGround, Density, FVector::ZeroVector, Dt);
	FVector Next = Position + Jet.VelocityMps * (Dt * 100.0);
	double GroundZ = 0.0;
	const bool bHasGround = Streamer->SurfaceHeightAt(Next, GroundZ);
	const double GearZ = GroundZ + GroundClearanceCm;
	const bool bTakingOff = bOnGround && Jet.VelocityMps.Z > 0.0;
	if (bHasGround && bTakingOff)
	{
		// A substep's first climb can be smaller than the contact tolerance.
		Next.Z = FMath::Max(Next.Z, GearZ + 0.25);
		bOnGround = false;
	}
	else if (bHasGround && (Next.Z <= GearZ + 0.1 || (bOnGround && Next.Z <= GearZ + 55.0)))
	{
		const FRotator Angles = Jet.Attitude.Rotator();
		bCrashed = !bOnGround && (Jet.VelocityMps.Z < -7.0 || FMath::Abs(Angles.Roll) > 20.0 || Angles.Pitch < -8.0);
		Next.Z = GearZ;
		Jet.VelocityMps.Z = 0.0;
		if (!bOnGround)
		{
			Jet.Attitude = FRotator(FMath::Clamp(Angles.Pitch, 0.0, 8.0), Angles.Yaw, 0.0).Quaternion();
		}
		bOnGround = true;
	}
	else
	{
		bOnGround = false;
	}
	FHitResult Hit;
	SetActorLocationAndRotation(Next, Jet.Attitude, !bOnGround, &Hit);
	bCrashed |= Hit.bBlockingHit;
	if (bCrashed) Jet.VelocityMps = FVector::ZeroVector;
}

void AOsdsSportJetPawn::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	const FVector Forward = GetActorForwardVector();
	const FVector CameraUp = (FVector::UpVector + GetActorUpVector()).GetSafeNormal();
	OutResult.Location = GetActorLocation() - Forward * 1750.0 + CameraUp * 500.0;
	const FVector Aim = GetActorLocation() + Forward * 650.0 + CameraUp * 130.0;
	OutResult.Rotation = (Aim - OutResult.Location).Rotation();
	OutResult.FOV = FMath::GetMappedRangeValueClamped(FVector2D(0.0, 155.0), FVector2D(70.0, 78.0), Flight.AirspeedMps);
}

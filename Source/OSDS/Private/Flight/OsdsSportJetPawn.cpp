// Copyright OSDS contributors. All Rights Reserved.

#include "Flight/OsdsSportJetPawn.h"
#include "World/OsdsHitch.h"
#include "Components/PointLightComponent.h"

#include "Audio/OsdsAudioMix.h"
#include "Audio/OsdsJetEngineSynth.h"
#include "Camera/CameraTypes.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Components/SphereComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Flight/OsdsJetTrails.h"
#include "Flight/OsdsSportJet.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsGameMode.h"
#include "HAL/FileManager.h"
#include "InputCoreTypes.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"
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
	EngineSound = NewObject<UOsdsJetEngineSoundComponent>(this, TEXT("JetEngineSound"));
	EngineSound->SetupAttachment(GetRootComponent());
	EngineSound->RegisterComponent();
	Trails = NewObject<UOsdsJetTrails>(this, TEXT("JetTrails"));
	Trails->RegisterComponent();
}

void AOsdsSportJetPawn::EndPlay(const EEndPlayReason::Type Reason)
{
	if (AOsdsWorldStreamer* Stream = Streamer.Get()) Stream->OnRebased.Remove(RebaseHandle);
	Super::EndPlay(Reason);
}

void AOsdsSportJetPawn::StartOnRunway(AOsdsWorldStreamer& InStreamer)
{
	Streamer = &InStreamer;
	RebaseHandle = InStreamer.OnRebased.AddWeakLambda(this, [this](const FVector& OffsetCm)
	{
		RunwayHeightCm += OffsetCm.Z;
		if (Trails) Trails->ShiftWorld(OffsetCm);
	});
	Jet.Attitude = GetActorQuat();
	RunwayHeightCm = GetActorLocation().Z;
	bTakeoffTest = FParse::Value(FCommandLine::Get(), TEXT("OsdsJetTakeoffTest="), TakeoffShotPath);
	bDemo = FParse::Value(FCommandLine::Get(), TEXT("OsdsJetDemo="), DemoFolder);
	double AirStartFt = 0.0;
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsJetAirStart="), AirStartFt) && AirStartFt > 0.0)
	{
		// In the air over the runway, level, at about 235 kt indicated (more true speed when high), gear up.
		const double HeightM = AirStartFt / OsdsJetNav::FeetPerMetre;
		SetActorLocation(FVector(GetActorLocation().X, GetActorLocation().Y, HeightM * 100.0));
		const double Rho = OsdsJetNav::StandardAtmosphere(HeightM).DensityKgM3;
		Jet.VelocityMps = GetActorForwardVector() * (121.0 * FMath::Sqrt(1.225 / FMath::Max(Rho, 0.1)));
		Throttle = 0.9;
		bOnGround = false;
		bGearDown = false;
		Gear = 0.0;
		if (bDemo && AirStartFt > 10000.0) DemoHoldFt = AirStartFt;
	}
	int32 DemoPlace = -1;
	if (FParse::Value(FCommandLine::Get(), TEXT("OsdsJetDemoPlace="), DemoPlace) && DemoPlace >= 0 && DemoPlace < FOsdsJetRoute::Places().Num())
	{
		PlaceIndex = DemoPlace;
		Route = FOsdsJetRoute::ToPlace(DemoPlace);
	}
}

void AOsdsSportJetPawn::Tick(float DeltaSeconds)
{
	OSDS_HITCH_SCOPE("tick: jet");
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
	if (Player->WasInputKeyJustPressed(EKeys::M) || Player->WasInputKeyJustPressed(EKeys::Gamepad_DPad_Up))
	{
		MapRange = (MapRange + 1) % 5;
	}
	if (Player->WasInputKeyJustPressed(EKeys::N) || Player->WasInputKeyJustPressed(EKeys::Gamepad_DPad_Right))
	{
		PlaceIndex = PlaceIndex + 1 >= FOsdsJetRoute::Places().Num() ? -1 : PlaceIndex + 1;
		Route = FOsdsJetRoute::ToPlace(PlaceIndex);
		UE_LOG(LogTemp, Display, TEXT("SPORT JET route: %s"), *Route.Name);
	}
	if (Player->WasInputKeyJustPressed(EKeys::H))
	{
		bHelp = !bHelp;
		HelpTimer = 0.0;
	}
	HelpTimer = FMath::Max(HelpTimer - DeltaSeconds, 0.0);
	if ((Player->WasInputKeyJustPressed(EKeys::G) || Player->WasInputKeyJustPressed(EKeys::Gamepad_DPad_Left)) && !bOnGround)
	{
		bGearDown = !bGearDown;
	}
	Gear = FMath::Clamp(Gear + (bGearDown ? 1.0 : -1.0) * DeltaSeconds / 6.0, 0.0, 1.0);
	if (GearMesh) GearMesh->SetVisibility(Gear > 0.02);
	if (Player->WasInputKeyJustPressed(EKeys::T) || Player->WasInputKeyJustPressed(EKeys::Gamepad_DPad_Down))
	{
		bSmoke = !bSmoke;
	}
	if (bCrashed)
	{
		if (bTakeoffTest) CheckTakeoff();
		UpdateSound();
		UpdateEffects(DeltaSeconds);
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
	bBraking = Controls.bBrake && bOnGround;
	Controls.GearDown = Gear;
	if (bDemo) Controls = DemoControls(DeltaSeconds);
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
	UpdateNavigation(DeltaSeconds);
	UpdateSound();
	UpdateEffects(DeltaSeconds);
}

void AOsdsSportJetPawn::UpdateEffects(double DeltaSeconds)
{
	// Strobes: two short white flashes every 1.2 s.
	NavClock += DeltaSeconds;
	if (NavLights.Num() >= 5)
	{
		const double Phase = FMath::Fmod(NavClock, 1.2);
		const bool bFlash = Phase < 0.05 || (Phase > 0.15 && Phase < 0.2);
		for (int32 Index = 3; Index < 5; ++Index) NavLights[Index]->SetIntensity(bFlash ? 40.f : 0.f);
	}
	const APlayerController* Player = Cast<APlayerController>(GetController());
	const APlayerCameraManager* Camera = Player ? Player->PlayerCameraManager.Get() : nullptr;
	const double G = LoadFactor();
	const double AlphaDeg = FMath::RadiansToDegrees(Flight.AlphaRad);
	const double Ias = IndicatedKnots();
	const bool bFlying = !bOnGround && !bCrashed;
	// Contrails: the exhaust's water freezes where the air is colder than about -40 C (Appleman), 27,000 ft and up.
	const double Contrail = bFlying ? FMath::Clamp((-38.0 - OutsideAirTempC()) / 6.0, 0.0, 1.0) * FMath::SmoothStep(0.35, 0.6, Jet.EngineSpool()) : 0.0;
	// Wingtip vortices: low pressure in their cores condenses the moist air in a hard pull.
	const double Tips = bFlying ? FMath::Max(FMath::SmoothStep(2.2, 4.0, G), FMath::SmoothStep(8.0, 13.0, AlphaDeg)) * FMath::SmoothStep(100.0, 140.0, Ias) : 0.0;
	const double Strength[UOsdsJetTrails::Count] = { Contrail, Contrail, Tips, Tips, bSmoke && !bCrashed ? 1.0 : 0.0 };
	if (Trails && Camera) Trails->Step(GetActorTransform(), Strength, Camera->GetCameraLocation(), DeltaSeconds);
	// The vapour over the wings: high g at high speed.
	const double Vapour = bFlying ? FMath::SmoothStep(2.8, 5.0, G) * FMath::SmoothStep(180.0, 280.0, Ias) : 0.0;
	if (WingVapour && FMath::Abs(Vapour - VapourShown) > 0.01)
	{
		VapourShown = Vapour;
		WingVapour->SetVisibility(Vapour > 0.02);
		if (WingVapourMaterial)
		{
			WingVapourMaterial->SetScalarParameterValue(TEXT("Strength"), static_cast<float>(0.8 * Vapour));
			WingVapourMaterial->SetVectorParameterValue(TEXT("GhostColor"), FLinearColor(0.95f, 0.96f, 0.97f, static_cast<float>(0.7 * Vapour)));
		}
	}
}

FOsdsJetControls AOsdsSportJetPawn::DemoControls(double DeltaSeconds)
{
	const double Before = DemoTime;
	DemoTime += DeltaSeconds;
	const FRotator Att = Jet.Attitude.Rotator();
	FOsdsJetControls C;
	if (!bOnGround && RadioAltitudeFt > 400.0) bGearDown = false;
	C.GearDown = Gear;
	const double AglFt = RadioAltitudeFt >= 0.0 ? RadioAltitudeFt : 5000.0;
	if (bOnGround)
	{
		C.Throttle = Throttle = 1.0;
		C.Pitch = 0.7;
	}
	else
	{
		// Fly to the active point at its height, banking up to 35 degrees.
		const FOsdsJetWaypoint* Point = Route.ActivePoint();
		const double Bearing = Point ? OsdsJetNav::BearingDeg(GetActorLocation(), RoutePointCm(Route.Active)) : CompassHeading();
		const double TargetFt = Point ? Point->AltitudeFt : AltitudeFeet();
		double Bank = AglFt < 800.0 ? 0.0 : FMath::Clamp(OsdsJetNav::Wrap180(Bearing - CompassHeading()) * 1.2, -35.0, 35.0);
		double Pitch = AglFt < 800.0 ? 10.0 : FMath::Clamp((TargetFt - AltitudeFeet()) * 0.012, -6.0, 10.0);
		C.Throttle = Throttle = AglFt < 1500.0 ? 1.0 : 0.82;
		double Pull = 0.0;
		// A hard turn for the vapour and the wingtip trails.
		if (DemoTime > 70.0 && DemoTime < 77.0)
		{
			Bank = 72.0;
			Pull = 0.9;
			C.Throttle = Throttle = 1.0;
		}
		if (DemoTime > 50.0) bSmoke = true;
		C.Roll = FMath::Clamp((Bank - Att.Roll) * 0.05, -1.0, 1.0);
		C.Pitch = Pull > 0.0 ? Pull : FMath::Clamp((Pitch - Att.Pitch) * 0.12 + FMath::Abs(FMath::Sin(FMath::DegreesToRadians(Att.Roll))) * 0.25, -1.0, 1.0);
	}
	if (FMath::FloorToInt(Before / 6.0) != FMath::FloorToInt(DemoTime / 6.0))
	{
		const FString Shot = FPaths::Combine(DemoFolder, FString::Printf(TEXT("jet-%03d.png"), FMath::FloorToInt(DemoTime)));
		FScreenshotRequest::RequestScreenshot(Shot, true, false);
		UE_LOG(LogTemp, Display, TEXT("SPORT JET demo t=%.0f IAS=%.0f kt alt=%.0f ft hdg=%.0f G=%.1f next=%s trails=%d shot=%s"), DemoTime, IndicatedKnots(), AltitudeFeet(),
			CompassHeading(), LoadFactor(), Route.ActivePoint() ? *Route.ActivePoint()->Name : TEXT("-"), Trails ? Trails->NumPoints() : 0, *Shot);
		++DemoShots;
	}
	if (DemoTime > 100.0)
	{
		UE_LOG(LogTemp, Display, TEXT("SPORT JET demo done: %d frames"), DemoShots);
		FPlatformMisc::RequestExit(false);
	}
	return C;
}

void AOsdsSportJetPawn::UpdateSound()
{
	if (!EngineSound) return;
	FOsdsJetEngineSynth::FInputs In;
	In.N1 = 0.22 + 0.78 * Jet.EngineSpool();
	In.AirspeedMps = Flight.AirspeedMps;
	In.bRunning = !bCrashed;
	EngineSound->SetState(In);
	EngineSound->SetVolumeMultiplier(0.5f * OsdsAudioMix::Engine());
	if (!EngineSound->IsPlaying()) EngineSound->Start();
}

FVector AOsdsSportJetPawn::RoutePointCm(int32 Index) const
{
	const AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream || !Route.Points.IsValidIndex(Index)) return FVector::ZeroVector;
	const FOsdsJetWaypoint& Point = Route.Points[Index];
	if (Point.bRunway) return RunwayTouchdownCm();
	return Stream->GetFrame().LonLatToWorldCm(Point.Longitude, Point.Latitude, Point.AltitudeFt / OsdsJetNav::FeetPerMetre);
}

FVector AOsdsSportJetPawn::RunwayTouchdownCm() const
{
	const AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream) return FVector::ZeroVector;
	FVector Touchdown = Stream->GetFrame().LonLatToWorldCm(StartLongitude, StartLatitude);
	double GroundZ = 0.0;
	Touchdown.Z = Stream->SurfaceHeightAt(Touchdown, GroundZ) ? GroundZ : RunwayHeightCm - GroundClearanceCm;
	return Touchdown;
}

double AOsdsSportJetPawn::RunwayHeading() const
{
	const AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream) return 180.0;
	const FOsdsWorldFrame& Frame = Stream->GetFrame();
	return OsdsJetNav::BearingDeg(Frame.LonLatToWorldCm(StartLongitude, StartLatitude), Frame.LonLatToWorldCm(RunwayEndLongitude, RunwayEndLatitude));
}

void AOsdsSportJetPawn::UpdateNavigation(double DeltaSeconds)
{
	AOsdsWorldStreamer* Stream = Streamer.Get();
	if (!Stream) return;
	const FVector Here = GetActorLocation();
	double GroundZ = 0.0;
	const bool bGround = Stream->SurfaceHeightAt(Here, GroundZ);
	RadioAltitudeFt = bGround ? FMath::Max(Here.Z - GroundClearanceCm - GroundZ, 0.0) * 0.0328084 : -1.0;
	// Ground proximity: time to impact at the present sink rate, from the ground ahead as well as below.
	bPullUp = false;
	if (!bOnGround && !bCrashed && Jet.VelocityMps.Z < -2.0)
	{
		const FVector Ahead = Here + Jet.VelocityMps * 400.0; // 4 s along the flight path
		double AheadZ = GroundZ;
		const bool bAheadGround = Stream->SurfaceHeightAt(Ahead, AheadZ);
		const double ClearM = (Here.Z - GroundClearanceCm - FMath::Max(bGround ? GroundZ : -1e9, bAheadGround ? AheadZ : -1e9)) * 0.01;
		const double SinkMps = -Jet.VelocityMps.Z;
		const bool bLanding = Route.IsOnFinal() && bGround && OsdsJetNav::Approach(RunwayTouchdownCm(), RunwayHeading(), Here).GlideErrorDeg > -1.0 && SinkMps < 8.0;
		bPullUp = !bLanding && ClearM > -50.0 && ClearM < 1e6 && (ClearM / SinkMps < 8.0 || (ClearM < 60.0 && SinkMps > 6.0));
	}
	if (Route.ActivePoint())
	{
		const int32 Before = Route.Active;
		if (Route.Update(OsdsJetNav::GroundDistanceM(Here, RoutePointCm(Route.Active))))
		{
			UE_LOG(LogTemp, Display, TEXT("SPORT JET route: passed %s, next %s"), *Route.Points[Before].Name, *Route.ActivePoint()->Name);
		}
	}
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
	const OsdsJetNav::FAtmosphere Air = OsdsJetNav::StandardAtmosphere(Position.Z * 0.01);
	const double Density = Air.DensityKgM3;
	Jet.SpeedOfSoundMps = Air.SpeedOfSoundMps;
	AirDensity = Density;
	LastVelocityMps = Jet.VelocityMps;
	Flight = Jet.Step(Controls, bOnGround, Density, FVector::ZeroVector, Dt);
	// Load factor: the felt acceleration (without gravity) along the jet's up axis.
	const FVector Felt = (Jet.VelocityMps - LastVelocityMps) / Dt + FVector(0.0, 0.0, 9.80665);
	const double G = bOnGround ? 1.0 : Felt.Dot(Jet.Attitude.GetUpVector()) / 9.80665;
	SmoothedG += (G - SmoothedG) * (1.0 - FMath::Exp(-Dt / 0.15));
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
		bCrashed = !bOnGround && (Jet.VelocityMps.Z < -7.0 || FMath::Abs(Angles.Roll) > 20.0 || Angles.Pitch < -8.0 || Gear < 0.99);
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

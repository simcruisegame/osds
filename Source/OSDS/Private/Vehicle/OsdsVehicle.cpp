// Copyright OSDS contributors. All Rights Reserved.

#include "Vehicle/OsdsVehicle.h"
#include "Camera/PlayerCameraManager.h"
#include "CollisionQueryParams.h"
#include "EngineUtils.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Vehicle/OsdsSurfaceKind.h"
#include "Vehicle/OsdsSurfaces.h"
#include "Vehicle/OsdsSteeringGeometry.h"

#include "Components/BoxComponent.h"
#include "Vehicle/OsdsCarBodyComponent.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "UObject/Package.h"
#include "Components/SpotLightComponent.h"
#include "Engine/CollisionProfile.h"
#include "Engine/World.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Environment/OsdsHaze.h"
#include "Gameplay/OsdsControls.h"
#include "Gameplay/OsdsHaptics.h"
#include "Gameplay/OsdsTyreEffects.h"
#include "Audio/OsdsEngineSoundComponent.h"
#include "Audio/OsdsNatureComponent.h"
#include "Audio/OsdsAudioMix.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "AudioDevice.h"
#include "Gameplay/OsdsPlayerCameraManager.h"
#include "Gameplay/OsdsPlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Math/RotationMatrix.h"
#include "Presentation/OsdsLowBeamPattern.h"
#include "HAL/IConsoleManager.h"

namespace
{
	TAutoConsoleVariable<float> CVarBeamScale(TEXT("osds.Lamps.BeamScale"), 1.f,
		TEXT("Look development: multiplies the low beams' intensity (1 = the real 15 000 cd)."));
	TAutoConsoleVariable<float> CVarRivalBeams(TEXT("osds.Lamps.RivalBeamsM"), 120.f,
		TEXT("At night the other race cars' low beams light the road up to this many metres from the camera, and cast no shadows (a full field had two shadow-casting lights a car). 0: every car's beams with shadows, as 4.3."));
	TAutoConsoleVariable<int32> CVarSunOnRoad(TEXT("osds.Surface.SunOnRoad"), 1,
		TEXT("1: the sun warms the road over the air (tyre heat, hot binder grip); 0: the road at the air's temperature (vehicle benches)."));
	TAutoConsoleVariable<float> CVarSurfaceLog(TEXT("osds.Surface.Log"), 0.f,
		TEXT("Seconds between log lines of the surface under the player's tyres (SURFACE ...); 0 off."));
	TAutoConsoleVariable<int32> CVarMirrors(TEXT("osds.Mirrors"), 1,
		TEXT("1: the player's car mirrors show the road behind (from the driver's seat: a 768x320 capture every third frame); 0: plain glass."));
	TAutoConsoleVariable<int32> CVarWetRoadSound(TEXT("osds.Audio.WetRoad"), 1,
		TEXT("1: a wet road hisses under the tyres, and they squeal less on it."));
	TAutoConsoleVariable<int32> CVarBurnoutSqueal(TEXT("osds.Audio.BurnoutSqueal"), 1,
		TEXT("1: a wheel that spins while the car stands squeals."));
	TAutoConsoleVariable<int32> CVarEngineSound(TEXT("osds.Audio.Engine"), 1,
		TEXT("1: the driven car's engine voice plays (M toggles sound); 0: silent."));
	TAutoConsoleVariable<int32> CVarEngineSpace(TEXT("osds.Audio.EngineSpace"), 1,
		TEXT("1: the driven car's engine plays in stereo through the car's acoustics (road reflection, cabin echo); 0: dry mono, as 2.x. Read when the car spawns."));
	TAutoConsoleVariable<int32> CVarRoadNoise(TEXT("osds.Audio.Road"), 1,
		TEXT("1: tyre, road and wind noise play for the driven car (M toggles sound); 0: silent."));
	TAutoConsoleVariable<int32> CVarMirrorInterval(TEXT("osds.Mirrors.Interval"), 3,
		TEXT("The mirror capture runs every Nth frame (1: every frame)."));
	TAutoConsoleVariable<int32> CVarBeamPattern(TEXT("osds.Lamps.Pattern"), 1,
		TEXT("1: the low beams carry their photometric pattern and cut-off (light function); 0: plain cones."));
	TAutoConsoleVariable<int32> CVarBeamEvenRoad(TEXT("osds.Lamps.EvenRoad"), 1,
		TEXT("1: the low beams throw little light on the first metres of road, as a real lamp's pattern does; 0: the near road burns out white, as in 4.3."));
}
#include "Vehicle/OsdsPhysicsClock.h"
#include "Vehicle/OsdsUnits.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"
#include "World/OsdsHitch.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsVehiclePawn, Log, All);

AOsdsVehicle::AOsdsVehicle()
{
	// Ticks only to pass the gearbox's refusals to the driver's screen.
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics;
	AutoPossessPlayer = EAutoReceiveInput::Disabled;

	// The box with rounded lower edges and corners (UOsdsCarBodyComponent), so it does not catch walls.
	Body = CreateDefaultSubobject<UOsdsCarBodyComponent>(TEXT("Body"));
	Body->SetCollisionProfileName(UCollisionProfile::Vehicle_ProfileName);
	Body->SetSimulatePhysics(true);
	Body->SetEnableGravity(true);
	Body->BodyInstance.SetInertiaConditioningEnabled(false);
	Body->SetLinearDamping(0.0f);
	Body->SetHiddenInGame(true);
	Body->SetCanEverAffectNavigation(false);
	RootComponent = Body;

	VehicleMovement = CreateDefaultSubobject<UOsdsVehicleMovementComponent>(TEXT("VehicleMovement"));
	ApplyBodyShape();
}

void AOsdsVehicle::SetCarDefinition(const FOsdsCarDefinition& Car)
{
	// Shape first: a shape change can make Chaos recompute mass properties,
	// which the movement component then sets from the car.
	ApplyBodyShape(Car);
	VehicleMovement->SetCarDefinition(Car);
	CarId = Car.Id;
	bHasDefinition = true;
	RealCar = Car;
	bTuned = false;
	if (CarModel)
	{
		CarModel->SetTunedSteeringRatio(0.0);
	}
	Tuning = GetStockTuning();
}

FOsdsTuning AOsdsVehicle::GetStockTuning() const
{
	return FOsdsTuning::FromCar(RealCar, CarModel ? CarModel->GetSteeringRatio() : 0.0);
}

bool AOsdsVehicle::ApplyTuning(const FOsdsTuning& InTuning, bool bSave)
{
	if (!bHasDefinition)
	{
		return false;
	}
	const FOsdsTuning Stock = GetStockTuning();
	Tuning = InTuning;
	Tuning.Clamp(Stock);
	// A new definition resets the drivetrain, so a car on the move keeps its setup until it
	// stops (Tick applies it then); the save happens now.
	if (bSave && FMath::Abs(VehicleMovement->GetTelemetry().SpeedMps) > 1.0)
	{
		bTuningPending = true;
		return Tuning.Save(RealCar.Id);
	}
	bTuningPending = false;
	const FOsdsCarDefinition Tuned = Tuning.Apply(RealCar, Stock);
	// The new definition resets the drivetrain, not where the car stands.
	ApplyBodyShape(Tuned);
	VehicleMovement->SetCarDefinition(Tuned);
	bTuned = true;
	// The cockpit wheel turns at the tuned ratio: the same road-wheel angle takes less rim with a quicker rack.
	if (CarModel)
	{
		CarModel->SetTunedSteeringRatio(Tuning.SteeringRatio);
	}
	const bool bSaved = !bSave || Tuning.Save(RealCar.Id);
	UE_LOG(LogTemp, Display, TEXT("OSDS tuning %s: %.0f lb-ft, %.0f hp, limit %.0f rpm, final drive %.2f, springs %.0f/%.0f lb/in, dampers %.0f/%.0f/%.0f/%.0f %%, bars %.0f/%.0f %%, ride %+.0f/%+.0f mm, brakes %.0f %% front x%.0f %%, roll %.2f deg/g"),
		*RealCar.Id, Tuning.PeakTorqueLbFt, Tuning.PeakPowerHp, Tuning.RevLimitRpm, Tuning.FinalDrive, Tuning.FrontSpringLbIn, Tuning.RearSpringLbIn,
		Tuning.FrontBumpPct, Tuning.FrontReboundPct, Tuning.RearBumpPct, Tuning.RearReboundPct, Tuning.FrontBarPct, Tuning.RearBarPct,
		Tuning.FrontRideHeightMm, Tuning.RearRideHeightMm, Tuning.BrakeBiasFrontPct, Tuning.BrakeForcePct, FOsdsTuning::RollGradientDegPerG(Tuned));
	return bSaved;
}

bool AOsdsVehicle::LoadSavedTuning()
{
	FOsdsTuning Saved = GetStockTuning();
	if (!bHasDefinition || !Saved.Load(RealCar.Id))
	{
		return false;
	}
	ApplyTuning(Saved, false);
	return true;
}

void AOsdsVehicle::ApplyBodyShape()
{
	ApplyBodyShape(VehicleMovement->GetCarDefinition());
}

void AOsdsVehicle::ApplyBodyShape(const FOsdsCarDefinition& Car)
{
	// Godot's collision_box is (width, height, length).
	const FVector3d SizeM = FVector3d(Car.CollisionBoxSizeM.Z, Car.CollisionBoxSizeM.X, Car.CollisionBoxSizeM.Y);
	Body->SetBoxExtent(OsdsUnits::ToUnrealLength(SizeM * 0.5), false);
}

void AOsdsVehicle::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	ApplyBodyShape();
}

namespace
{
	/**
	 * The body box's surface. Painted panels and plastic bumpers glance off each other and off
	 * walls: friction 0.3 against anything (the lower of the two), restitution 0.25 (both
	 * estimates). The engine's default (0.7) let two cars pressed side by side drag each other.
	 * The tyres do not use it: they find the road by their own rays.
	 */
	TAutoConsoleVariable<int32> CVarSaferPanels(TEXT("osds.Vehicle.SaferPanels"), 0,
		TEXT("1: low-bounce panels (friction 0.25, restitution 0.1, both Min) after the Codex review. Off: it let small cars pass through each other in a square hit (OSDS.Vehicle.CarContact.CrashAB)."));

	UPhysicalMaterial* CarBodyMaterial()
	{
		static UPhysicalMaterial* Shipped = nullptr;
		static UPhysicalMaterial* Safer = nullptr;
		const bool bSafer = CVarSaferPanels.GetValueOnGameThread() != 0;
		UPhysicalMaterial*& Material = bSafer ? Safer : Shipped;
		if (!Material)
		{
			UPhysicalMaterial* Made = NewObject<UPhysicalMaterial>(GetTransientPackage(), bSafer ? TEXT("OsdsCarBodySafer") : TEXT("OsdsCarBody"));
			Made->bOverrideFrictionCombineMode = true;
			Made->FrictionCombineMode = EFrictionCombineMode::Min;
			if (bSafer)
			{
				// Panels slide on each other and on a wall (0.15-0.30 panels, 0.15-0.25 wall; estimate, Codex
				// review 2026-12-21); little bounce, as a SAFER barrier and crumpling panels soak up a hard hit
				// (0.05-0.15, estimate). Min, so the default wall material cannot raise either.
				Made->Friction = 0.25f;
				Made->Restitution = 0.1f;
				Made->bOverrideRestitutionCombineMode = true;
				Made->RestitutionCombineMode = EFrictionCombineMode::Min;
			}
			else
			{
				Made->Friction = 0.3f;
				Made->Restitution = 0.25f;
			}
			Made->AddToRoot();
			Material = Made;
		}
		return Material;
	}
}

void AOsdsVehicle::BeginPlay()
{
	Body->SetPhysMaterialOverride(CarBodyMaterial());
	if (!bHasDefinition && !CarId.IsEmpty())
	{
		// Before Super::BeginPlay, so the component configures the body after the shape is set.
		bHasDefinition = VehicleMovement->LoadCarById(CarId);
		ApplyBodyShape();
	}
	Super::BeginPlay();
}

bool AOsdsVehicle::AttachCarModel()
{
	if (!CarModel)
	{
		CarModel = NewObject<UOsdsCarPresentationComponent>(this, TEXT("CarModel"));
		CarModel->SetMobility(EComponentMobility::Movable);
		CarModel->SetupAttachment(Body);
		CarModel->RegisterComponent();
		AddInstanceComponent(CarModel);
	}
	// The model's frame is the Godot car origin: the ground at ride height,
	// CollisionShapeCenterYM below the body's centre.
	const double OriginCm = OsdsUnits::ToUnrealLength(VehicleMovement->GetCarDefinition().CollisionShapeCenterYM);
	CarModel->SetRelativeTransform(FTransform(FVector(0.0, 0.0, -OriginCm)));
	if (!CarModel->InitializeForCar(CarId))
	{
		UE_LOG(LogOsdsVehiclePawn, Warning, TEXT("%s drives without a visible model: %s"), *CarId, *CarModel->GetLastError());
		return false;
	}
	// Every part is visual only (no collision), so nothing welds into the Chaos body.
	CarModel->SetWheelStateProvider(TScriptInterface<IOsdsWheelStateProvider>(this));
	// Pose after this pawn's physics results are in.
	CarModel->AddTickPrerequisiteActor(this);

	// The low beams: real lights from the head-lamp lenses, so the road ahead is lit at night.
	for (USpotLightComponent* Light : HeadLampLights)
	{
		if (Light)
		{
			Light->DestroyComponent();
		}
	}
	HeadLampLights.Reset();
	bHeadLampsShown = false;
	BeamEvenRoad = -1;
	TArray<FVector> Lamps = CarModel->GetHeadLampLocations();
	if (Lamps.IsEmpty())
	{
		// No head-lamp surfaces on the model: the usual place, about 55 cm ahead of
		// the front hubs, just inside their track and 30 cm above them.
		const FVector FL = CarModel->GetStaticHubLocation(0), FR = CarModel->GetStaticHubLocation(1);
		Lamps.Add(FL + FVector(55.0, 12.0, 30.0));
		Lamps.Add(FR + FVector(55.0, -12.0, 30.0));
		UE_LOG(LogOsdsVehiclePawn, Display, TEXT("%s: no head-lamp lenses on the model; beams placed from the hubs"), *CarId);
	}
	for (int32 I = 0; I < Lamps.Num(); ++I)
	{
		USpotLightComponent* Light = NewObject<USpotLightComponent>(this, *FString::Printf(TEXT("LowBeam%d"), I));
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetupAttachment(CarModel);
		// Just ahead of the lens: from inside the housing the body would shadow its own beam.
		Light->SetRelativeLocation(Lamps[I] + FVector(18.0, 0.0, 0.0));
		Light->SetRelativeRotation(FRotator(-LowBeamAimDownDeg, 0.0, 0.0));
		Light->SetIntensityUnits(ELightUnits::Candelas);
		Light->SetIntensity(static_cast<float>(LowBeamPeakCandela));
		Light->SetInnerConeAngle(static_cast<float>(LowBeamCoreHalfAngleDeg));
		Light->SetOuterConeAngle(static_cast<float>(LowBeamEdgeHalfAngleDeg));
		// Unreal fades a light to zero at its radius: at 122 m (where the peak gives 1 lux) the
		// fade dimmed the whole beam; at 250 m the road ahead keeps its inverse-square light.
		Light->SetAttenuationRadius(static_cast<float>(OsdsUnits::ToUnrealLength(LowBeamRangeM)));
		Light->SetSourceRadius(6.f);
		Light->SetUseTemperature(true);
		Light->SetTemperature(3200.f);
		Light->SetCastShadows(true);
		// The beam pattern with its cut-off, so the lamps light the road and not the mirrors
		// of oncoming drivers. Driving on the right, the curb is the lamp's right.
		if (UMaterialInterface* Pattern = OsdsLowBeamPattern::Get())
		{
			UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Pattern, Light);
			MID->SetScalarParameterValue(TEXT("TanOuter"), static_cast<float>(FMath::Tan(FMath::DegreesToRadians(LowBeamEdgeHalfAngleDeg))));
			MID->SetScalarParameterValue(TEXT("AimDown"), static_cast<float>(LowBeamAimDownDeg));
			Light->SetLightFunctionMaterial(MID);
			Light->SetLightFunctionScale(FVector(1.0, 1.0, 1.0));
		}
		Light->SetVisibility(false);
		Light->RegisterComponent();
		AddInstanceComponent(Light);
		HeadLampLights.Add(Light);
	}
	return true;
}

void AOsdsVehicle::UpdateHeadLamps()
{
	const bool bLit = AreLampsWanted();
	bool bBeams = bLit;
	const double RivalM = FMath::Max(static_cast<double>(CVarRivalBeams.GetValueOnGameThread()), 0.0);
	const bool bRival = !IsPlayerControlled() && RivalM > 0.0;
	if (bLit && bRival)
	{
		// Beyond that the lit lenses are what you see.
		const APlayerController* Player = GetWorld()->GetFirstPlayerController();
		const APlayerCameraManager* View = Player ? Player->PlayerCameraManager.Get() : nullptr;
		if (View) bBeams = RivalBeamsReach(FVector::Dist(View->GetCameraLocation(), GetActorLocation()) / 100.0, RivalM, bHeadLampsShown);
	}
	for (USpotLightComponent* Light : HeadLampLights)
	{
		if (Light && static_cast<bool>(Light->CastShadows) == bRival) Light->SetCastShadows(!bRival);
	}
	if (bBeams != bHeadLampsShown)
	{
		bHeadLampsShown = bBeams;
		for (USpotLightComponent* Light : HeadLampLights)
		{
			if (Light)
			{
				Light->SetVisibility(bBeams);
			}
		}
	}
	// Look development switches (no cost unless they change).
	{
		const float Scale = FMath::Max(CVarBeamScale.GetValueOnGameThread(), 0.f);
		const bool bPattern = CVarBeamPattern.GetValueOnGameThread() != 0;
		const int32 EvenRoad = CVarBeamEvenRoad.GetValueOnGameThread() != 0 ? 1 : 0;
		for (USpotLightComponent* Light : HeadLampLights)
		{
			if (!Light) continue;
			const float Want = static_cast<float>(LowBeamPeakCandela) * Scale;
			if (!FMath::IsNearlyEqual(Light->Intensity, Want)) Light->SetIntensity(Want);
			Light->SetVolumetricScatteringIntensity(FOsdsHaze::LampScatter());
			if (!bPattern && Light->LightFunctionMaterial) { BeamPatterns.Add(Light, Light->LightFunctionMaterial); Light->SetLightFunctionMaterial(nullptr); }
			if (bPattern && !Light->LightFunctionMaterial)
			{
				if (TObjectPtr<UMaterialInterface>* Saved = BeamPatterns.Find(Light)) Light->SetLightFunctionMaterial(*Saved);
			}
			if (BeamEvenRoad != EvenRoad)
			{
				if (UMaterialInstanceDynamic* Beam = Cast<UMaterialInstanceDynamic>(Light->LightFunctionMaterial)) Beam->SetScalarParameterValue(TEXT("EvenRoad"), static_cast<float>(EvenRoad));
			}
		}
		if (bPattern) BeamEvenRoad = EvenRoad;
	}
	// The player's eye adapts to the road his own lamps light.
	if (IsPlayerControlled())
	{
		if (UOsdsEnvironmentSubsystem* Subsystem = UOsdsEnvironmentSubsystem::Get(GetWorld()))
		{
			if (AOsdsEnvironment* Environment = Subsystem->GetEnvironment())
			{
				const double Lux = FMath::Max(bLit && !HeadLampLights.IsEmpty() ? NightAdaptationLux : 0.0, TrackLightLux);
				Environment->SetArtificialIlluminanceLux(Lux);
			}
		}
	}
}

FOsdsVehicleTelemetry AOsdsVehicle::GetVehicleTelemetry() const
{
	return VehicleMovement->GetTelemetry();
}

void AOsdsVehicle::SetThrottle(float Value) { VehicleMovement->SetThrottle(Value); }
void AOsdsVehicle::SetBrake(float Value) { VehicleMovement->SetBrake(Value); }
void AOsdsVehicle::SetSteer(float Value, bool bFromThumbstick) { VehicleMovement->SetSteer(Value, bFromThumbstick); }
void AOsdsVehicle::SetHandbrake(bool bEngaged) { VehicleMovement->SetHandbrake(bEngaged); }
void AOsdsVehicle::SetClutch(float Value) { VehicleMovement->SetClutch(Value); }
void AOsdsVehicle::ShiftUp() { VehicleMovement->ShiftUp(); }
void AOsdsVehicle::ShiftDown() { VehicleMovement->ShiftDown(); }
void AOsdsVehicle::ToggleManual() { VehicleMovement->ToggleManual(); }

FTransform AOsdsVehicle::BodyTransformForGroundPose(const FVector& GroundLocation, float YawDeg, const FVector& GroundNormal) const
{
	const FRotator Heading(0.0, YawDeg, 0.0);
	FQuat Rotation = Heading.Quaternion();
	if (GroundNormal.Z > UE_DOUBLE_SMALL_NUMBER && !GroundNormal.Equals(FVector::UpVector))
	{
		// Keep the bearing in XY and lift the forward axis into the road plane.
		FVector Forward = Heading.Vector();
		Forward.Z = -FVector::DotProduct(Forward, GroundNormal) / GroundNormal.Z;
		Rotation = FRotationMatrix::MakeFromXZ(Forward, GroundNormal).ToQuat();
	}
	const double BoxCentreCm = OsdsUnits::ToUnrealLength(VehicleMovement->GetCarDefinition().CollisionShapeCenterYM);
	return FTransform(Rotation, GroundLocation + Rotation.RotateVector(FVector(0.0, 0.0, BoxCentreCm)));
}

void AOsdsVehicle::ResetAt(const FVector& GroundLocation, float YawDeg)
{
	VehicleMovement->ResetVehicle(BodyTransformForGroundPose(GroundLocation, YawDeg));
}

// --- Driving shell ---------------------------------------------------------

FOsdsVehicleSetup AOsdsVehicle::GetVehicleSetup() const
{
	const FOsdsCarDefinition& Car = VehicleMovement->GetCarDefinition();
	FOsdsVehicleSetup Setup;
	Setup.CarId = Car.Id;
	Setup.DisplayName = Car.Name;
	Setup.WheelbaseM = Car.WheelbaseM;
	Setup.CenterOfMassToFrontAxleM = Car.WheelbaseM * (1.0 - Car.FrontWeightFraction);
	Setup.ParkingRackAngleRad = FMath::DegreesToRadians(Car.ParkingRackAngleDeg);
	Setup.SteeringAssistLateralG = Car.SteeringAssistLateralG;
	Setup.SteeringSlipLimitSurplusRad = FMath::DegreesToRadians(Car.SteeringSlipLimitSurplusDeg);
	// With its fuel: a published race weight is dry, and the range of a full key divides the air's load by it.
	Setup.MassKg = Car.StartMassKg();
	for (const double Area : Car.DownforceAreaM2ByAxle) Setup.DownforceAreaM2 += FMath::Max(Area, 0.0);
	Setup.SteeringRatio = CarModel ? CarModel->GetSteeringRatio() : 0.0;
	// A tuned steering ratio: the wheel and the on-screen wheel use it, and a stick moves the
	// rack quicker or slower by the same factor.
	if (bTuned && Tuning.SteeringRatio > 0.0 && Setup.SteeringRatio > 0.0)
	{
		Setup.SteeringQuickness = Setup.SteeringRatio / Tuning.SteeringRatio;
		Setup.SteeringRatio = Tuning.SteeringRatio;
	}
	// The rim's lock-to-lock turns scale with the ratio, as a quicker rack's would.
	Setup.SteeringLockTurns = Car.SteeringLockTurns / FMath::Max(Setup.SteeringQuickness, 0.1);
	// The car file's eye is relative to the Godot origin; this pawn's origin is the body centre above it.
	Setup.DriverEyeLocalCm = OsdsGodotToLocalCm(Car.DriverEyeM) - FVector(0.0, 0.0, OsdsUnits::ToUnrealLength(Car.CollisionShapeCenterYM));
	Setup.IdleRpm = Car.IdleSpeedRpm;
	Setup.UpshiftRpm = Car.AutomaticUpshiftSpeedRpm;
	Setup.RedlineRpm = Car.FuelCutSpeedRpm;
	Setup.ForwardGearCount = Car.ForwardGearRatios.Num();
	Setup.SkidpadG = Car.TargetSkidpadG;
	const double SeventyMph = 70.0 * 0.44704;
	const double StopM = Car.TargetSeventyToZeroFeet * 0.3048;
	Setup.BrakingG = StopM > 1.0 ? SeventyMph * SeventyMph / (2.0 * StopM) / 9.80665 : 0.9;
	return Setup;
}

void AOsdsVehicle::ToDriveTelemetry(const FOsdsCarDefinition& Car, const FOsdsVehicleTelemetry& In, FOsdsDriveTelemetry& Out)
{
	Out.BodyVelocityMps = In.BodyVelocityLocalMps;
	Out.BodyAngularVelocityRadPerS = In.BodyAngularVelocityLocalRadPerSecond;
	Out.EngineSpeedRpm = In.EngineRpm;
	Out.ManifoldGaugePsi = In.ManifoldGaugePsi;
	Out.MaxBoostPsi = Car.TurboBoostPsi;
	Out.SimTimeS = In.SimTimeS;
	Out.Gear = In.Gear;
	Out.bManualTransmission = In.bManual;
	Out.bEngineStalled = In.bStalled;
	Out.bElectric = Car.EngineKind == TEXT("electric");
	Out.bServiceBrakeOn = In.bServiceBrake;
	Out.bStabilityControlActive = In.bStabilityControlActive;
	Out.RackAngleRad = FMath::DegreesToRadians(In.SteeringAngleDeg);
	Out.EngineLoad = FMath::Clamp(In.SoundCombustion, 0.0, 1.0);
	Out.RoadRoughness = 0.0;
	Out.RackAligningTorqueNm = In.RackAligningTorqueNm;
	const double PlateauRad = OsdsHaptics::PlateauSlipAngleRad(Car);
	for (int32 I = 0; I < 4; ++I)
	{
		FOsdsDriveWheelTelemetry& W = Out.Wheels[I];
		W = FOsdsDriveWheelTelemetry();
		if (!In.Wheels.IsValidIndex(I))
		{
			continue;
		}
		const FOsdsWheelTelemetry& V = In.Wheels[I];
		W.bContact = V.bContact;
		W.bDriven = Car.IsDrivenWheel(I);
		W.bAbsActive = V.AbsRelease < 0.95;
		W.NormalLoadN = V.LoadN;
		W.SlipRatio = V.SlipRatio;
		W.PeakSlipRatio = V.PeakSlipRatio;
		W.SlipAngleRad = FMath::DegreesToRadians(V.SlipAngleDeg);
		W.PeakSlipAngleRad = PlateauRad;
		// Compression from full droop (the longest the strut can be).
		W.SuspensionTravelM = FMath::Max(0.0, Car.MaximumSuspensionTravelM - V.SuspensionLengthCm / 100.0);
		W.SurfaceGrip = V.SurfaceGrip;
		W.SurfaceKind = V.SurfaceKind;
		W.SurfaceType = V.SurfaceType;
		W.bKerb = V.bKerb;
	}
}

void AOsdsVehicle::GetVehicleTelemetry(FOsdsDriveTelemetry& OutTelemetry) const
{
	FOsdsVehicleTelemetry Telemetry;
	VehicleMovement->CopyTelemetry(Telemetry);
	ToDriveTelemetry(VehicleMovement->GetCarDefinition(), Telemetry, OutTelemetry);
}

void AOsdsVehicle::ApplyDriverCommand(const FOsdsDriverCommand& Command)
{
	FOsdsVehicleControls Controls;
	Controls.Throttle = FMath::Clamp(Command.Throttle, 0.f, 1.f);
	Controls.Brake = FMath::Clamp(Command.Brake, 0.f, 1.f);
	Controls.Clutch = FMath::Clamp(Command.Clutch, 0.f, 1.f);
	Controls.bHandbrake = Command.ParkingBrake > 0.5f;
	Controls.bFullBrake = Command.bFullServiceBrake;
	// The shell's shaper owns steering rates, the speed cap and the countersteer allowance.
	Controls.bDirectRack = true;
	Controls.RackAngleRad = Command.RackAngleRad;
	VehicleMovement->SetDriverControls(Controls);
}

FString AOsdsVehicle::RequestGearChange(int32 Step)
{
	FOsdsVehicleTelemetry Telemetry;
	VehicleMovement->CopyTelemetry(Telemetry);
	if (!Telemetry.bManual && !bManualRequested)
	{
		return OsdsControls::Fill(TEXT("Automatic shifting · {key:ToggleTransmission} ({pad:ToggleTransmission}) for manual"));
	}
	// The gearbox answers on the physics thread; a refusal reaches the screen from Tick.
	LastShownGearMessage.Reset();
	if (Step > 0)
	{
		VehicleMovement->ShiftUp();
	}
	else if (Step < 0)
	{
		VehicleMovement->ShiftDown();
	}
	return FString();
}

FString AOsdsVehicle::RequestGear(int32 Gear)
{
	FOsdsVehicleTelemetry Telemetry;
	VehicleMovement->CopyTelemetry(Telemetry);
	if (!Telemetry.bManual && !bManualRequested)
	{
		return OsdsControls::Fill(TEXT("Automatic shifting · {key:ToggleTransmission} ({pad:ToggleTransmission}) for manual"));
	}
	LastShownGearMessage.Reset();
	VehicleMovement->SelectGear(Gear);
	return FString();
}

void AOsdsVehicle::SetManualTransmission(bool bManual)
{
	bManualRequested = bManual;
	VehicleMovement->SetManualTransmission(bManual);
}

void AOsdsVehicle::RequestEngineStart()
{
	VehicleMovement->RequestEngineStart();
}

void AOsdsVehicle::ResetVehicle(const FTransform& WorldTransform)
{
	UE_LOG(LogTemp, Display, TEXT("PLAYER MOVE reset: %s to X=%.1f Y=%.1f Z=%.1f heading %.1f deg"), *GetName(), WorldTransform.GetLocation().X, WorldTransform.GetLocation().Y, WorldTransform.GetLocation().Z, WorldTransform.Rotator().Yaw);
	ResetAt(WorldTransform.GetLocation(), static_cast<float>(WorldTransform.Rotator().Yaw));
}

void AOsdsVehicle::Tick(float DeltaSeconds)
{
	OSDS_HITCH_SCOPE("tick: car");
	Super::Tick(DeltaSeconds);
	UpdateHeadLamps();
	UpdateFarPhysics(DeltaSeconds);
	// A setup saved on the move goes on when the car has stopped.
	if (bTuningPending && FMath::Abs(VehicleMovement->GetTelemetry().SpeedMps) < 0.5)
	{
		ApplyTuning(Tuning, false);
	}
	// Rain on the road reaches the tyres' grip.
	if (const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(GetWorld()))
	{
		if (const AOsdsEnvironment* Environment = Environments->GetEnvironment())
		{
			VehicleMovement->SetRoadWetness(Environment->GetRoadWetness());
			// The air: ISA pressure at the car's height above sea level, the live temperature
			// (dry air, R = 287.05 J/(kg K)), and the live wind at about 0.7 of its 10 m speed
			// (a suburban log profile at car height). The map's +X is east and +Y south; the
			// wind comes from WindFromDeg (clockwise from north).
			const FOsdsWeatherConditions& Weather = Environment->GetWeather();
			const double HeightM = Environment->ElevationM + GetActorLocation().Z / 100.0;
			const double PressurePa = 101325.0 * FMath::Pow(FMath::Max(1.0 - 2.25577e-5 * HeightM, 0.1), 5.25588);
			const double Density = PressurePa / (287.05 * (Weather.TemperatureC + 273.15));
			const double Toward = FMath::DegreesToRadians(Weather.WindFromDeg + 180.0);
			const FVector Wind(FMath::Sin(Toward), -FMath::Cos(Toward), 0.0);
			AirWindMps = Wind * (0.7 * Weather.WindSpeedMs);
			VehicleMovement->SetAir(Density, AirWindMps, Weather.TemperatureC);
			// The sun on the road warms it over the air (OsdsSurfaces::SunShare: its height and the cloud).
			const double Sun = CVarSunOnRoad.GetValueOnGameThread() != 0
				? OsdsSurfaces::SunShare(Environment->GetSunPosition().ApparentElevationDeg, Weather.CloudCover) : 0.0;
			VehicleMovement->SetSunOnRoad(Sun);
			// A log of what the player's tyres stand on (osds.Surface.Log seconds apart): checks and pre-flight drives.
			const float LogEvery = CVarSurfaceLog.GetValueOnGameThread();
			SurfaceLogS += DeltaSeconds;
			if (LogEvery > 0.f && SurfaceLogS >= LogEvery && IsPlayerControlled())
			{
				SurfaceLogS = 0.0;
				const FOsdsVehicleTelemetry& T = VehicleMovement->GetTelemetry();
				FString Wheels;
				for (const FOsdsWheelTelemetry& W : T.Wheels)
				{
					const EOsdsSurfaceType Type = static_cast<EOsdsSurfaceType>(W.SurfaceType);
					Wheels += FString::Printf(TEXT(" %s:%.2f"), W.SurfaceType ? OsdsSurfaces::Name(Type) : TEXT("air"), W.SurfaceGrip);
				}
				UE_LOG(LogTemp, Display, TEXT("SURFACE speed=%.1f wet=%.2f air=%.1fC road=%.1fC sun=%.2f tyres:%s"), T.SpeedMps, Environment->GetRoadWetness(),
					Weather.TemperatureC, OsdsSurfaces::RoadTemperatureFromSun(Weather.TemperatureC, Sun, OsdsSurfaces::Row(EOsdsSurfaceType::DenseAsphalt).Albedo,
						Environment->GetRoadWetness()), Sun, *Wheels);
			}
		}
	}
	// Live mirrors for the car being driven, from the driver's seat (from outside they are
	// a few pixels; parked and traffic cars never have them).
	const APlayerController* PC = Cast<APlayerController>(GetController());
	const AOsdsPlayerCameraManager* Camera = PC ? Cast<AOsdsPlayerCameraManager>(PC->PlayerCameraManager) : nullptr;
	const bool bInSeat = !Camera || Camera->GetShownView() == EOsdsView::Driver;
	if (IsPlayerControlled())
	{
		if (const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(GetWorld()))
		{
			// The seat and the hood view both have the dark car filling the lower frame: both meter like
			// the driver's eye, or the dark hood opens the exposure 3 stops and the sunlit ground goes
			// white (the Owner's Laguna Seca hood frame, 2026-12-12).
			const bool bCarInFrame = !Camera || Camera->GetShownView() == EOsdsView::Driver || Camera->GetShownView() == EOsdsView::Hood;
			if (AOsdsEnvironment* Environment = Environments->GetEnvironment()) Environment->SetDriverView(bCarInFrame && !IsHidden()); // hidden: a capture of the world alone
		}
	}
	if (CarModel) CarModel->SetPlayerView(IsPlayerControlled(), bInSeat && !IsHidden());
	const bool bWantMirrors = IsPlayerControlled() && bInSeat && CVarMirrors.GetValueOnGameThread() != 0 && CarModel;
	const bool bWantCabinFill = IsPlayerControlled() && bInSeat && !IsHidden() && CarModel;
	if (bWantCabinFill != bCabinFillLive && CarModel)
	{
		bCabinFillLive = bWantCabinFill;
		CarModel->SetCabinFillLive(bCabinFillLive, GetRootComponent(), GetVehicleSetup().DriverEyeLocalCm);
	}
	if (bWantMirrors != bMirrorsLive && CarModel)
	{
		bMirrorsLive = bWantMirrors;
		CarModel->SetMirrorsLive(bMirrorsLive, GetRootComponent(), GetVehicleSetup().DriverEyeLocalCm);
	}
	FOsdsVehicleTelemetry Telemetry;
	VehicleMovement->CopyTelemetry(Telemetry);
	UpdateEngineSound(Telemetry, bInSeat, DeltaSeconds);
	if (Telemetry.LastGearMessage.IsEmpty())
	{
		// A new shift request clears the message, so the same refusal again is shown again.
		LastShownGearMessage.Reset();
	}
	else if (Telemetry.LastGearMessage != LastShownGearMessage)
	{
		LastShownGearMessage = Telemetry.LastGearMessage;
		if (AOsdsPlayerController* Player = Cast<AOsdsPlayerController>(GetController()))
		{
			Player->ShowMessage(Telemetry.LastGearMessage, 2.5f);
			Player->NotifyShiftRefused();
		}
	}
}

// --- Cheaper physics for far-away race cars (OsdsFarPhysics) --------------------

bool AOsdsVehicle::IsNearAnotherCar() const
{
	const FVector3d AtM = GetActorLocation() / 100.0, Mps = GetVelocity() / 100.0;
	const double RadiusM = Body->GetScaledBoxExtent().X / 100.0;
	for (TActorIterator<AOsdsVehicle> It(GetWorld()); It; ++It)
	{
		// A hidden race car is parked where no ground is loaded: nothing meets it.
		if (*It == this || (It->IsHidden() && !It->IsPlayerControlled())) continue;
		if (OsdsFarPhysics::AreCarsNear(AtM, Mps, RadiusM, It->GetActorLocation() / 100.0, It->GetVelocity() / 100.0, It->Body->GetScaledBoxExtent().X / 100.0)) return true;
	}
	return false;
}

bool AOsdsVehicle::IsNearWall() const
{
	return IsWallNearAt(GetVelocity() / 100.0, Body->GetPhysicsAngularVelocityInRadians());
}

bool AOsdsVehicle::IsWallNearAt(const FVector3d& Mps, const FVector3d& RadPerS) const
{
	// Along the road the tyres stand on, not along the body: a car that brakes has its nose down, and a look 20 m ahead
	// along the body meets the road before the wall (the Miata at 1.4 degrees: after 13 m); one that pulls away
	// looks over a guard rail.
	FVector RoadUp = FVector::ZeroVector;
	const FOsdsVehicleTelemetry Now = VehicleMovement->GetTelemetry();
	for (const FOsdsWheelTelemetry& Wheel : Now.Wheels)
	{
		if (Wheel.bContact) RoadUp += Wheel.ContactNormal;
	}
	const FVector Up = RoadUp.GetSafeNormal(UE_SMALL_NUMBER, GetActorUpVector());
	const FVector Right = FVector::VectorPlaneProject(GetActorRightVector(), Up).GetSafeNormal(UE_SMALL_NUMBER, GetActorRightVector());
	const FVector Forward = FVector::VectorPlaneProject(GetActorForwardVector(), Up).GetSafeNormal(UE_SMALL_NUMBER, GetActorForwardVector());
	const FVector Half = Body->GetScaledBoxExtent();
	// Below the body's middle, about half a metre up: a guard rail's beam is 0.4 to 0.8 m over the road.
	const FVector At = GetActorLocation() - Up * (0.4 * Half.Z);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(OsdsFarWalls), false, this);
	auto Meets = [&](const FVector& From, const FVector& To)
	{
		FHitResult Hit;
		if (!GetWorld()->LineTraceSingleByChannel(Hit, From, To, ECC_Vehicle, Params)) return false;
		// The road itself, where it rises ahead or beside: the wheels meet that at any rate.
		return Hit.bStartPenetrating || (Hit.ImpactNormal | Up) < 0.5;
	};
	const double RightMps = Mps | Right;
	// Ahead: along the path the car is on, so the outer wall of a turn it is making is not ahead of it.
	const FVector3d Flat = FVector::VectorPlaneProject(Mps, Up);
	const bool bMoves = Flat.Size() > OsdsFarPhysics::WallWayMps;
	const FVector3d Way = bMoves ? Flat : Forward;
	const FVector3d Turn = bMoves ? OsdsFarPhysics::PathTurn(Flat, Forward, RadPerS) : FVector3d::ZeroVector;
	const double AheadS = OsdsFarPhysics::AheadReachM(Mps.Size()) / Way.Size();
	const int32 Parts = 0.5 * Turn.Cross(Way).Size() * AheadS * AheadS > OsdsFarPhysics::PathBendM ? 2 : 1;
	for (const double Side : { -1.0, 1.0 })
	{
		// Beside the car, square to it, in the plane of the road (so a banking's own slope is not a wall).
		const double ReachCm = Half.Y + 100.0 * OsdsFarPhysics::SideReachM(Side * RightMps);
		if (Meets(At, At + Right * (Side * ReachCm))) return true;
		// Ahead of each front corner.
		const FVector Offset = Forward * (0.9 * Half.X) + Right * (Side * 0.9 * Half.Y);
		FVector From = At + Offset;
		for (int32 Part = 1; Part <= Parts; ++Part)
		{
			const FVector To = At + Offset + OsdsFarPhysics::PathM(Offset / 100.0, Way, Turn, AheadS * Part / Parts) * 100.0;
			if (Meets(From, To)) return true;
			From = To;
		}
	}
	return false;
}

void AOsdsVehicle::UpdateFarPhysics(float DeltaSeconds)
{
	// Only where a person plays: a car without a player, beside the player's. Benches set the rate themselves.
	const UWorld* World = GetWorld();
	if (!World || !World->IsGameWorld() || !World->GetFirstPlayerController()) return;
	OsdsFarPhysics::EMode Mode = OsdsFarPhysics::EMode::Near;
	if (IsPlayerControlled())
	{
		ClearForS = 0.0;
		LogPhysicsShare(DeltaSeconds);
	}
	else if (IsHidden())
	{
		ClearForS = 0.0;
		Mode = OsdsFarPhysics::EMode::Unseen;
	}
	else
	{
		ClearForS = IsNearAnotherCar() || IsNearWall() ? 0.0 : ClearForS + DeltaSeconds;
		if (ClearForS >= OsdsFarPhysics::SettleS) Mode = OsdsFarPhysics::EMode::Far;
	}
	VehicleMovement->SetFarPhysics(Mode);
}

void AOsdsVehicle::LogPhysicsShare(float DeltaSeconds)
{
	constexpr double EveryS = 10.0;
	if (!PhysicsClock.IsValid())
	{
		PhysicsClock = FOsdsPhysicsClock::Start(*GetWorld());
		PhysicsFromS = 0.0;
	}
	ShareForS += DeltaSeconds;
	if (ShareForS < EveryS) return;
	int32 Cars = 0, Far = 0;
	double ModelS = 0.0, Runs = 0.0;
	TMap<TWeakObjectPtr<const AOsdsVehicle>, FVector2d> Now;
	for (TActorIterator<AOsdsVehicle> It(GetWorld()); It; ++It)
	{
		const FOsdsVehicleTelemetry T = It->VehicleMovement->GetTelemetry();
		const FVector2d Total(T.StepSecondsTotal, static_cast<double>(T.ModelRuns));
		if (const FVector2d* From = ShareFrom.Find(*It))
		{
			++Cars;
			Far += T.bFarPhysics ? 1 : 0;
			ModelS += Total.X - From->X;
			Runs += Total.Y - From->Y;
		}
		Now.Add(*It, Total);
	}
	const double PhysicsS = PhysicsClock.IsValid() ? PhysicsClock->TotalS() : 0.0;
	if (Cars > 1)
	{
		UE_LOG(LogOsdsVehiclePawn, Display, TEXT("PHYSICSCARS cars=%d far_now=%d physics=%.3f of real time (all of it, the solver too; the 0.35 mark is for this one), models=%.3f (the cars' own models only, without the solver), %.0f model runs a second a car"),
			Cars, Far, (PhysicsS - PhysicsFromS) / ShareForS, ModelS / ShareForS, Runs / ShareForS / Cars);
	}
	PhysicsFromS = PhysicsS;
	ShareFrom = MoveTemp(Now);
	ShareForS = 0.0;
}

// --- Engine sound -------------------------------------------------------------

void AOsdsVehicle::UpdateEngineSound(const FOsdsVehicleTelemetry& Telemetry, bool bInSeat, float DeltaSeconds)
{
	const AOsdsPlayerController* Player = Cast<AOsdsPlayerController>(GetController());
	if (!Player && GetWorld() && GetWorld()->IsGameWorld())
	{
		UpdateRivalSound(Telemetry, DeltaSeconds);
		return;
	}
	const bool bElectric = VehicleMovement->GetCarDefinition().EngineKind == TEXT("electric");
	// Headless runs have no audio device.
	const bool bSound = Player && Player->IsSoundOn() && GetWorld() && GetWorld()->GetAudioDevice().IsValid();
	UpdateRoadNoise(Telemetry, bInSeat, bSound && CVarRoadNoise.GetValueOnGameThread() != 0, DeltaSeconds);
	UpdateNatureSound(Telemetry, bInSeat, bSound && UOsdsNatureComponent::IsWanted());
	const bool bWant = bSound && CVarEngineSound.GetValueOnGameThread() != 0;
	if (!bWant)
	{
		if (EngineSound && EngineSound->IsPlaying()) EngineSound->Stop();
		return;
	}
	const FOsdsCarPresentationProfile* Profile = CarModel ? CarModel->GetProfile() : nullptr;
	if (!EngineSound)
	{
		EngineSound = NewObject<UOsdsEngineSoundComponent>(this, TEXT("EngineSound"));
		EngineSound->SetupAttachment(GetRootComponent());
		// The car's own voice (layout, tone, turbo, recording; an electric car's motor), else the inline four.
		FOsdsEngineVoiceSpec Spec;
		if (Profile && Profile->EngineSound.IsSet())
		{
			Spec = Profile->EngineSound->Voice;
			EngineCabinDistanceM = Profile->EngineSound->CabinEngineDistanceM;
		}
		// A voice file of the car's own (data/sound/voices) wins (-OsdsOldEngineVoice: the 2.x voice, for A/B listening).
		if (!FParse::Param(FCommandLine::Get(), TEXT("OsdsOldEngineVoice"))) OsdsEngineVoice::LoadCarVoice(CarId, Spec, EngineCabinDistanceM);
		if (bElectric && !Spec.IsElectric())
		{
			Spec = FOsdsEngineVoiceSpec();
			Spec.Layout = TEXT("electric");
			Spec.Motor = FOsdsEngineVoiceSpec::FMotor();
		}
		if (bElectric && Spec.Motor.IsSet() && VehicleMovement->GetCarDefinition().ElectricMotorMaximumSpeedRpm > 0.0)
		{
			Spec.Motor->MaxRpm = VehicleMovement->GetCarDefinition().ElectricMotorMaximumSpeedRpm;
		}
		EngineSound->ConfigureVoice(Spec);
		// The player hears the car in its space: stereo, the road's reflection, the cabin's echo.
		EngineSound->bStereoSpace = CVarEngineSpace.GetValueOnGameThread() != 0 && !FParse::Param(FCommandLine::Get(), TEXT("OsdsOldEngineVoice"));
		EngineSound->RegisterComponent();
	}
	// The Godot mix: the Engine bus at -6 dB and its trim at -6 dB (RoadNoise.gd), times the menu's levels.
	EngineSound->SetVolumeMultiplier(0.25f * OsdsAudioMix::Engine() * EngineSound->GetVoice().LevelTrim());
	FOsdsInlineFourSynth::FInputs In;
	In.Rpm = Telemetry.EngineRpm;
	In.Combustion = Telemetry.SoundCombustion;
	In.ShaftLoad = Telemetry.SoundShaftLoad;
	In.Pedal = Telemetry.SoundThrottle;
	In.bStalled = Telemetry.bStalled;
	In.bCabin = bInSeat;
	if (bElectric)
	{
		// The motor turns with the wheels through its single reduction.
		double Wheel = 0.0;
		for (const FOsdsWheelTelemetry& W : Telemetry.Wheels) Wheel += FMath::Abs(W.AngularSpeedRadPerSecond);
		Wheel /= FMath::Max(Telemetry.Wheels.Num(), 1);
		In.MotorRpm = Wheel * VehicleMovement->GetCarDefinition().FinalDriveRatio * 60.0 / UE_DOUBLE_TWO_PI;
		In.bStalled = false;
	}
	// The limiter's stutter at this car's own fuel cut (NB 7250, Mustang 5000, C8 6600 rpm).
	In.LimiterRpm = VehicleMovement->GetCarDefinition().FuelCutSpeedRpm - 25.0;
	In.PopAmount = VehicleMovement->GetCarDefinition().ExhaustPopAmount;
	// The intake's distance from the ear: a mid engine right behind the seats is louder inside.
	In.CabinInletGain = 0.5 * 2.0 / FMath::Max(EngineCabinDistanceM, 0.5);
	EngineSound->SetEngineState(In);
	if (!EngineSound->IsPlaying())
	{
		EngineSound->Start();
		UE_LOG(LogOsdsVehiclePawn, Display, TEXT("Engine sound playing (%s, %d Hz, %s pickup)"), EngineSound->GetVoice().Describe(), EngineSound->GetVoice().GetSampleRate(), bInSeat ? TEXT("cabin") : TEXT("exterior"));
	}
}

void AOsdsVehicle::UpdateRivalSound(const FOsdsVehicleTelemetry& Telemetry, float DeltaSeconds)
{
	// Race engines carry: heard to about 250 m, full within 6 m; the nearest four cars sound, as each voice is a
	// synthesis of its own (all estimates).
	constexpr double RangeM = 250.0, NearM = 6.0;
	constexpr int32 MaxVoices = 4;
	const AOsdsPlayerController* Player = Cast<AOsdsPlayerController>(GetWorld()->GetFirstPlayerController());
	bool bWant = Player && Player->PlayerCameraManager && Player->IsSoundOn() && GetWorld()->GetAudioDevice().IsValid() && CVarEngineSound.GetValueOnGameThread() != 0
		&& VehicleMovement->GetCarDefinition().EngineKind != TEXT("electric");
	if (bWant)
	{
		const FVector Ear = Player->PlayerCameraManager->GetCameraLocation();
		const double D = FVector::Dist(Ear, GetActorLocation()) / 100.0;
		const double Dt = FMath::Max(static_cast<double>(DeltaSeconds), 1.0 / 240.0);
		// How fast the gap closes, smoothed; a camera cut or a car put back on track is not a speed.
		const double Closing = RivalDistanceM >= 0.0 ? (RivalDistanceM - D) / Dt : 0.0;
		if (FMath::Abs(Closing) < 150.0) RivalClosingMps += (Closing - RivalClosingMps) * (1.0 - FMath::Exp(-Dt / 0.06));
		RivalDistanceM = D;
		int32 Nearer = 0;
		for (TActorIterator<AOsdsVehicle> It(GetWorld()); It; ++It)
		{
			if (*It != this && !Cast<AOsdsPlayerController>(It->GetController()) && FVector::Dist(Ear, It->GetActorLocation()) / 100.0 < D) ++Nearer;
		}
		// A sounding car keeps its voice a little longer, so two level cars do not trade it back and forth.
		const bool bPlaying = EngineSound && EngineSound->IsPlaying();
		bWant = D < RangeM && Nearer < MaxVoices + (bPlaying ? 1 : 0);
	}
	if (!bWant)
	{
		if (EngineSound && EngineSound->IsPlaying()) EngineSound->Stop();
		return;
	}
	if (!EngineSound)
	{
		EngineSound = NewObject<UOsdsEngineSoundComponent>(this, TEXT("EngineSound"));
		EngineSound->SetupAttachment(GetRootComponent());
		EngineSound->bAllowSpatialization = true;
		EngineSound->bOverrideAttenuation = true;
		FSoundAttenuationSettings& A = EngineSound->AttenuationOverrides;
		A.bAttenuate = true;
		A.bSpatialize = true;
		A.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
		A.AttenuationShapeExtents = FVector(static_cast<float>(NearM * 100.0), 0.f, 0.f);
		A.FalloffDistance = static_cast<float>((RangeM - NearM) * 100.0);
		FOsdsEngineVoiceSpec Spec;
		const FOsdsCarPresentationProfile* Profile = CarModel ? CarModel->GetProfile() : nullptr;
		if (Profile && Profile->EngineSound.IsSet()) Spec = Profile->EngineSound->Voice;
		OsdsEngineVoice::LoadCarVoice(CarId, Spec, EngineCabinDistanceM);
		EngineSound->ConfigureVoice(Spec);
		EngineSound->RegisterComponent();
	}
	// Doppler: the whole note rises as the car comes and drops as it goes. The voice is built from the engine's
	// turning speed, so a shifted speed is a shifted note (343 m/s, air at 20 C).
	const double Doppler = 343.0 / (343.0 - FMath::Clamp(RivalClosingMps, -120.0, 120.0));
	EngineSound->SetVolumeMultiplier(0.35f * OsdsAudioMix::World() * EngineSound->GetVoice().LevelTrim());
	FOsdsInlineFourSynth::FInputs In;
	In.Rpm = Telemetry.EngineRpm * Doppler;
	In.Combustion = Telemetry.SoundCombustion;
	In.ShaftLoad = Telemetry.SoundShaftLoad;
	In.Pedal = Telemetry.SoundThrottle;
	In.bStalled = Telemetry.bStalled;
	In.bCabin = false;
	In.LimiterRpm = (VehicleMovement->GetCarDefinition().FuelCutSpeedRpm - 25.0) * Doppler;
	In.PopAmount = VehicleMovement->GetCarDefinition().ExhaustPopAmount;
	EngineSound->SetEngineState(In);
	if (!EngineSound->IsPlaying())
	{
		EngineSound->Start();
		UE_LOG(LogOsdsVehiclePawn, Display, TEXT("Rival engine heard at %.0f m (%s)"), RivalDistanceM, EngineSound->GetVoice().Describe());
	}
}

void AOsdsVehicle::UpdateRoadNoise(const FOsdsVehicleTelemetry& Telemetry, bool bInSeat, bool bWant, float DeltaSeconds)
{
	FOsdsDriveTelemetry Drive;
	ToDriveTelemetry(VehicleMovement->GetCarDefinition(), Telemetry, Drive);
	// Roughness: the suspension travel rate, high-passed so steady roll or dive does not
	// read as a rough road; 0 smooth .. 1 rough (RoadNoise.gd update_roughness).
	const double Dt = FMath::Max(static_cast<double>(DeltaSeconds), 1.0 / 240.0);
	double Rate = 0.0;
	for (int32 I = 0; I < 4; ++I)
	{
		const double Y = Drive.Wheels[I].SuspensionTravelM;
		if (bTravelKnown) Rate += FMath::Min(1.5, FMath::Abs(Y - Travel[I]) / Dt);
		Travel[I] = Y;
	}
	bTravelKnown = true;
	Rate *= .25;
	TravelSlow += (Rate - TravelSlow) * (1.0 - FMath::Exp(-Dt / .5));
	Roughness += (FMath::Clamp((Rate - TravelSlow) / .35, 0.0, 1.0) - Roughness) * (1.0 - FMath::Exp(-Dt / .1));
	if (!bWant)
	{
		if (RoadNoise && RoadNoise->IsPlaying()) RoadNoise->Stop();
		return;
	}
	if (!RoadNoise)
	{
		RoadNoise = NewObject<UOsdsRoadNoiseComponent>(this, TEXT("RoadNoise"));
		RoadNoise->SetupAttachment(GetRootComponent());
		RoadNoise->RegisterComponent();
	}
	const FOsdsCarDefinition& Car = VehicleMovement->GetCarDefinition();
	FOsdsRoadNoiseSynth::FInputs In;
	const double Speed = Drive.BodyVelocityMps.Size2D();
	In.SpeedMps = Speed;
	In.Bump = Roughness;
	In.bCabin = bInSeat;
	In.bTyres = true;
	In.Model = OsdsAudioMix::TyreSoundModel();
	double Grip = 0.0;
	int32 Contacts = 0;
	// Slip angle counts as the car rolls (OsdsHaptics: none at a standstill).
	const double LateralFeel = FMath::SmoothStep(OsdsHaptics::LateralFeelFromMps, OsdsHaptics::LateralFeelToMps, Speed);
	for (int32 I = 0; I < 4; ++I)
	{
		const FOsdsDriveWheelTelemetry& W = Drive.Wheels[I];
		Grip += W.bContact ? W.SurfaceGrip : 0.0;
		Contacts += W.bContact ? 1 : 0;
		FOsdsRoadNoiseSynth::FTyre& T = In.Tyres[I];
		T.S = W.bContact ? OsdsHaptics::NormalizedSlip(W.SlipRatio, W.PeakSlipRatio, W.SlipAngleRad * LateralFeel, W.PeakSlipAngleRad) : 0.0;
		T.Load = W.NormalLoadN / FMath::Max(Car.ReferenceCornerLoadN, 1.0);
		// The contact patch slides at the ground speed times the combined slip.
		T.Slide = Speed * FMath::Sqrt(FMath::Square(W.SlipRatio) + FMath::Square(FMath::Tan(FMath::Clamp(W.SlipAngleRad, -1.4, 1.4))));
		// Standing still that is zero, however fast the wheel spins: then the rubber's own speed counts.
		if (Speed < 3.0 && CVarBurnoutSqueal.GetValueOnGameThread() != 0 && Telemetry.Wheels.IsValidIndex(I))
		{
			T.Slide = FMath::Max(T.Slide, OsdsTyreFx::SlideMps(Telemetry.Wheels[I], Telemetry.ForwardSpeedMps, Car.TireFreeRadiusM()));
		}
	}
	In.Contact = Contacts / 4.0;
	In.Grip = Contacts > 0 ? Grip / Contacts : 1.0;
	// What the tyres roll on: the share on concrete (a kerb, a concrete road) and any kerb.
	int32 OnConcrete = 0;
	bool bAnyKerb = false;
	double Rumble = 0.0;
	for (int32 I = 0; I < 4; ++I)
	{
		OnConcrete += Drive.Wheels[I].SurfaceKind == static_cast<uint8>(EOsdsSurfaceKind::Concrete) ? 1 : 0;
		bAnyKerb |= Drive.Wheels[I].bKerb;
		// The surface's own texture (OsdsSurfaces rumble: setts, chip seal, a kerb's ridges), loudest of the four.
		Rumble = FMath::Max(Rumble, OsdsSurfaces::Row(static_cast<EOsdsSurfaceType>(Drive.Wheels[I].SurfaceType)).Rumble);
	}
	In.ConcreteShare = Contacts > 0 ? OnConcrete / static_cast<double>(Contacts) : 0.0;
	if (bAnyKerb) In.Bump = FMath::Max(In.Bump, 0.6);
	In.Bump = FMath::Max(In.Bump, 0.6 * Rumble * FMath::SmoothStep(2.0, 15.0, FMath::Abs(Telemetry.ForwardSpeedMps)));
	// The wind noise follows the air past the car, not the road: a head wind is louder.
	In.AirSpeedMps = (FVector(GetVelocity()) / 100.0 - AirWindMps).Size();
	In.TyreRadiusM = Car.TireFreeRadiusM();
	In.WheelbaseM = Car.WheelbaseM;
	if (CVarWetRoadSound.GetValueOnGameThread() != 0)
	{
		const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(GetWorld());
		const AOsdsEnvironment* Environment = Environments ? Environments->GetEnvironment() : nullptr;
		In.Wet = Environment ? Environment->GetRoadWetness() : 0.0;
	}
	RoadNoise->SetVolumeMultiplier(OsdsAudioMix::World());
	RoadNoise->SetRoadState(In);
	if (!RoadNoise->IsPlaying())
	{
		RoadNoise->Start();
		UE_LOG(LogOsdsVehiclePawn, Display, TEXT("Road noise playing (tyres, road and wind, %d Hz stereo)"), FOsdsRoadNoiseSynth::SampleRate);
	}
}

void AOsdsVehicle::UpdateNatureSound(const FOsdsVehicleTelemetry& Telemetry, bool bInSeat, bool bWant)
{
	if (!bWant)
	{
		if (NatureSound && NatureSound->IsPlaying()) NatureSound->Stop();
		return;
	}
	if (!NatureSound)
	{
		NatureSound = NewObject<UOsdsNatureComponent>(this, TEXT("NatureSound"));
		NatureSound->SetupAttachment(GetRootComponent());
		NatureSound->RegisterComponent();
	}
	// The ear is the camera; the car's own way says where the roadside is.
	const APlayerController* PC = Cast<APlayerController>(GetController());
	const APlayerCameraManager* Camera = PC ? PC->PlayerCameraManager.Get() : nullptr;
	const FVector EarCm = Camera ? Camera->GetCameraLocation() : GetActorLocation();
	const double HeadingYaw = GetActorRotation().Yaw;
	const double ViewYaw = Camera ? Camera->GetCameraRotation().Yaw : HeadingYaw;
	const FOsdsCarDefinition& Car = VehicleMovement->GetCarDefinition();
	double EngineShare = -1.0;
	if (Car.EngineKind != TEXT("electric") && Telemetry.EngineRpm > 100.0)
	{
		EngineShare = FMath::Clamp((Telemetry.EngineRpm - Car.IdleSpeedRpm) / FMath::Max(Car.FuelCutSpeedRpm - Car.IdleSpeedRpm, 500.0), 0.0, 1.0);
	}
	NatureSound->SetVolumeMultiplier(OsdsAudioMix::World());
	NatureSound->UpdateNature(EarCm, ViewYaw, HeadingYaw, GetVelocity().Size() / 100.0, EngineShare, bInSeat);
	if (!NatureSound->IsPlaying())
	{
		NatureSound->Start();
		UE_LOG(LogOsdsVehiclePawn, Display, TEXT("Nature sound playing (birds, insects, leaves, %d Hz stereo)"), FOsdsNatureSynth::SampleRate);
	}
}

// --- Car model ---------------------------------------------------------------

void AOsdsVehicle::ToVisualState(const FOsdsCarDefinition& Car, const FOsdsVehicleTelemetry& In, FOsdsCarVisualState& Out)
{
	for (int32 I = 0; I < 4; ++I)
	{
		FOsdsWheelVisualState& W = Out.Wheels[I];
		if (!In.Wheels.IsValidIndex(I))
		{
			W = FOsdsWheelVisualState();
			continue;
		}
		const FOsdsWheelTelemetry& V = In.Wheels[I];
		const bool bLeft = I == 0 || I == 2;
		// The model's steer is positive to the left; the vehicle's to the right.
		W.SteerAngleRad = static_cast<float>(-FMath::DegreesToRadians(V.SteerAngleDeg));
		// Inclination leans the top toward the car's right; camber is positive with the top outboard.
		W.CamberRad = static_cast<float>(FMath::DegreesToRadians(V.InclinationDeg) * (bLeft ? -1.0 : 1.0));
		W.SpinAngleRad = static_cast<float>(FMath::Fmod(FMath::DegreesToRadians(V.SpinAngleDeg), UE_DOUBLE_TWO_PI));
		// Bump (wheel up toward the body) is positive: the strut shorter than at static ride.
		W.SuspensionTravelCm = static_cast<float>(Car.StaticSuspensionLengthM * 100.0 - V.SuspensionLengthCm);
	}
	Out.bBrake = In.bServiceBrake;
	// The instruments: the speedometer reads the road speed along the car, the tachometer the engine.
	Out.SpeedMps = static_cast<float>(FMath::Abs(In.ForwardSpeedMps));
	Out.EngineRpm = static_cast<float>(In.EngineRpm);
	Out.BoostPsi = In.MaxBoostPsi > 0.0 ? static_cast<float>(In.ManifoldGaugePsi) : 0.f;
	Out.Gear = In.Gear;
	Out.bEngineRunning = !In.bStalled;
}

bool AOsdsVehicle::AreLampsWanted() const
{
	if (bLampsOn)
	{
		return true;
	}
	if (bTrackNoLamps)
	{
		return false;
	}
	const UOsdsEnvironmentSubsystem* Subsystem = UOsdsEnvironmentSubsystem::Get(GetWorld());
	const AOsdsEnvironment* Environment = Subsystem ? Subsystem->GetEnvironment() : nullptr;
	return Environment && Environment->GetSunPosition().ApparentElevationDeg < -1.0;
}

bool AOsdsVehicle::GetCarVisualState(FOsdsCarVisualState& OutState) const
{
	FOsdsVehicleTelemetry Telemetry;
	VehicleMovement->CopyTelemetry(Telemetry);
	if (Telemetry.PhysicsSteps <= 0)
	{
		return false;
	}
	ToVisualState(VehicleMovement->GetCarDefinition(), Telemetry, OutState);
	OutState.bLamps = AreLampsWanted();
	// The rim follows the rack through the column: the car's ratio on centre (or the tuned one),
	// quickening toward lock to the car's lock-to-lock turns.
	const FOsdsVehicleSetup Setup = GetVehicleSetup();
	if (Setup.SteeringRatio > 0.0)
	{
		// The rack is positive to the right; the model's steer to the left.
		OutState.SteeringWheelRad = static_cast<float>(-OsdsSteering::HandWheelRad(FMath::DegreesToRadians(Telemetry.SteeringAngleDeg),
			Setup.SteeringRatio, Setup.ParkingRackAngleRad, Setup.SteeringLockTurns));
		OutState.bHasSteeringWheel = true;
	}
	return true;
}

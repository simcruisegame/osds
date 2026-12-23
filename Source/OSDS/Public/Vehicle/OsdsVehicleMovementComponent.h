// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Vehicle/OsdsSlipstream.h"
#include "Gameplay/OsdsOdometer.h"
#include "Components/ActorComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/EngineTypes.h"
#include "Templates/Function.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/OsdsFarPhysics.h"
#include "Vehicle/OsdsStepPose.h"
#include "Vehicle/OsdsVehicleSim.h"
#include "Vehicle/OsdsVehicleTelemetry.h"
#include "OsdsVehicleMovementComponent.generated.h"

class UPrimitiveComponent;
struct FOsdsVehiclePhysicsState;
class FOsdsVehicleSimCallback;

/**
 * What a physics-thread driver (a bench, a replay, an autopilot) sees and may
 * change before each fixed step. Runs on the physics thread with the vehicle
 * locked; never touch UObjects from it.
 */
struct FOsdsVehicleDriverContext
{
	FOsdsVehicleSim& Sim;
	/** Body state for this step; edit it and set bBodyStateChanged to teleport or set velocities. */
	FOsdsBodyState& Body;
	FOsdsVehicleControls& Controls;
	double DeltaTimeS = 0.0;
	/** Physics time at the start of this step. */
	double SimTimeS = 0.0;
	int64 StepIndex = 0;
	bool bBodyStateChanged = false;
};

/**
 * Drives a Chaos rigid body as a car. The OSDS vehicle model
 * (FOsdsVehicleSim) runs on the physics thread in a Chaos sim callback
 * at the solver's fixed asynchronous step; forces and torque go straight to
 * the physics particle each step. Controls set here reach the physics thread
 * on its next step; telemetry is the last completed step.
 *
 * The owner's root component must be a simulating primitive (AOsdsVehicle
 * builds one from the car's collision box).
 */
UCLASS(ClassGroup = (OSDS), meta = (BlueprintSpawnableComponent))
class OSDS_API UOsdsVehicleMovementComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UOsdsVehicleMovementComponent();

	/** Install a car (before BeginPlay, or later to swap cars and reset). */
	void SetCarDefinition(const FOsdsCarDefinition& Car);
	const FOsdsCarDefinition& GetCarDefinition() const;

	/** Load data/cars/<CarId>.json and install it. */
	UFUNCTION(BlueprintCallable, Category = "OSDS|Vehicle")
	bool LoadCarById(const FString& CarId);

	// Driver controls (game thread).
	UFUNCTION(BlueprintCallable, Category = "OSDS|Vehicle|Controls")
	void SetThrottle(float Value);

	UFUNCTION(BlueprintCallable, Category = "OSDS|Vehicle|Controls")
	void SetBrake(float Value);

	/** -1..1, positive right. bFromThumbstick applies the stick's centre shaping and rates. */
	UFUNCTION(BlueprintCallable, Category = "OSDS|Vehicle|Controls")
	void SetSteer(float Value, bool bFromThumbstick = false);

	/** Replace every driver control at once (the driving shell, once per frame). */
	void SetDriverControls(const FOsdsVehicleControls& Controls);

	/** Rear parking brake. */
	UFUNCTION(BlueprintCallable, Category = "OSDS|Vehicle|Controls")
	void SetHandbrake(bool bEngaged);

	/** Full service brake held regardless of the pedal. */
	UFUNCTION(BlueprintCallable, Category = "OSDS|Vehicle|Controls")
	void SetFullBrake(bool bEngaged);

	UFUNCTION(BlueprintCallable, Category = "OSDS|Vehicle|Controls")
	void SetClutch(float Value);

	UFUNCTION(BlueprintCallable, Category = "OSDS|Vehicle|Controls")
	void ShiftUp();

	UFUNCTION(BlueprintCallable, Category = "OSDS|Vehicle|Controls")
	void ShiftDown();

	/** An H shifter's lever (manual only): straight to this gear, -1 reverse, 0 neutral, 1.. */
	void SelectGear(int32 Gear);

	UFUNCTION(BlueprintCallable, Category = "OSDS|Vehicle|Controls")
	void ToggleManual();

	UFUNCTION(BlueprintCallable, Category = "OSDS|Vehicle|Controls")
	void SetManualTransmission(bool bManual);

	/** Restart a stalled engine (manual: in neutral or with the clutch down). */
	UFUNCTION(BlueprintCallable, Category = "OSDS|Vehicle|Controls")
	void RequestEngineStart();

	/** Water on the road (0 dry .. 1 soaked): the tyres' grip falls with it, by surface. */
	void SetRoadWetness(float Wetness);

	/** The sun on the road (0 night to 1 overhead in a clear sky, OsdsSurfaces::SunShare): it warms each surface over
	 *  the air by its albedo, and the tyres trade heat with it. */
	void SetSunOnRoad(double SunShare);

	/** The air the car drives through: density (kg/m3), wind at its height (m/s, world axes) and its
	 *  temperature (C; below -100 keeps the last), which the tyres and brakes cool toward. */
	/** Tyres at their best temperature and discs working warm, now, instead of parked at the air's (benches). */
	void StartWarm();
	/** Puts this much fuel in the tank (kg, never over its start fuel) and returns the share it holds then; -1 for a car without fuel in its file. */
	double AddFuel(double Kg);

	void SetAir(double DensityKgPerM3, const FVector& WindMps, double TemperatureC = -1000.0);
	/** The car is in (or ahead of) another car's wake: OsdsSlipstream::Share. Kept until set again; the default is clean air. */
	void SetAeroShare(const FOsdsAeroShare& Share);

	/** Assisted steering for keys and sticks; off for a steering wheel or a bench servo. */
	UFUNCTION(BlueprintCallable, Category = "OSDS|Vehicle|Controls")
	void SetSteeringAssist(bool bAssist);

	/** Teleport the body, stop it, and restart the drivetrain (Powertrain.gd restart). */
	UFUNCTION(BlueprintCallable, Category = "OSDS|Vehicle")
	void ResetVehicle(const FTransform& BodyTransform);

	/** As ResetVehicle, but the car keeps rolling forward at this speed (its wheels with it), in automatic drive. */
	void ResetVehicleRolling(const FTransform& BodyTransform, double ForwardSpeedMps);

	// Telemetry (game thread copy of the last physics step).
	UFUNCTION(BlueprintPure, Category = "OSDS|Vehicle|Telemetry")
	FOsdsVehicleTelemetry GetTelemetry() const;

	void CopyTelemetry(FOsdsVehicleTelemetry& OutTelemetry) const;

	/**
	 * The lap clock's feed: with it on, the physics keeps the body's place on every step, and TakeStepPoses
	 * hands over (and empties) what it kept since the last call, oldest first. It holds PoseTraceCapacity
	 * steps (5.7 s at 360 a second); past that the oldest half is dropped.
	 */
	static constexpr int32 PoseTraceCapacity = 2048;
	void SetPoseTrace(bool bOn) const;
	void TakeStepPoses(TArray<FOsdsStepPose>& Out) const;

	/** The logbook's feed: the distance and time driven since the last call, summed on the physics steps. One reader. */
	FOsdsOdometer TakeDriven() const;

	UFUNCTION(BlueprintPure, Category = "OSDS|Vehicle|Telemetry")
	float GetForwardSpeedMps() const;

	/** A wheel on the road turns at under 0.6 of the road's speed, over 5 m/s: locked, or about to. */
	bool IsWheelLocked() const;

	UFUNCTION(BlueprintPure, Category = "OSDS|Vehicle|Telemetry")
	float GetEngineRpm() const;

	UFUNCTION(BlueprintPure, Category = "OSDS|Vehicle|Telemetry")
	FString GetGearText() const;

	UFUNCTION(BlueprintPure, Category = "OSDS|Vehicle|Telemetry")
	float GetSteeringAngleDeg() const;

	/**
	 * Run a function on the physics thread before every step of the car's model (benches,
	 * replays): every physics step, or every third for a far car (SetFarPhysics). Pass an empty function to remove it.
	 */
	void SetPhysicsThreadDriver(TFunction<void(FOsdsVehicleDriverContext&)> Driver);

	/** How near other cars and walls are: a far car's model runs less often (OsdsFarPhysics). Near until told. */
	void SetFarPhysics(OsdsFarPhysics::EMode Mode);

	/** Run a function on the physics thread with the vehicle locked (reads between steps). */
	void ReadPhysicsState(TFunctionRef<void(const FOsdsVehicleSim&)> Reader) const;

	/** The longest wheel/driveline sub-interval; the solver's fixed step is split to stay under it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "OSDS|Vehicle|Physics")
	double MaxWheelSubstepSeconds = 1.0 / 360.0;

	/** Channel the suspension rays trace on. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "OSDS|Vehicle|Physics")
	TEnumAsByte<ECollisionChannel> GroundTraceChannel = ECC_Visibility;

	/** Assisted steering at BeginPlay (Powertrain.gd: a car a person drives). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "OSDS|Vehicle")
	bool bSteeringAssist = true;

	/** Start in the manual gearbox. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "OSDS|Vehicle")
	bool bStartManual = false;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	void ConfigureBody();
	UPrimitiveComponent* GetBodyComponent() const;

	/**
	 * The root body's Chaos particle is replaced whenever its physics state is
	 * recreated (collision switched off and on, a re-register): forget the old
	 * particle before the physics thread can touch it, and configure the new one.
	 */
	UFUNCTION()
	void HandleBodyPhysicsStateChanged(UPrimitiveComponent* ChangedComponent, EComponentPhysicsStateChange StateChange);

	TWeakObjectPtr<UPrimitiveComponent> BoundBody;

	TSharedPtr<FOsdsVehiclePhysicsState, ESPMode::ThreadSafe> PhysicsState;
	FOsdsVehicleSimCallback* SimCallback = nullptr;
};

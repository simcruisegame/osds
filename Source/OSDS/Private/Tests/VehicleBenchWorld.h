// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Templates/Function.h"
#include "Tests/AutomationCommon.h"
#include "Vehicle/CarDefinition.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"

class AOsdsVehicle;
class UWorld;

/**
 * A throwaway game world for vehicle benches: a flat static box whose top is
 * the plane Z = 0, the Chaos solver ticking asynchronously at a chosen fixed
 * step on a single thread (deterministic), and a manual tick loop.
 */
class FOsdsVehicleBenchWorld
{
public:
	explicit FOsdsVehicleBenchWorld(double FixedStepS, double GroundHalfSizeM = 3000.0, bool bSingleThreaded = true);
	~FOsdsVehicleBenchWorld();

	bool IsValid() const { return World != nullptr; }
	UWorld* GetWorld() const { return World; }
	double GetFixedStepS() const { return FixedStepS; }

	/** Spawn a car with its Godot origin at GroundLocationM (metres) facing +X; benches use Direct steering. */
	AOsdsVehicle* SpawnVehicle(const FOsdsCarDefinition& Car, const FVector3d& GroundLocationM,
		TFunction<void(FOsdsVehicleDriverContext&)> Driver, bool bSteeringAssist = false,
		double MaxWheelSubstepS = 1.0 / 360.0);

	/**
	 * Tick the world until Done() returns true or MaxSimSeconds of game time have elapsed.
	 * GameFrameS is the game frame time; 0 means about 1/60 s, a whole number of fixed steps.
	 */
	bool RunUntil(TFunctionRef<bool()> Done, double MaxSimSeconds, double GameFrameS = 0.0);

	/** Body (root) location in metres for a car origin at GroundLocationM. */
	static FVector3d BodyLocationForGround(const FOsdsCarDefinition& Car, const FVector3d& GroundLocationM);

private:
	FTestWorldWrapper Wrapper;
	UWorld* World = nullptr;
	double FixedStepS = 1.0 / 360.0;
	/** osds.Surface.SunOnRoad before the bench: the bench road stays at the air's temperature, as the car targets were tuned. */
	int32 SunOnRoadBefore = -1;
};

/** Load a canonical car or fail the test. */
bool OsdsLoadBenchCar(FAutomationTestBase& Test, const FString& CarId, FOsdsCarDefinition& OutCar);

#endif

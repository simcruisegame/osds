// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/BoxComponent.h"
#include "OsdsCarBodyComponent.generated.h"

/**
 * The car's collision body: the box from its definition with its lower long edges and lower
 * corners rounded. A plain box's sharp lower edge and corners caught a vertical wall on a
 * banking (Bristol, 2026-12-20): the solver gave 9-10 rad/s of spin in one step and the car
 * lifted. Here the box's lower sides are two rails (capsules along the car) and its lower ends
 * two capsules across it, so the body meets a wall or another car on a rounded surface, low,
 * near the centre of mass. The upper part is the box set in by the rounding radius (a car's
 * tumblehome). The outer size is the box's, and mass, centre of mass and inertia are set by
 * UOsdsVehicleMovementComponent from the car data, so the shape changes only the contacts.
 */
UCLASS(ClassGroup = OSDS, meta = (BlueprintSpawnableComponent))
class OSDS_API UOsdsCarBodyComponent : public UBoxComponent
{
	GENERATED_BODY()

public:
	/** Rounding radius (cm) for a box of this half size: a fifth of a metre at most (estimate), less for a low car. */
	static double RoundingRadiusCm(const FVector& HalfSizeCm);

	virtual void UpdateBodySetup() override;
};

// Copyright OSDS contributors. All Rights Reserved.

#include "Vehicle/OsdsCarBodyComponent.h"

#include "HAL/IConsoleManager.h"
#include "PhysicsEngine/BodySetup.h"

static TAutoConsoleVariable<int32> CVarRoundedBody(
	TEXT("osds.Vehicle.RoundedBody"), 1,
	TEXT("Car collision body: 1 (default) the box with rounded lower edges and corners; 0 the plain box (for A/B; takes effect for cars made after the change)."));

double UOsdsCarBodyComponent::RoundingRadiusCm(const FVector& HalfSizeCm)
{
	// 20 cm at most; no more than 80 % of the half height (the formula car's body is 35 cm tall) or 40 % of the half width.
	return FMath::Min3(20.0, 0.8 * HalfSizeCm.Z, 0.4 * HalfSizeCm.Y);
}

void UOsdsCarBodyComponent::UpdateBodySetup()
{
	Super::UpdateBodySetup();
	if (bUseArchetypeBodySetup || !ShapeBodySetup || ShapeBodySetup->AggGeom.BoxElems.Num() != 1)
	{
		return;
	}
	FKAggregateGeom& Geom = ShapeBodySetup->AggGeom;
	Geom.SphylElems.Reset();
	const FVector Half = BoxExtent;
	FKBoxElem& Core = Geom.BoxElems[0];
	Core.Center = FVector::ZeroVector;
	Core.Rotation = FRotator::ZeroRotator;
	Core.X = 2.0 * Half.X;
	Core.Y = 2.0 * Half.Y;
	Core.Z = 2.0 * Half.Z;
	if (CVarRoundedBody.GetValueOnGameThread() == 0)
	{
		return;
	}
	const double R = RoundingRadiusCm(Half);
	if (R < 2.0 || Half.X <= R || Half.Y <= R)
	{
		return;
	}
	// The core: full height, set in by R at the sides and ends.
	Core.X = 2.0 * (Half.X - R);
	Core.Y = 2.0 * (Half.Y - R);
	const double LowZ = -Half.Z + R;
	// The rails along the lower sides: capsules on X (a sphyl's axis is its local Z).
	for (const double Side : { -1.0, 1.0 })
	{
		FKSphylElem Rail(R, 2.0 * (Half.X - R));
		Rail.Center = FVector(0.0, Side * (Half.Y - R), LowZ);
		Rail.Rotation = FRotator(90.0, 0.0, 0.0);
		Geom.SphylElems.Add(Rail);
	}
	// The lower ends: capsules on Y. Where they meet the rails the corners are spheres of radius R.
	for (const double End : { -1.0, 1.0 })
	{
		FKSphylElem Across(R, 2.0 * (Half.Y - R));
		Across.Center = FVector(End * (Half.X - R), 0.0, LowZ);
		Across.Rotation = FRotator(0.0, 0.0, 90.0);
		Geom.SphylElems.Add(Across);
	}
	// The upper part's corners are still square but sit R inside the rails' reach.
}

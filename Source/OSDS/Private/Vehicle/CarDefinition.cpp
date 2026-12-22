// Copyright OSDS contributors. All Rights Reserved.

#include "Vehicle/CarDefinition.h"

double FOsdsCarDefinition::TireFreeRadiusM() const
{
	return (RimDiameterIn * 0.0254 * 0.5) + (TireSectionWidthM * TireAspectRatio);
}

double FOsdsCarDefinition::StartMassKg() const
{
	return FuelStartKg > 0.0 ? FMath::Max(MassKg - FuelInMassKg + FuelStartKg, 1.0) : MassKg;
}

bool FOsdsCarDefinition::IsDrivenWheel(const int32 WheelIndex) const
{
	if (WheelIndex < 0 || WheelIndex > 3)
	{
		return false;
	}
	if (DrivetrainLayout == TEXT("awd"))
	{
		return true;
	}
	return DrivetrainLayout == TEXT("fwd") ? WheelIndex < 2 : WheelIndex > 1;
}

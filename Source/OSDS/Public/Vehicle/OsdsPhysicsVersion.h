// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The version of the car physics that best laps and ghosts carry (the lap book, laps.json). A lap driven on another
 * version is kept and shown as older, but it is not raced against and gives no medal.
 *
 * Raise it by hand in the change that moves lap times: when the same driving gives a lap time more than 0.5 % (estimate)
 * off, from tyres, aero, engines, weight, or the shape or grip of the road. A change of looks or sound does not count.
 */
namespace OsdsCarPhysics
{
	inline constexpr const TCHAR* Version = TEXT("4.4-3");
}

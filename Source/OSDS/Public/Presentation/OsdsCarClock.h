// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UMaterialInterface;

/**
 * The car's dashboard clock: a seven-segment LCD drawn by a material over the
 * model's own display texture, showing the local time at the place being
 * driven. The model's texture has a fixed time painted on it ("2:15" in the
 * NB); the profile names the material and the digits' box in the texture.
 */
namespace OsdsCarClock
{
	/** The clock material (editor builds make it in memory; null without one). */
	OSDS_API UMaterialInterface* Get();

	/**
	 * Local civil time at a place, as minutes after midnight, by the time zones and the daylight
	 * saving rule of OsdsTimeOfDay. The car itself shows AOsdsEnvironment::GetLocalTime.
	 */
	OSDS_API int32 LocalMinutes(const FDateTime& Utc, double LatitudeDeg, double LongitudeDeg);

	/** Hours and minutes as the 12-hour clock shows them (12:00-11:59, no leading zero). */
	OSDS_API FString Format12(int32 LocalMinutes);
}

/**
 * A digital instrument cluster (the C8's): the model's painted screen with the live speed in
 * digits and the tachometer's lit arc, drawn by a material from two scalars (Mph, Rpm) the car
 * sets each frame. The painted (static) arc is erased first.
 */
namespace OsdsCarScreen
{
	/** The screen material (editor builds make it in memory; packaged builds load the saved copy). */
	OSDS_API UMaterialInterface* Get();
}

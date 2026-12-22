// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The volume menu's three levels (Settings: Master, Engine, World), 0..1 each:
 * osds.Audio.MasterVolume, osds.Audio.EngineVolume (your car's engine and turbo) and
 * osds.Audio.WorldVolume (tyres, road, wind, the traffic's engines, birds and insects). Saved as
 * preferences master_volume / engine_volume / world_volume in hundredths.
 */
namespace OsdsAudioMix
{
	OSDS_API float Master();
	/** Master x engine: the player's engine. */
	OSDS_API float Engine();
	/** Master x world: road noise, traffic, birds and insects. */
	OSDS_API float World();
	/** osds.Audio.TyreSound: 1 the 4.3 tyre and road sound (fitted to measured spectra), 0 the 4.2 sound. */
	OSDS_API int32 TyreSoundModel();
}

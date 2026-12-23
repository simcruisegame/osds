// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UMaterialInterface;

/**
 * Car mirrors that show the road behind. One low-resolution capture looks back
 * from the driver's head with a wide lens; the mirror material reflects the
 * view ray off each mirror pixel and looks that direction up in the capture,
 * so the rear-view and both door mirrors share it (parallax is small for what a
 * mirror shows: the street metres and more behind). Without a capture (the
 * turntable, the Low preset) the glass shows a plain sky-grey.
 */
namespace OsdsCarMirror
{
	/** The mirror material (editor builds make it in memory; null without one). */
	OSDS_API UMaterialInterface* Get();

	/**
	 * What the capture gets wrong about the weather, and what the glass puts right (osds.Mirrors.CloudMatch).
	 * The capture draws no clouds (they cost 0.9 ms), and in this game the clouds are what dims the sun: under a grey sky
	 * the mirror's street stood in full sunshine, about five times too bright, and the glass was white (2026-12-23).
	 */
	struct FSky
	{
		/** The light on the ground under this sky over the light the capture puts there: 1 under a clear sky, about 0.2 overcast. */
		float Ground = 1.f;
		/** The grey of a closed cloud cover, cd/m2 (its light on the ground over pi), and how much of it hides the capture's blue sky. */
		float CloudNits = 0.f;
		float CloudShare = 0.f;
	};
	/**
	 * ClosedDeck (AOsdsEnvironment::GetClosedDeck): how far the overcast sky of osds.Look.Haze has taken over. It takes the
	 * sun away itself and is in the capture, so that share needs no second dimming and no grey laid over it.
	 */
	OSDS_API FSky SkyFor(double SunElevationDeg, double CloudCover, double ClosedDeck = 0.0);
}

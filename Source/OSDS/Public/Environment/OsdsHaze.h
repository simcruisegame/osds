// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

struct FOsdsWeatherConditions;
class UMaterialInterface;

/**
 * The air between the eye and the far scene (osds.Look.Haze): how much of it haze, mist and rain fill, and the sky of a
 * closed cloud deck. Numbers only, so each has a test; AOsdsEnvironment puts them on the engine's atmosphere and fog.
 */
struct OSDS_API FOsdsHaze
{
	/** osds.Look.Haze: 0 is the air and the rain sky as they were before 4.4. */
	static bool IsOn();

	/** 0 for the humid East, the Northwest coast, Alaska and Hawaii; 1 for the dry West; fading over the Great Plains. */
	static double DryClimate(double LatitudeDeg, double LongitudeDeg);
	/** Relative humidity (percent) where no live weather gave one (estimate): damp mornings and nights, drier afternoons. */
	static double UsualHumidityPct(double LatitudeDeg, double LongitudeDeg, double SunElevationDeg);
	/** How much more light haze scatters at a humidity than when dry: 1 at 40 percent, about 3 at 85, about 7 at 95. */
	static double HumidityGrowth(double HumidityPct);

	/** The haze (aerosol) near the ground and the height it fills. */
	struct FAir
	{
		double SurfacePerKm = 0.0;
		double ScaleHeightKm = 1.0;
		/** How much bluer than white its light is: small dry particles 1.3, drops swollen by damp air 0.6. */
		double Angstrom = 1.3;
	};
	/**
	 * From what is known: a real visibility under 25 km is used as it is. "40 km" is how the weather readers write "farther
	 * than the airport reports" (10 miles), and there climate and humidity decide. OpticalDepth: the measured column, negative when unknown.
	 */
	static FAir Air(double VisibilityKm, double HumidityPct, double OpticalDepth, double LatitudeDeg, double LongitudeDeg, double SunElevationDeg);

	/** Morning mist in low places, 0 to 1: damp air, hardly any wind, an open sky and a sun that is not up long. */
	static double MorningMist(double HumidityPct, double WindMs, double CloudCover, bool bFalling, double SunElevationDeg, double SunAzimuthDeg);
	/** The full mist's extinction at its floor, per km (about 1.3 km of view), and its scale height in metres (estimates). */
	static constexpr double MistPerKm = 3.0;
	static constexpr double MistHeightM = 30.0;

	/** The sky is one closed deck (cover from 0.9; rain brings its own with osds.Weather.RainSky): it gets the overcast sky instead of cloud puffs. */
	static bool IsClosedDeck(const FOsdsWeatherConditions& Weather);
	/** CIE overcast sky (ISO 15469 type 16): cd/m2 at a height over the horizon, under EV lux on the ground. */
	static double OvercastLuminance(double GroundLux, double ElevationDeg);

	/** Unreal's height fog density and falloff for an extinction (1/km) and a scale height (m). */
	static float FogDensity(double ExtinctionPerKm);
	static float FogFalloff(double ScaleHeightM);

	/** Strength of the sun's screen-space rays, in steps: a low open sun, more in damp air. */
	static float RayStrength(double SunElevationDeg, double HumidityPct, double ClosedDeck);

	/**
	 * How strongly lamps light the air. Rain drops throw a lamp's light on at narrow angles, which the fog's one broad
	 * lobe misses; without a boost no beam shows in rain (estimate). 1 when dry or in fog.
	 */
	static float LampScatter();
	static void SetLampScatter(float Value);
};

/** The overcast sky's dome material (IsSky, unlit), made in code and saved by the OsdsBuildWorldMaterials commandlet. */
namespace OsdsOvercast
{
	OSDS_API const TCHAR* MaterialPath();
	OSDS_API UMaterialInterface* GetMaterial();
}

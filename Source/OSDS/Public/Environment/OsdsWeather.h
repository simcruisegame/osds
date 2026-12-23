// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "OsdsWeather.generated.h"

/**
 * Observed weather the environment renders. The fields follow helper/conditions.mjs,
 * which reads the nearest METAR (aviationweather.gov) within 85 km:
 * {clear_sky, wet, station, at, km, cloud, visibility_m, description}.
 */
USTRUCT(BlueprintType)
struct OSDS_API FOsdsWeatherConditions
{
	GENERATED_BODY()

	/** Sky cover fraction: CLR 0, FEW 0.19, SCT 0.44, BKN 0.78, OVC 1. The Godot default sky was 0.12. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather", meta = (ClampMin = "0", ClampMax = "1"))
	float CloudCover = 0.12f;

	/** Meteorological visibility in metres. METAR reports cap at 10 statute miles (16 093 m). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather", meta = (ClampMin = "50"))
	float VisibilityM = 40000.0f;

	/** True when the station reported CLR/SKC, at least 10 km visibility and no weather. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	bool bClearSky = false;

	/** Liquid precipitation now (rain, drizzle, showers, thunderstorms). Snow is not wet road. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	bool bRaining = false;

	/** How hard it rains, mm/h; 0 when nobody said (FOsdsWeather::RainRateMmPerH). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float RainMmPerH = 0.0f;

	/** Thunder now, near or in the distance. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	bool bThunder = false;

	/** Frozen precipitation now (snow, grains, pellets, hail). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	bool bSnowing = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	FString Station;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	FString Description;

	/** Distance from the place to the reporting station, km (0 when not observed). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float StationKm = 0.0f;

	/**
	 * Column aerosol optical depth at 550 nm from the live air-quality feed (CAMS); negative
	 * when unknown. When known and the air is not misty it sets the haze instead of visibility.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float AerosolOpticalDepth = -1.0f;

	/** Wind at 10 m, m/s, and the direction it comes from (degrees clockwise from north). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float WindSpeedMs = 0.0f;

	/** The gusts' peak, m/s; 0 when not reported. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float WindGustMs = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float WindFromDeg = 0.0f;

	/** Somebody chose this wind (a start option, the console): real water then takes it like a measured one, 0 too. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	bool bWindSet = false;

	/** Air temperature at 2 m, degrees C (NaN-free default: a mild 20). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float TemperatureC = 20.0f;

	/** Relative humidity at 2 m, percent; negative when unknown (FOsdsHaze then takes the climate's usual one). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float HumidityPct = -1.0f;

	/** True when these conditions came from an observation rather than the default sky. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	bool bObserved = false;
};

/** Parsing and the slow-changing state derived from weather (surface water). */
struct OSDS_API FOsdsWeather
{
	/** A wind chosen by hand: the old report's gusts do not belong to it (they are then 1.6 times the wind, OsdsWind). */
	static void SetWind(FOsdsWeatherConditions& Weather, float SpeedMs);
	/** The wind in m/s that real water draws: a light breeze when nobody measured or chose one (estimate). */
	static float WaterWindMs(const FOsdsWeatherConditions& Weather);

	/** METAR present-weather rules (wxString): liquid precipitation, and frozen precipitation. */
	static bool IsRainWx(const FString& Wx);
	static bool IsSnowWx(const FString& Wx);
	/** TS, also in the vicinity (VCTS). */
	static bool IsThunderWx(const FString& Wx);
	/**
	 * How hard it rains, mm/h: 0 in the dry, and 4 (moderate rain) when only "rain" is known. The words of a report stand
	 * for the middle of their class in the AMS Glossary of Meteorology (light to 2.5, moderate to 7.6, heavy above;
	 * 1.5, 4 and 10 here), drizzle for 0.5 (estimate).
	 */
	static double RainRateMmPerH(const FOsdsWeatherConditions& Weather);
	static float RainRateOfWx(const FString& Wx);
	static float RainRateOfWmo(int32 WmoCode);

	/**
	 * Reads one conditions object as written by helper/conditions.mjs. An empty object
	 * ({} - no station within 85 km) leaves Out at its defaults and returns true.
	 * The METAR "wet" flag also matches snow; the raw wx string, when present as
	 * "wx", splits rain from snow.
	 */
	static bool ParseConditionsJson(const FString& Json, FOsdsWeatherConditions& Out, FString& OutError);

	/**
	 * Advances road surface water w in [0,1]: rain wets it with a 3-minute time constant,
	 * dry weather dries it with a 15-minute one (proposal 18, road-load-weather).
	 */
	static float StepRoadWetness(float Wetness, bool bRaining, float DeltaSeconds);

	/**
	 * The sky that belongs to rain (osds.Weather.RainSky): the cloud the drops fall from stands overhead, so a rainy
	 * place is overcast (estimate; a shower under a hole in the cloud is not drawn) and not "clear". Weather nobody
	 * measured also loses its 40 km view: at most 10 km (estimate; a METAR's own visibility stays). Dry weather is
	 * returned as it came.
	 */
	static FOsdsWeatherConditions WithRainSky(const FOsdsWeatherConditions& Conditions);

	/** Surface water where it was already raining when the player came, osds.Weather.RainSoaked (estimate: about 6 minutes of rain). */
	static constexpr float SoakedStart = 0.85f;

	/**
	 * The share of the wet-road grip loss at surface water w. The road materials are fully dark and damp from w 0.5
	 * (OsdsWorldResources, damp = Wet * 2) and only gather puddles above it, so the grip falls with the same curve:
	 * what looks wet is wet (osds.Physics.WetLikeSeen; estimate, the loss itself stays the surface's own). Off: linear.
	 */
	static float WetGripShare(float Wetness);
	static float WetGripShare(float Wetness, bool bLikeSeen);

	/** Volumetric-cloud coverage for Epic's simple cloud material from a sky cover fraction. */
	static float CloudMaterialCoverage(float CloudCover);
};

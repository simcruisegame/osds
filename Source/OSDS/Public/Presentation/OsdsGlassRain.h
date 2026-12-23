// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UMaterialInterface;
class UMaterialInstanceDynamic;
struct FOsdsWindscreen;

enum class EOsdsWipers : uint8 { Auto, Off, Low, High, Count };

/**
 * Rain on the glass of the car being driven, seen from the driver's seat: drops that land, stand, run by gravity and by
 * the air's push, and wipers that clear their arcs.
 *
 * No texture and no particles: where a drop is follows from numbers the shader works out per pixel. Each small cell of
 * glass catches a drop now and then (its own moment, by a hash), and a drop is there when it landed after the last pass
 * of a blade over that spot. The rain's clock (drops caught per cm2 so far) runs here, on the game thread.
 *
 * It is an overlay on the glass mesh, put on in the seat while the glass is wet and taken off again: no cost in the dry
 * or in the other views (osds.Rain.Glass 0: never).
 */
struct OSDS_API FOsdsGlassRain
{
	/** Rain caught by a square centimetre of windscreen, mm/h over the ground's: the raked glass drives into it. */
	static double CaughtMmPerH(double RainMmPerH, double SpeedMps);
	/** Drops that land on a square centimetre of windscreen each second. */
	static double DropsPerCm2S(double RainMmPerH, double SpeedMps);
	/**
	 * The wipers' beat: seconds from one stroke's start to the next (0: they rest) and how long the stroke there and
	 * back takes. FMVSS 104 (49 CFR 571.104) asks two speeds, one of 45 cycles a minute or more, the lowest of 20 or
	 * more, 15 apart: 45 and 65 here. The pauses in light rain are an estimate.
	 */
	static double WiperPeriodS(EOsdsWipers Mode, double CaughtMmPerH, double& OutStrokeS);
	/** How fast water runs on the windscreen, cm/s, up the glass positive: down by its weight, up by the air above about 80 km/h (estimate). */
	static double RunCmPerS(double SpeedMps);
	/** A blade's way from rest (0) to its far end (1) at a time in the stroke. */
	static double BladeShare(double TimeS, double StrokeS);
	/** Seconds since a blade last passed the place at Share of its sweep; the shader does the same sum. */
	double SinceWipeS(double Share) const;

	void Step(double DeltaS, double RainMmPerH, double SpeedMps, EOsdsWipers Mode);
	/** Drops stand on the glass (until they dry), or a blade still moves. */
	bool IsWet() const { return Wet > 0.0 || StrokeTimeS < StrokeS; }
	void Reset() { *this = FOsdsGlassRain(); }

	/** The material's numbers. */
	void Apply(UMaterialInstanceDynamic& Material, const FOsdsWindscreen& Screen, double EyeYCm, int32 Quality) const;

	/** Drops caught by a cm2 since the glass was dry, and the running count the drops' moments come from. */
	double CaughtSinceDry = 0.0;
	double Caught = 0.0;
	/** Drops per cm2 and second at the last rain, seconds since that rain stopped, and what is left of its drops (1 all, 0 dry). */
	double DropRate = 0.0;
	double SinceRainS = 0.0;
	double Wet = 0.0;
	double RunCm = 0.0;
	double RunSpeed = 0.0;
	/** This stroke and the one before: seconds since each began, and how long each takes. */
	double StrokeTimeS = 1.0e4;
	double StrokeS = 60.0 / 45.0;
	double LastStrokeTimeS = 1.0e4;
	double LastStrokeS = 60.0 / 45.0;
};

namespace OsdsGlassRain
{
	OSDS_API UMaterialInterface* GetMaterial();
	OSDS_API const TCHAR* MaterialPath();
	/** osds.Rain.Glass and osds.Rain.GlassQuality: 0 drops only, 1 with water that runs, 2 with the side windows. */
	OSDS_API bool IsOn();
	OSDS_API int32 Quality();
	/** What the driver chose (osds.Car.Wipers), its words, and the next choice. */
	OSDS_API EOsdsWipers Wipers();
	OSDS_API void SetWipers(EOsdsWipers Mode);
	OSDS_API const TCHAR* WiperWords(EOsdsWipers Mode);
}

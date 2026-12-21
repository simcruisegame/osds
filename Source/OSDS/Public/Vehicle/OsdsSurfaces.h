// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Vehicle/OsdsSurfaceKind.h"

/**
 * What a tyre stands on, in detail: one row of data/physics/surfaces.json per type. The coarse
 * EOsdsSurfaceKind (the family: what the sound, tyre marks and haptics know) stays; this is what the
 * grip, the rolling resistance and the water know. Pure functions, any thread.
 *
 * Grip of a contact = its row's dry peak, times the wet friction-speed curve of its texture (ASTM E1960
 * IFI / PIARC: F(S) = F60 exp((60 - S) / Sp), Sp = 14.2 + 89.7 MPD), times a track's age, its rubber and
 * marbles and the hot-binder loss; a thin strip (paint, crack seal) multiplies the surface under it.
 * The sliding friction has its own ratio and the steeper (locked-wheel) speed curve.
 */
enum class EOsdsSurfaceType : uint8
{
	Unknown = 0,
	DenseAsphalt,
	AgedAsphalt,
	OpenGraded,
	StoneMastic,
	ChipSeal,
	HighFriction,
	ConcreteTined,
	ConcreteGround,
	Sett,
	Paint,
	CrackSeal,
	SteelPlate,
	TrackAsphalt,
	TrackConcrete,
	Kerb,
	PaintedRunoff,
	ArtificialGrass,
	Gravel,
	GravelTrap,
	Grass,
	Dirt,
	Count
};

/** One surface type's numbers (see data/physics/surfaces.json "fields"). */
struct OSDS_API FOsdsSurfaceRow
{
	EOsdsSurfaceKind Family = EOsdsSurfaceKind::Asphalt;
	bool bRelative = false;
	double Dry = 1.0;
	double Slide = 1.0;
	/** Mean profile depth (mm); 0 when the row has no friction-speed curve. */
	double MpdMm = 0.7;
	double Wet60 = 0.7;
	double Crr = 1.0;
	double DragG = 0.0;
	double Temp = 1.0;
	double Albedo = 0.1;
	double Rumble = 0.1;
	double Hiss = 1.0;
	double Film = 1.0;
};

/** The model constants of surfaces.json "model". */
struct OSDS_API FOsdsSurfaceModel
{
	double PeakSpeedScale = 2.5;
	double TrackFresh = 1.05, TrackPerYear = -0.01, TrackFloor = 0.95;
	double HotFromC = 35.0, HotPerC = 0.002;
	double RubberDryGain = 0.04, RubberWetLoss = 0.08, MarblesLoss = 0.25;
	double RubberGreen = 0.3, CarLapsToFull = 200.0, ConcreteBuild = 2.0, ConcreteWipe = 3.0;
	double SunGainC = 28.0, SunWetKeep = 0.3;
	double FilmRainInPerH = 0.25, FilmDrainFt = 26.0, FilmCrossSlope = 0.02, FilmDeepMm = 1.5;
};

/** One wheel's contact, as the sim knows it at a step. */
struct OSDS_API FOsdsSurfaceInput
{
	EOsdsSurfaceType Type = EOsdsSurfaceType::Unknown;
	/** A thin strip under part of the tread (Paint, CrackSeal, SteelPlate) and the share of the tread on it (0-1). */
	EOsdsSurfaceType Strip = EOsdsSurfaceType::Unknown;
	double StripShare = 0.0;
	/** Share of the wet-road loss (FOsdsWeather::WetGripShare: 0 dry, 1 soaked). */
	double WetShare = 0.0;
	/** Vehicle (contact) speed, m/s. */
	double SpeedMps = 0.0;
	/** The surface's temperature (C); below HotFromC nothing changes. */
	double RoadC = 20.0;
	/** Years since a race track was laid (negative: not a track or not known). */
	double TrackAgeYears = -1.0;
	/** Racing-line rubber under the tyre (0-1, the session's level included) and marbles (0-1). */
	double Rubber = 0.0;
	double Marbles = 0.0;
};

/** What the surface does to one tyre. */
struct OSDS_API FOsdsSurfaceGrip
{
	/** Multiplies the tyre's peak friction. */
	double Peak = 1.0;
	/** The surface's sliding friction over its peak, against the car's own (1 = the car's tyre data as measured). */
	double SlideRatio = 1.0;
	/** Multiplies the car's rolling resistance coefficient. */
	double Crr = 1.0;
	/** Ploughing drag of a soft bed (g, along -velocity) for this wheel's share. */
	double DragG = 0.0;
};

namespace OsdsSurfaces
{
	OSDS_API FString DataPath();
	/** Reads surfaces.json text into the table (false and an error when a row or field is bad). */
	OSDS_API bool Parse(const FString& Json, TArray<FOsdsSurfaceRow>& OutRows, FOsdsSurfaceModel& OutModel, FString& OutError);
	/** The table, loaded once from DataPath() (neutral rows, every factor 1, if the file is missing). */
	OSDS_API const FOsdsSurfaceRow& Row(EOsdsSurfaceType Type);
	OSDS_API const FOsdsSurfaceModel& Model();
	OSDS_API bool IsLoaded();

	OSDS_API const TCHAR* Name(EOsdsSurfaceType Type);
	OSDS_API EOsdsSurfaceType FromName(const FString& Name);
	/** The coarse kind of a type (Unknown reads as asphalt's family only through the table). */
	OSDS_API EOsdsSurfaceKind FamilyOf(EOsdsSurfaceType Type);

	/** ASTM E1960 speed constant (km/h) from the mean profile depth (mm). */
	inline double SpeedConstantKmh(double MpdMm) { return 14.2 + 89.7 * MpdMm; }
	/** Wet over dry friction at SpeedKmh on a row (the PIARC curve through Wet60 at 60 km/h, at most 1); bPeak: the
	 *  tyre's peak (a speed constant PeakSpeedScale times longer), else the sliding (locked-wheel) value. */
	OSDS_API double WetRatio(const FOsdsSurfaceRow& Row, double SpeedKmh, bool bPeak);

	/** Everything the surface does to one tyre. */
	OSDS_API FOsdsSurfaceGrip Evaluate(const FOsdsSurfaceInput& In);

	/** A race track's surface grip for its age (years since laid): fresh 1.05, 1 %/year less, floor 0.95 (estimates). */
	OSDS_API double TrackAgeScale(double Years);

	/** The racing-line multiplier on the peak: rubber (0-1) adds grip dry and takes it wet, marbles take it. */
	OSDS_API double RubberScale(double Rubber, double Marbles, double WetShare);

	/** The share of full overhead sun reaching the ground (0-1): the sun's height and the cloud (Kasten and Czeplak 1980). */
	OSDS_API double SunShare(double SunElevationDeg, double CloudCover);
	/** A surface's temperature in the sun (C): the air plus the absorbed sun (SunShare times one minus its albedo), less wet. */
	OSDS_API double RoadTemperatureFromSun(double AirC, double SunShare, double Albedo, double Wetness);
	/** The same from the sun's height and the cloud. */
	OSDS_API double RoadTemperatureC(double AirC, double SunElevationDeg, double CloudCover, double Albedo, double Wetness);

	/** Water film depth (mm) on a surface in rain (Gallaway 1979): its texture, drainage path (ft), rain (in/h) and cross slope. */
	OSDS_API double WaterFilmMm(double MpdMm, double DrainFt, double RainInPerH, double CrossSlope);
	/** The soaked share (0-1) the aquaplaning law sees: the road's wetness with the film the row's texture leaves. */
	OSDS_API double AquaplaneWetness(EOsdsSurfaceType Type, double Wetness, double CrossSlope);

	/** A public road's surface from OpenStreetMap: surface=*, smoothness=*, and highway=* when surface is not mapped. */
	OSDS_API EOsdsSurfaceType FromOsm(const FString& Surface, const FString& Smoothness, const FString& Highway, bool bUnpaved);
}

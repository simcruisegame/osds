// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class AOsdsEnvironment;
class APlayerController;

/**
 * The camera's exposure from the driver's seat with the sun ahead (#286): the two candidate changes, each behind its own
 * switch and off (choosing needs pictures), and what the camera really did, for the log of the matched views
 * (scripts/seat-exposure.ps1). AOsdsEnvironment uses the first two for every view; the switches reach the seat by day only.
 */
namespace OsdsSeatExposure
{
	/** The top of the meter's band, stops over the grey card. Day: 0 night to 1 daylight. SeatStops: osds.Look.SeatCloseStops. */
	OSDS_API float TopStops(float CloseStops, bool bDriverView, float Day, float SeatStops);
	/** The exposure compensation, stops. SeatStops: osds.Look.SeatStops. bSeatZero: osds.Look.SeatBiasZero. */
	OSDS_API float Bias(float Compensation, float DaylightCompensation, bool bDriverView, float Day, float SeatStops, bool bSeatZero);

	/** The switches' values now. */
	OSDS_API float SeatCloseStops();
	OSDS_API bool IsSeatBiasZero();

	/** Degrees between two compass directions, 0 to 180. */
	OSDS_API double AngleBetweenDeg(double A, double B);
	/** The time on this UTC day when the sun, 10 to 55 degrees up, stands nearest to straight ahead of (or behind) this heading. The day itself when it never does. */
	OSDS_API FDateTime SunTime(double LatDeg, double LonDeg, const FDateTime& Day, double HeadingDeg, bool bAhead);

	/** What the renderer last did, read back from the GPU (a few frames old). EV100 as the band counts it. */
	struct FReading
	{
		/** The average the meter read, before the band. */
		double MeteredEv = 0.0;
		/** What the camera is set to, bias left out: inside the band, or still on its way to it. */
		double FinalEv = 0.0;
		double BandLowEv = 0.0, BandHighEv = 0.0, BiasStops = 0.0;
		/** The sun's height, and how far to the side of the view it stands (0 ahead, 180 behind). */
		double SunElevationDeg = 0.0, SunOffViewDeg = 0.0;
		/** The exposure has arrived: within a tenth of a stop of the metered value held to the band. */
		bool IsSettled() const;
	};
	/** Turns the renderer's numbers (exposure scale, average scene luminance) into EV100. False when it has none yet. */
	OSDS_API bool FromRenderer(double ExposureScale, double AverageLuminance, FReading& InOut);
	OSDS_API bool Read(APlayerController* Player, const AOsdsEnvironment& Environment, FReading& Out);
	/** "metered 13.62 final 13.10 band 11.60..13.10 bias 0.45 | sun el 31.0 off view 8.2 ahead | settled". */
	OSDS_API FString Line(const FReading& Reading);
}

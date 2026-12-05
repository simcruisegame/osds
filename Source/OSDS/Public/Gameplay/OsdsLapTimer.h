// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * A race track's start/finish line as a timing gate: the curated start point and racing
 * bearing (data/tracks/tracks.json), the paved half width, and the lap's mapped length.
 */
struct OSDS_API FOsdsLapGate
{
	FString TrackId;
	double OriginLon = 0.0, OriginLat = 0.0;
	/** Racing direction, degrees clockwise from north. */
	double BearingDeg = 0.0;
	/** Half the paved width (m); the line counts this far either side of the start point, plus LineMarginM. */
	double HalfWidthM = 7.0;
	/** The lap's length on the map (m), for the distance rule. */
	double LapLengthM = 0.0;
};

/** One look at the car: where it is, how fast it goes forward, and what happened since the last look. */
struct OSDS_API FOsdsLapSample
{
	/** Game time (s): stops while the game is paused. */
	double TimeS = 0.0;
	double Lon = 0.0, Lat = 0.0;
	/** Speed along the car's nose (m/s), negative backing up. */
	double ForwardSpeedMps = 0.0;
	/** The car is on a racing surface (or within a kerb's width of its edge). */
	bool bOnTrack = true;
	/** The car was moved by the game (back on the road, a new place, a car change). */
	bool bReset = false;
};

enum class EOsdsLapEvent : uint8
{
	None,
	/** The car crossed the line forward with no lap running, or pulled away from a standing start on it: the clock starts. */
	Started,
	/** A lap ended on the line; see LastLapS and bLastValid. */
	Completed,
	/** A backward crossing: the running lap is dropped (no time). */
	Cancelled,
};

/**
 * Lap timing on a race track, pure C++ (no world): the caller feeds samples (each frame or each
 * physics step) and draws what it reads back. The crossing time is interpolated between two
 * samples along the line's normal, so it is good to well under a millisecond at a steady speed
 * whatever the sample rate.
 *
 * A lap counts (bLastValid) only if all of these hold, the rules of a track day's timing:
 *  1. it ends on a forward crossing of the line, within the paved width (plus LineMarginM) of the start point;
 *  2. it started on a forward crossing: a backward crossing drops the running lap (wrong way);
 *  3. the car drove at least MinDistanceFraction of the mapped lap (no short cut across the infield);
 *  4. it took at least LapLengthM / MaxAverageSpeedMps (no jump);
 *  5. the game did not move the car (reset, back on the road);
 *  6. the car spent at most MaxOffTrackS off the racing surface (track limits);
 *  7. it backed up for at most MaxReverseS;
 *  8. no gap between two samples was longer than MaxSampleGapS (a hitch or a lost stream).
 */
class OSDS_API FOsdsLapTimer
{
public:
	static constexpr double LineMarginM = 5.0;          // estimate: a car astride the painted edge line
	static constexpr double MinDistanceFraction = 0.85;  // estimate: inside line round an oval is ~3 % shorter than the mapped centre
	static constexpr double MaxAverageSpeedMps = 100.0;  // 224 mph: above any lap average (Talladega pole record 212.8 mph, 1987)
	static constexpr double MaxOffTrackS = 1.5;          // estimate: a wheel-drop and back, not a cut
	static constexpr double MaxReverseS = 2.0;
	static constexpr double MaxSampleGapS = 0.5;
	/** A car placed on the line, up to this far past it, starts its lap when it pulls away (a standing start). */
	static constexpr double StandingStartM = 8.0;  // estimate: a car length and a half

	void SetGate(const FOsdsLapGate& InGate);
	void Clear();
	bool HasGate() const { return bHasGate; }
	const FOsdsLapGate& GetGate() const { return Gate; }

	EOsdsLapEvent Update(const FOsdsLapSample& Sample);

	bool IsTiming() const { return bTiming; }
	/** The running lap's time at the last sample. */
	double CurrentLapS() const { return bTiming ? LastTimeS - LapStartS : 0.0; }
	/** Why the running lap will not count (empty while it still can). */
	const FString& RunningInvalidReason() const { return InvalidReason; }
	double LastLapS() const { return LastS; }
	bool IsLastValid() const { return bLastValid; }
	const FString& LastInvalidReason() const { return LastReason; }
	/** Best valid lap, 0 when none. */
	double BestLapS() const { return BestS; }
	int32 CompletedLaps() const { return Laps; }
	/** Distance driven in the running lap (m). */
	double LapDistanceM() const { return DistanceM; }

	/** Local metres (east, north) of a point about the gate's origin. */
	FVector2d ToLocal(double Lon, double Lat) const;
	/** "1:23.456" (or "23.456" under a minute). */
	static FString Format(double Seconds);

private:
	void StartLap(double TimeS);
	void Invalidate(const TCHAR* Reason);

	FOsdsLapGate Gate;
	bool bHasGate = false;
	FVector2d Forward = FVector2d(0.0, 1.0);
	double MetresPerDegLon = 0.0, MetresPerDegLat = 0.0;

	bool bHavePrev = false;
	/** Placed on the line (or just past it) and not yet moved: the lap starts when the car pulls away. */
	bool bStandingArmed = false;
	FVector2d StandingM = FVector2d::ZeroVector;
	FVector2d PrevM = FVector2d::ZeroVector;
	double PrevTimeS = 0.0;
	double LastTimeS = 0.0;

	bool bTiming = false;
	double LapStartS = 0.0;
	double DistanceM = 0.0;
	double OffTrackS = 0.0;
	double ReverseS = 0.0;
	FString InvalidReason;

	double LastS = 0.0;
	bool bLastValid = false;
	FString LastReason;
	double BestS = 0.0;
	int32 Laps = 0;
};

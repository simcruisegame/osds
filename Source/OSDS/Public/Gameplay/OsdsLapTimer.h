// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/** A split line across the track (a sector's end): a point on it and the racing direction there. */
struct OSDS_API FOsdsLapSplit
{
	double Lon = 0.0, Lat = 0.0;
	/** Racing direction, degrees clockwise from north. */
	double BearingDeg = 0.0;
};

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
	/** The two split lines that cut the lap in three sectors, in racing order (none: no sectors). */
	TArray<FOsdsLapSplit> Splits;

	/**
	 * A run along a road from one line to another (a famous road), not a lap: the road from the start line to the finish
	 * line as (lon, lat). Empty on a race track. The start line is the origin and bearing above.
	 */
	TArray<FVector2d> Course;
	/** A road's finish line. */
	FOsdsLapSplit Finish;
	bool IsRoad() const { return Course.Num() >= 2; }
};

/** How a finished sector compares (the HUD's colours). */
enum class EOsdsSectorMark : uint8
{
	None,
	/** The fastest this car has driven the sector here (purple). */
	Best,
	/** Faster than the same sector of the reference (best) lap (green). */
	Faster,
	/** Slower than the reference lap's (amber). */
	Slower,
};

/**
 * A lap to race against: its time and where the car was when, every TraceStepM of the lap
 * (local metres east and north of the gate's origin, and seconds since the lap's start).
 */
struct OSDS_API FOsdsLapReference
{
	double LapS = 0.0;
	TArray<FVector3d> Trace;
	bool IsValid() const { return LapS > 0.0 && Trace.Num() >= 2; }
};

/** One look at the car: where it is, how fast it goes forward, and what happened since the last look. */
struct OSDS_API FOsdsLapSample
{
	/** The lap clock's time (s): the count of physics steps times the fixed step (FOsdsLapClock), never the game's time. */
	double TimeS = 0.0;
	double Lon = 0.0, Lat = 0.0;
	/** Speed along the car's nose (m/s), negative backing up. */
	double ForwardSpeedMps = 0.0;
	/** The car is on a racing surface (or within a kerb's width of its edge). */
	bool bOnTrack = true;
	/** The car was moved by the game (back on the road, a new place, a car change). */
	bool bReset = false;
	/** A race is on: other cars tow it and hold it up, so the lap is never a hot lap. */
	bool bRace = false;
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
 * Lap timing on a race track, pure C++ (no world): the caller feeds samples (one for each physics
 * step: FOsdsLapClock) and draws what it reads back. The crossing time is interpolated between two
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
 *  8. no gap between two samples was longer than MaxSampleGapS. The samples are the physics steps, so a long
 *     frame is no gap (the steps it held all arrive after it); a gap is steps that were lost: the game took none
 *     for longer than the physics keeps (UOsdsVehicleMovementComponent::PoseTraceCapacity, 5.7 s).
 *
 * A lap with any part of it in a race is timed and can be valid, but it is never the best lap, never the
 * reference (the ghost) and never a best sector (IsLastRace).
 *
 * On a road (FOsdsLapGate::IsRoad) a run goes from the start line to the finish line, with the same rules but the
 * racing surface's. The road driven the other way is never timed, and a run does not count when the car
 *  9. goes back along the road for more than WrongWayM;
 * 10. gets further than OffRoadM from the road (a short cut, another road).
 * Crossing the start line forward again starts a new run.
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
	/** The lap's trace keeps a point every this many metres driven (a 4 km lap: 2000 points). */
	static constexpr double TraceStepM = 2.0;
	/** While the car is slow the trace also keeps a point this often, if the car moved: else a stop on the way would put the ghost up to TraceStepM off. */
	static constexpr double TraceStepS = 0.1;
	static constexpr double TraceMoveM = 0.05;
	static constexpr double WrongWayM = 50.0;  // estimate: room to turn round after a spin
	static constexpr double OffRoadM = 50.0;   // estimate: the route's line is within some metres of the road, a wide one included
	/** The delta is shown only while the car is within this of the reference lap's path. */
	static constexpr double DeltaReachM = 30.0;  // estimate: a wide line through a corner and the run-off

	void SetGate(const FOsdsLapGate& InGate);
	void Clear();
	bool HasGate() const { return bHasGate; }
	const FOsdsLapGate& GetGate() const { return Gate; }
	/** The gate is a race track's line, not a road's. */
	bool HasTrackGate() const { return bHasGate && !Gate.IsRoad(); }
	bool HasRoadGate() const { return bHasGate && Gate.IsRoad(); }
	/** How far a place is from the timed road (m). */
	double RoadDistanceM(double Lon, double Lat) const;

	EOsdsLapEvent Update(const FOsdsLapSample& Sample);

	bool IsTiming() const { return bTiming; }
	/** The running lap ends with no time (the game put the car on a race's grid): the clock waits for the next crossing. */
	void AbandonLap();
	/** The running lap's time at the last sample. */
	double CurrentLapS() const { return bTiming ? LastTimeS - LapStartS : 0.0; }
	/** Why the running lap will not count (empty while it still can). */
	const FString& RunningInvalidReason() const { return InvalidReason; }
	double LastLapS() const { return LastS; }
	bool IsLastValid() const { return bLastValid; }
	const FString& LastInvalidReason() const { return LastReason; }
	/** Some of the last lap was in a race: not a hot lap. */
	bool IsLastRace() const { return bLastRace; }
	/** Best valid lap, 0 when none. */
	double BestLapS() const { return BestS; }
	int32 CompletedLaps() const { return Laps; }
	/** Distance driven in the running lap (m). */
	double LapDistanceM() const { return DistanceM; }

	/**
	 * The lap to race against (the best lap this car has driven here, from the lap book): the
	 * delta reads against it and the best lap becomes its time. A faster valid lap replaces it.
	 */
	void SetReference(const FOsdsLapReference& Ref);
	const FOsdsLapReference& GetReference() const { return Ref; }
	/** The fastest time this car has driven each sector here (0: none), for the purple mark. */
	void SetBestSectors(const double InBest[3]);
	double BestSectorS(int32 Index) const { return Index >= 0 && Index < 3 ? BestSector[Index] : 0.0; }
	/** Set the split lines (when the first valid lap made them, or the book had them). */
	void SetSplits(const TArray<FOsdsLapSplit>& InSplits);
	bool HasSplits() const { return SplitP.Num() == 2; }
	/** True once after a completed lap made this track's split lines (none were set): the caller stores them. */
	bool ConsumeMadeSplits() { const bool b = bMadeSplits; bMadeSplits = false; return b; }

	/** The running lap's time against the reference at the same place (s, + is slower); false without one. */
	bool GetDeltaS(double& OutDeltaS) const { OutDeltaS = DeltaS; return bHasDelta; }
	/** Sectors finished in the running lap (0-3; the third ends with the lap). */
	int32 SectorsDone() const { return bTiming ? RunSectorsDone : 0; }
	/** A finished sector's time in the running lap (0: not yet). */
	double SectorS(int32 Index) const { return Index >= 0 && Index < 3 ? RunSector[Index] : 0.0; }
	EOsdsSectorMark SectorMark(int32 Index) const { return Index >= 0 && Index < 3 ? RunMark[Index] : EOsdsSectorMark::None; }
	/** The last completed lap's sectors (all three, or zeros when a split was missed) and their marks. */
	double LastSectorS(int32 Index) const { return Index >= 0 && Index < 3 ? LastSector[Index] : 0.0; }
	EOsdsSectorMark LastSectorMark(int32 Index) const { return Index >= 0 && Index < 3 ? LastMark[Index] : EOsdsSectorMark::None; }
	/** The last completed lap's trace (as FOsdsLapReference::Trace). */
	const TArray<FVector3d>& LastTrace() const { return LastLapTrace; }
	/** The reference's time at each split (s from the lap's start; 0 unknown). */
	double ReferenceSplitS(int32 Index) const { return Index >= 0 && Index < 2 ? RefSplit[Index] : 0.0; }

	/** Local metres (east, north) of a point about the gate's origin. */
	FVector2d ToLocal(double Lon, double Lat) const;
	/** The inverse: (lon, lat) of local metres. */
	FVector2d ToLonLat(const FVector2d& LocalM) const;
	/**
	 * Where the reference lap was this far into its lap (the ghost): local metres and the heading
	 * (unit, local), interpolated along its path. False without a reference, before its first point
	 * or after it finished.
	 */
	bool ReferenceAt(double LapTimeS, FVector2d& OutM, FVector2d& OutDir) const;
	/** "1:23.456" (or "23.456" under a minute). */
	static FString Format(double Seconds);

private:
	void StartLap(double TimeS, const FVector2d& AtM);
	/** The lap or run ends on its line: its time, whether it counts, its sectors, the new best. */
	void FinishLap(double CrossS, const FVector2d& AtM, double LappedM);
	/** Rules 9 and 10: the car's place along the road. */
	void FollowRoad(const FVector2d& P);
	/** The nearest point of course segments First..Last: distance squared; its segment and its place along the road. */
	double NearestOnCourse(const FVector2d& P, int32 First, int32 Last, int32& OutSeg, double& OutAlongM) const;
	void Invalidate(const TCHAR* Reason);
	void FinishSector(int32 Index, double SectorTimeS);
	void UpdateDelta(const FVector2d& P);
	void MakeSplitsFrom(const TArray<FVector3d>& Trace);
	void ComputeReferenceSplits();
	/** Crossing of a split line between two points: fraction along A-B, or -1. */
	double CrossSplit(int32 Index, const FVector2d& A, const FVector2d& B) const;
	/** The same for a line through LineM across LineDir. */
	double CrossLine(const FVector2d& LineM, const FVector2d& LineDir, const FVector2d& A, const FVector2d& B) const;

	FOsdsLapGate Gate;
	bool bHasGate = false;
	FVector2d Forward = FVector2d(0.0, 1.0);
	/** The ghost's segment of the reference path at the last ReferenceAt (a cursor; times only grow in a lap). */
	mutable int32 GhostSeg = 0;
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
	bool bRaceLap = false;
	FString InvalidReason;

	double LastS = 0.0;
	bool bLastValid = false;
	bool bLastRace = false;
	FString LastReason;
	double BestS = 0.0;
	int32 Laps = 0;

	// Sectors: split lines in local metres, the running lap's sectors and their marks.
	TArray<FVector2d> SplitP, SplitF;
	bool bMadeSplits = false;
	int32 RunSectorsDone = 0;
	double RunSplitAtS[2] = {0.0, 0.0};
	double RunSector[3] = {0.0, 0.0, 0.0};
	EOsdsSectorMark RunMark[3] = {EOsdsSectorMark::None, EOsdsSectorMark::None, EOsdsSectorMark::None};
	double LastSector[3] = {0.0, 0.0, 0.0};
	EOsdsSectorMark LastMark[3] = {EOsdsSectorMark::None, EOsdsSectorMark::None, EOsdsSectorMark::None};
	double BestSector[3] = {0.0, 0.0, 0.0};

	// A road: its course in local metres, the distance along it at each point, its finish line, and where the car is on it.
	TArray<FVector2d> CourseM;
	TArray<double> CourseCumM;
	FVector2d FinishM = FVector2d::ZeroVector, FinishDir = FVector2d(0.0, 1.0);
	int32 CourseSeg = 0;
	double FurthestM = 0.0;

	// The running lap's trace and the reference lap to race against.
	TArray<FVector3d> Trace;
	double TraceDistM = 0.0;
	TArray<FVector3d> LastLapTrace;
	FOsdsLapReference Ref;
	double RefSplit[2] = {0.0, 0.0};
	int32 RefSeg = 0;
	bool bHasDelta = false;
	double DeltaS = 0.0;
};

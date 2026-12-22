// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsLapTimer.h"

/** One car's best at one track: the lap (its time, sectors and path) and the best of each sector. */
struct OSDS_API FOsdsLapRecord
{
	FString TrackId;
	FString CarId;
	/** The car's name when the lap was driven (the Best laps list). */
	FString CarName;
	double LapS = 0.0;
	/** The best lap's sectors (0: unknown, the lap was driven before the track had split lines). */
	double SectorS[3] = {0.0, 0.0, 0.0};
	/** The fastest each sector has been driven, in any valid lap (the purple mark). */
	double BestSectorS[3] = {0.0, 0.0, 0.0};
	/** When the best lap was driven (UTC, ISO 8601). */
	FString Date;
	/** The best lap's path: as FOsdsLapReference::Trace. */
	TArray<FVector3d> Trace;

	FOsdsLapReference ToReference() const;
};

/**
 * The lap book: each car's best lap at each track, keyed track|car, and each track's split
 * lines (made by the first valid lap driven there), in Saved/OSDS/laps.json beside the
 * preferences. Written whole to a temporary file and moved into place. Checks, captures and
 * automation runs keep it in memory only (OsdsPreferences::IsEnabled), so a session still
 * keeps each car's best when the timer's gate changes; OSDS_QA_PREFS_DIR points a check at a
 * folder of its own.
 */
class OSDS_API FOsdsLapBook
{
public:
	/** The game's book, read from disk on first use. */
	static FOsdsLapBook& Get();
	static FString Path();

	const FOsdsLapRecord* Find(const FString& TrackId, const FString& CarId) const;
	/**
	 * A valid lap: kept as the record's lap (with its path and sectors) when it is the car's
	 * first here or faster than the record; each sector best is kept either way. True when the
	 * lap is the new best.
	 */
	bool Keep(const FOsdsLapRecord& Lap);
	/** A start line this far from the saved one (m), or turned this much (degrees), is another line (estimates: under both, the ghost and the sectors still fit). */
	static constexpr double SameLineM = 3.0;
	static constexpr double SameLineDeg = 10.0;
	/**
	 * The track's start line, before its split lines and laps are read. Another line than the one they were
	 * driven from (or none saved with them: a book from before 4.3) drops what counts from it: the split lines, and each lap's
	 * sectors and path. A lap's time stays: once round is once round. True when something was dropped.
	 */
	bool SetStartLine(const FOsdsLapGate& Gate);
	/** The track's split lines (two, in racing order), false when none were made yet. */
	bool FindSplits(const FString& TrackId, TArray<FOsdsLapSplit>& Out) const;
	void SetSplits(const FString& TrackId, const TArray<FOsdsLapSplit>& Splits);
	/** Every record, in the order first driven. */
	const TArray<FOsdsLapRecord>& Records() const { return Recs; }

	FString ToJson() const;
	bool FromJson(const FString& Json);
	/** Writes the file (the game's book only, when the preferences are on). */
	void Save() const;

private:
	TArray<FOsdsLapRecord> Recs;
	TMap<FString, TArray<FOsdsLapSplit>> SplitsByTrack;
	/** The start line each track's split lines and laps count from. */
	TMap<FString, FOsdsLapSplit> StartByTrack;
	bool bPersistent = false;
};

// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"

struct OSDS_API FOsdsLogbookCar
{
	FString CarId;
	FString CarName;
	double DistanceM = 0.0;
	double TimeS = 0.0;
};

/** A finished road trip. */
struct OSDS_API FOsdsLogbookTrip
{
	FString From;
	FString To;
	double DistanceM = 0.0;
	double TimeS = 0.0;
	/** When it ended (UTC, ISO 8601). */
	FString Date;
};

/** Where the last drive was when it ended: the start screen's Continue. */
struct OSDS_API FOsdsLastPlace
{
	FString Title;
	/** The race track it was at (data/tracks), else empty. */
	FString TrackId;
	double Lon = 0.0;
	double Lat = 0.0;
	double BearingDeg = 0.0;
};

/**
 * The logbook: how far and how long, in which car, the US states visited and the road trips finished.
 * Saved/OSDS/logbook.json beside laps.json, written to a temporary file and moved into place, at most
 * once every 30 s while driving and on quit. Like the lap book, checks, captures and automation keep
 * it in memory only. A file that cannot be read starts an empty book; the file is kept as
 * logbook.json.old.
 */
class OSDS_API FOsdsLogbook
{
public:
	static constexpr int32 Version = 1;
	static constexpr double SaveEveryS = 30.0;
	/** The newest trips kept in full (TripCount counts them all). */
	static constexpr int32 MaxTrips = 200;

	/** The game's book, read from disk on first use (game thread). */
	static FOsdsLogbook& Get();
	static FString Path();

	void AddDriving(const FString& CarId, const FString& CarName, double DistanceM, double TimeS);
	/** A two-letter state code; true when it is new. */
	bool AddState(const FString& Code);
	void AddTrip(const FOsdsLogbookTrip& Trip);

	/** Noted for the next write when it is a new place (20 m or more from the last one). */
	void SetLastPlace(const FOsdsLastPlace& Place);
	const TOptional<FOsdsLastPlace>& GetLastPlace() const { return LastPlace; }

	double TotalDistanceM() const;
	double TotalTimeS() const;
	/** In the order first driven. */
	const TArray<FOsdsLogbookCar>& Cars() const { return CarList; }
	/** In the order first visited. */
	const TArray<FString>& States() const { return StateList; }
	/** Oldest first. */
	const TArray<FOsdsLogbookTrip>& Trips() const { return TripList; }
	int32 TripCount() const { return NumTrips; }

	FString ToJson() const;
	/** False (and an empty book) for text that is not a logbook this game can read. */
	bool FromJson(const FString& Json);

	/** Something new since the last write, and the last write long enough ago? NowS: any steady clock. */
	bool IsSaveDue(double NowS) const { return bChanged && NowS - LastSaveS >= SaveEveryS; }
	/** While driving: writes on a worker when a save is due. */
	void Tick(double NowS);
	/** On quit: writes now what is not written yet. */
	void Flush();

	/** "1 h 05 min", "12 min". */
	static FString TimeText(double Seconds);

private:
	static bool Write(const FString& Final, const FString& Text);

	TArray<FOsdsLogbookCar> CarList;
	TArray<FString> StateList;
	TArray<FOsdsLogbookTrip> TripList;
	TOptional<FOsdsLastPlace> LastPlace;
	int32 NumTrips = 0;
	bool bPersistent = false;
	bool bChanged = false;
	double LastSaveS = -1.0e9;
	/** The write now on a worker. */
	TFuture<bool> Writing;
};

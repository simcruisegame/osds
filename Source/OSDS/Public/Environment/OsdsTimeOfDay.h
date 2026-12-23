// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class AOsdsEnvironment;

/**
 * What time it is in the drive. By default the clock there reads what the clock of the player's PC
 * reads (8:15 PM on the PC is 8:15 PM in the drive, at any US place), with today's date for the sun,
 * the moon and the season. Settings > Time of day chooses something else. Everything here but the
 * saved choice, MenuStep and MyClockNow is a pure function (OSDS.Environment.TimeOfDay tests).
 *
 * Launch options win: -OsdsUtc= and -OsdsRealTime as before, then -OsdsTime=<mine|place|morning|noon|
 * sunset|night|0..23>. A launch by a script, a film, a robot or a test (IsFixedStart) starts at 10:00
 * local sun time as in 4.3, whatever the PC's clock says.
 */
namespace OsdsTimeOfDay
{
	enum : int32
	{
		/** The clock of the player's PC, kept in step. */
		MyClock,
		/** The real time at the place now, kept in step. */
		PlaceNow,
		/** The rest set the clock at the start of a drive; it runs on from there. */
		Morning, Noon, Sunset, Night,
		/** FirstHour + 0..23: that hour on the place's clock. */
		FirstHour,
		Count = FirstHour + 24,
	};

	/** The saved choice (preference "time_of_day"); MyClock for a new player. */
	OSDS_API int32 Get();
	OSDS_API void Set(int32 Choice);
	/** "My clock", "Place's time now", "Morning", ..., "3 PM". */
	OSDS_API FString Name(int32 Choice);
	/** -OsdsTime='s value; INDEX_NONE for a word it does not know. */
	OSDS_API int32 Parse(const FString& Text);

	/** osds.Time.MyClock: 0 starts a player's drives at 10:00 sun time, in summer unless he chose a season, as 4.3 did. Counts from the next place. */
	OSDS_API bool IsMyClockOn();
	/**
	 * A launch that is not a player's: the editor, an automation test, -unattended, -nullrhi, -ExecCmds, a check's own
	 * preferences folder, or any -Osds option that is not one a player uses. New robots are fixed without being listed.
	 */
	OSDS_API bool IsFixedCommandLine(const TCHAR* CommandLine);
	/** IsFixedCommandLine for this process, or an editor or automation run. */
	OSDS_API bool IsFixedStart();
	/** -OsdsTime='s choice; INDEX_NONE without it, or with a word it does not know. */
	OSDS_API int32 LaunchChoice(const TCHAR* CommandLine);
	/** The time of this run was set at launch (or it is a fixed start): the setting is saved but does not move the clock. */
	OSDS_API bool IsLockedByLaunch(const TCHAR* CommandLine, bool bFixedStart);

	/** The Settings row: the choice the drive runs on, which a launch option may have set, else the saved one. */
	OSDS_API FString RowText(const AOsdsEnvironment* Sky);
	/** The Settings row was pressed: saves the next choice, or the one before (Dir < 0), and starts the drive's clock on it. The message to show. */
	OSDS_API FString MenuStep(int32 Dir, AOsdsEnvironment* Sky, bool bLocked);
	/** Where daylight is, for a player whose drive is dark because the real clock says so; empty otherwise. */
	OSDS_API FString NightHint(int32 Choice, double SunElevationDeg);

	/** A US time zone: its standard time from UTC, and whether its clocks change in summer. */
	struct FZone
	{
		int32 StandardSeconds = 0;
		bool bDaylightSaving = false;
		bool operator==(const FZone& O) const { return StandardSeconds == O.StandardSeconds && bDaylightSaving == O.bDaylightSaving; }
	};
	/** By approximate boundaries, right for nearly every county; elsewhere the nearest 15 degree zone. The live weather's own offset is better. */
	OSDS_API FZone ZoneAt(double LatitudeDeg, double LongitudeDeg);
	/** US daylight time: second Sunday of March 2:00 standard to first Sunday of November 2:00 daylight (since 2007). */
	OSDS_API bool IsDaylightTime(const FDateTime& Utc, const FZone& Zone);
	OSDS_API int32 OffsetSeconds(const FDateTime& Utc, const FZone& Zone);
	OSDS_API FDateTime ToLocal(const FDateTime& Utc, const FZone& Zone);
	/** The instant at which the zone's clocks read Local. The hour that comes twice in November: its first. */
	OSDS_API FDateTime ToUtc(const FDateTime& Local, const FZone& Zone);

	/** The same time of day in the middle of a chosen season's month; Month 0 or the date's own month changes nothing. */
	OSDS_API FDateTime InSeason(const FDateTime& Local, int32 Month);
	/** What the PC's clock reads, in a season's month (0: today). */
	OSDS_API FDateTime MyClockNow(int32 Month);
	/**
	 * Where a set time starts: Morning (10:00 sun time) to Night, or an hour, on Date (the time of day in it is not used).
	 * Sunset is the sun 3 degrees up in the afternoon, or as near as it comes there that day; Night is 22:00 sun time, or
	 * sun midnight where it is still light then (Alaska in June stays light all night: so does the game).
	 */
	OSDS_API FDateTime StartUtc(int32 Choice, double LatitudeDeg, double LongitudeDeg, const FZone& Zone, const FDateTime& Date);
}

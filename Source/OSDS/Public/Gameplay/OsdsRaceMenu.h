// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsPauseMenu.h"

struct FOsdsRaceLength;
struct FOsdsTrack;

/**
 * The race menus' rows and words (#288): the race set-up a player reaches from the start screen, and the results that
 * stay until one of three choices. Pure, so the presses and the words are tested without a world; AOsdsPlayerController
 * puts them up.
 */
namespace OsdsRaceMenu
{
	/** What the rows of the race set-up do. */
	enum class ESetupRow : uint8 { Start, Laps, Track, Cars, Drivers, Length };
	/** Its rows from the top. The start first: from the start screen the grid is Down, A, A. Then the laps, the first thing to
	 *  choose. bLapsFirst false (osds.Race.LapsFirst 0): the rows of 4.3, a share of the full race and one's own laps below the drivers. */
	OSDS_API TArray<ESetupRow> SetupRows(bool bLapsFirst);
	/** Where a row is, or 0. */
	OSDS_API int32 SetupRowAt(bool bLapsFirst, ESetupRow Row);

	struct FSetup
	{
		FString Track, Place;
		int32 Cars = 5, Level = 3, Laps = 20;
		/** The race's length ("20 laps · about 16 min"), the Length row's note and its value. */
		FString RaceValue, LengthNote, LengthValue;
		bool bLapsFirst = true;
	};
	OSDS_API TArray<SOsdsListMenu::FItem> SetupItems(const FSetup& Setup);

	/** The Laps row of every race's menu. Value: OsdsRaceLaps::Text. */
	OSDS_API SOsdsListMenu::FItem LapsItem(const FString& Note, const FString& Value);
	/** The Laps row's note: the full distance and where the stages end. */
	OSDS_API FString LapsNote(const FOsdsRaceLength& Length, int32 Full);
	/** A quick race's rows: start, laps, drivers. */
	enum class EQuickRow : uint8 { Start, Laps, Drivers, Count };
	OSDS_API TArray<SOsdsListMenu::FItem> QuickItems(const FString& StartNote, int32 Level, const FString& LapsNote, const FString& LapsValue);

	/** A season's rows: the next race (or the end of the season), its laps, the drivers, then the season itself. */
	enum class ESeasonRow : uint8 { Race, Laps, Drivers, Restart, Others };
	struct FSeason
	{
		/** "Race 2 of 6", "12 stock cars at Bristol, Tennessee"; empty title: the season is over. */
		FString RaceTitle, RaceNote, LapsNote, LapsValue;
		/** The points table, beside the rows. */
		FString TableTitle, Table;
		int32 Level = 3;
		bool bBegun = false, bOthers = false;
	};
	OSDS_API TArray<ESeasonRow> SeasonRows(const FSeason& Season);
	OSDS_API TArray<SOsdsListMenu::FItem> SeasonItems(const FSeason& Season);

	/** "20 laps · about 16 min", or "45 min" for a race to a time. LapS: a planned lap (s), 0 not known. */
	OSDS_API FString LengthText(const FOsdsRaceLength& Length, double LapS);

	/** A race can start there: a raceway with its line, direction and course in the data (StartRace's own rule). */
	OSDS_API bool CanRaceAt(const FOsdsTrack& Track);
	/** The track the set-up offers: the one the player is at, else the one raced last, else the nearest to the place. Null with no track data. */
	OSDS_API const FOsdsTrack* TrackToOffer(const FString& ChosenId, const FString& LastId, double Lon, double Lat);

	enum class EResultRow : uint8 { Again, Change, FreeDrive, Count };

	/** The player's race at the flag. */
	struct FResult
	{
		/** 1 the winner; the start order counts the same way. */
		int32 Place = 0, Cars = 0, GridPlace = 0;
		double BestLapS = 0.0, FastestLapS = 0.0, PenaltyS = 0.0;
		/** The part of PenaltyS that track limits gave; the rest is race control's. The first three offences add none. */
		double LimitsS = 0.0;
		int32 LapsDown = 0, Level = 3;
		bool bOval = false;
	};
	/** Places won since the grid (negative: lost), 0 when not known. */
	OSDS_API int32 PlacesGained(const FResult& R);
	/** "P3 of 12 · best lap 1:32.418 · 4 places gained". */
	OSDS_API FString Headline(const FResult& R);
	/** One thing to do better next time. */
	OSDS_API FString Tip(const FResult& R);
	/** Opened at this speed, the results pause the world as the pause menu does. Only a car that has all but stopped is held
	 *  on its brakes while the others still finish: full brakes and no steering at speed would put it in the wall. */
	OSDS_API bool PausesAt(double SpeedMps);
	/** Under the results on the drive's screen, until the choices are opened: how to get to them. */
	OSDS_API FString ChoicesHint(bool bPad);
	/** Said once the player goes back to the drive: where the results are now. */
	OSDS_API FString ClosedHint(bool bPad);
	/** The three choices. Table: every car's result, shown beside them. bSeason: the race counted for a season, so the first choice goes on with it. */
	OSDS_API TArray<SOsdsListMenu::FItem> ResultItems(const FString& TrackName, const FString& Table, bool bSeason = false);
}

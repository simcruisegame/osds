// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsQuickRace.h"

/** A season: a few races in one kind of car, against the same numbered cars (data/racing/seasons.json). */
struct OSDS_API FOsdsSeasonPlan
{
	FString Id, Title;
	/** Each race as a quick race, so it brings its track, car, field and laps with it. Its id is "season/<season>/<number from 0>". */
	TArray<FOsdsQuickRace> Races;
};

/** One race of a season as it was driven: the cars in the order they finished ("You", "#7"). */
struct OSDS_API FOsdsSeasonResult
{
	FString TrackId;
	int32 Laps = 0;
	TArray<FString> Order;
};

/** One line of the points table. */
struct OSDS_API FOsdsSeasonRow
{
	FString Name;
	int32 Points = 0;
	/** How often it finished first, second, third ... */
	TArray<int32> Places;
	bool IsPlayer() const;
};

namespace OsdsRaceSeason
{
	/** The player's name in a race's standings (UOsdsRaceSubsystem) and in the table. */
	inline const TCHAR* const PlayerName = TEXT("You");

	/** osds.Race.Season. Off: no Season row on the start screen, and no race counts for one. */
	OSDS_API bool IsOn();

	/** Reads seasons.json's text: false and why when a season in it is not usable. */
	OSDS_API bool Parse(const FString& Json, TArray<FOsdsSeasonPlan>& OutPlans, TArray<int32>& OutPoints, FString* OutError = nullptr);
	/** The repository's seasons and the points for each place, read once. */
	OSDS_API const TArray<FOsdsSeasonPlan>& All();
	OSDS_API const TArray<int32>& Points();
	OSDS_API const FOsdsSeasonPlan* Find(const FString& SeasonId);
	/** The season a quick race id belongs to and which of its races it is; null for any other race. */
	OSDS_API const FOsdsSeasonPlan* PlanOf(const FString& QuickId, int32& OutRace);

	/** The table after these races: the most points first; level on points, the better places first (more wins, then more seconds ...). */
	OSDS_API TArray<FOsdsSeasonRow> Table(const TArray<FOsdsSeasonResult>& Results, const TArray<int32>& Points);
	/** One line a car: "1.  You   27". */
	OSDS_API FString TableText(const TArray<FOsdsSeasonRow>& Rows);
	/** The player's place in the table, 0 with no race run. */
	OSDS_API int32 PlayerPlace(const TArray<FOsdsSeasonRow>& Rows);
}

/**
 * How far the player is in each season: Saved/OSDS/season.json, beside the logbook, on this PC only. The file has the
 * finishing orders; the points are worked out from them each time. Checks, captures and automation keep it in memory
 * only. A file that cannot be read starts an empty book and is kept as season.json.old.
 */
class OSDS_API FOsdsSeasonBook
{
public:
	static constexpr int32 Version = 1;

	/** The game's book, read from disk on first use (game thread). */
	static FOsdsSeasonBook& Get();
	static FString Path();

	/** The races run so far, as far as they are still the season's own races (a game update may change them). */
	TArray<FOsdsSeasonResult> Results(const FOsdsSeasonPlan& Plan) const;
	/** The next race (0 the first), or the number of races when the season is over. */
	int32 Next(const FOsdsSeasonPlan& Plan) const { return Results(Plan).Num(); }
	/** The result of race Race: the next one, or the one run last (its order can still change while cars finish). True when it changed the book. */
	bool SetResult(const FOsdsSeasonPlan& Plan, int32 Race, const FOsdsSeasonResult& Result);
	/** The season from its first race. */
	void Restart(const FString& SeasonId);
	/** The season the player was in last (empty: none yet). */
	const FString& GetCurrent() const { return Current; }
	void SetCurrent(const FString& SeasonId);

	FString ToJson() const;
	/** False (and an empty book) for text that is not a season book this game can read. */
	bool FromJson(const FString& Json);

private:
	void Save() const;

	FString Current;
	TMap<FString, TArray<FOsdsSeasonResult>> Run;
	/** Only the game's own book is written to disk. */
	bool bPersistent = false;
};

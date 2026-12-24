// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsRaceStart.h"

/**
 * Which series' rules a race runs to, and how long it is: data/racing/series.json (the rules, each with
 * its rulebook section) and data/racing/events.json (the real races at every track, with their sources).
 * The series comes from the class of the player's car; the length is a share of that series' real race at
 * the track (5, 10, 25, 50 or 100 %), or a lap count the driver sets. Pure C++ (no world): the tests drive it.
 */

/** What a rule asks of a driver who breaks it. OSDS has no pit lane yet: a drive-through or stop-and-go is
 *  served as the time it costs (the series' own substitute where it has one, FIA B1.9.7 d). */
enum class EOsdsPenalty : uint8
{
	None,
	/** 5 s added (FIA B1.9.6 a, the lightest). */
	Time5,
	DriveThrough,
	StopGo,
	/** Restart at the tail of the field (NASCAR, under yellow). */
	Tail,
	/** Give the place back (INDYCAR 9.2.2.4 on-track repositioning). */
	GiveBack,
};

enum class EOsdsBlueFlag : uint8
{
	/** Not shown. */
	None,
	/** A faster car is coming: advice (NASCAR and SCCA: blue with a yellow stripe; IMSA). */
	Courtesy,
	/** INDYCAR: advice on an oval, an order on a road or street course (command blue, 7.2.5.1). */
	CommandRoad,
	/** FIA: the lapped car must let the faster car by at the first chance (Appendix H 2.5.5 e). */
	Mandatory,
};

enum class EOsdsDistanceRule : uint8
{
	/** The series' race at this track, in laps. */
	Event,
	/** The series' race at this track, in hours (IMSA). */
	EventTime,
	/** The least whole laps past 305 km (FIA B2.5.2). */
	Fia305,
	/** The track's top race, whatever its series (club racing). */
	Reference,
};

/** One series' race control (data/racing/series.json). Name and Short are the words players see: a plain race style
 *  ("Stock car"), never a series' name; the rulebooks are in Cite. */
struct OSDS_API FOsdsSeriesRules
{
	FString Id, Name, Short, EventSeries, SafetyCarName = TEXT("pace car");
	EOsdsDistanceRule Distance = EOsdsDistanceRule::Reference;
	double FiaDistanceKm = 305.0, FallbackHours = 2.667, FallbackMiles = 0.0;
	bool bStages = false, bStageCaution = false;
	int32 StageBreakMergeLaps = 0;
	TArray<double> FallbackStageSharesOval, FallbackStageSharesRoad;
	bool bFreePass = false, bOvertime = false;
	int32 OvertimeLaps = 2;
	bool bFinishUnderCaution = true;
	/** INDYCAR: a restart in this last share of the race puts the lapped cars at the rear (0 never). */
	double LappedToRearLateShare = 0.0;
	int32 RestartAbreast = 1;
	/** The restart lines up by the running order (NASCAR: lead-lap cars first), not by the order on track. */
	bool bLineupByScore = false;
	bool bChooseRule = false;
	/** A road course's full neutralization is a safety car period (FIA) rather than a full course yellow. */
	bool bSafetyCar = false;
	bool bLocalYellow = false, bVsc = false;
	double VscAfterS = 10.0, VscSpeedShare = 0.65;
	/** The longest a VSC runs before "VSC ENDING" (s, estimate: FIA B5.12 sets no limit). */
	double VscMaxS = 90.0;
	/** Lapped cars overtake the field and the safety car to take their lap back (FIA B5.13.4 c). */
	bool bUnlapUnderCaution = false;
	EOsdsBlueFlag Blue = EOsdsBlueFlag::Courtesy;
	/** The starter's white flag means the last lap (North America); false: it means a slow car (FIA). */
	bool bWhiteFlagLastLap = true;
	EOsdsPenalty CautionPass = EOsdsPenalty::Time5, RestartJump = EOsdsPenalty::Time5, BlueIgnore = EOsdsPenalty::None, LocalYellowPass = EOsdsPenalty::Time5;
	/** The time a drive-through and a stop-and-go add (s); 0: worked out from the track's pit road (estimate). */
	double DriveThroughS = 0.0, StopGoS = 0.0;
	bool bRedClockStops = false;
	TArray<FString> PackDraftingTracks;
	/** Rule name -> its rulebook section (or "(estimate)"). */
	TMap<FString, FString> Cite;
};

/** One real race at a track (data/racing/events.json). */
struct OSDS_API FOsdsRaceEvent
{
	FString Series, Name, Source, StageSource;
	int32 Year = 0;
	int32 Laps = 0;
	double Miles = 0.0, Km = 0.0, Hours = 0.0;
	TArray<int32> StageEnds;
	bool bLastHeld = false;
	bool IsTimed() const { return Hours > 0.0 && Laps <= 0; }
};

/** How long a race is, and where its stages end. */
struct OSDS_API FOsdsRaceLength
{
	/** The share of the real race (0.05 .. 1), or 0 for a lap count the driver set. */
	double Share = 0.1;
	/** Laps of the race (a timed race: 0 until the time is known in laps). */
	int32 Laps = 0;
	/** Laps of the real race it is a share of (0 for a timed race). */
	int32 FullLaps = 0;
	/** A timed race (sports cars): its length (s) and the real race's hours. */
	double TimeLimitS = 0.0, FullHours = 0.0;
	TArray<int32> StageEnds, FullStageEnds;
	bool bStageEstimate = false;
	/** The race of the data it comes from (our own name for it), what its numbers come from, and why that one. */
	FString EventName, Source, Why;
	/** EventName is this kind of car's own race here, not another race or a usual distance: the menu says its name. */
	bool bOwnEvent = false;
	int32 EventYear = 0;
	bool IsTimed() const { return TimeLimitS > 0.0; }
};

namespace OsdsRaceSeries
{
	/** The key of a car class in series.json ("stockcar", "ovalopenwheel", "formula", "sportscar", "road"). */
	OSDS_API const TCHAR* ClassKey(EOsdsRaceCarClass Class);

	/** Reads the two files' text (false and why when they do not parse). Replaces what was loaded. */
	OSDS_API bool Parse(const FString& SeriesJson, const FString& EventsJson, FString* OutError = nullptr);
	/** Loads data/racing once (Parse of the repository's files); true when it is loaded. */
	OSDS_API bool EnsureLoaded();

	/** The rules a car of this class races to (the club rules when nothing is loaded). */
	OSDS_API const FOsdsSeriesRules& RulesFor(EOsdsRaceCarClass Class);
	OSDS_API const FOsdsSeriesRules* Find(const FString& SeriesId);
	/** The real races at a track (empty when it has none). */
	OSDS_API const TArray<FOsdsRaceEvent>& EventsAt(const FString& TrackId);
	/** The length presets (per cent) and the default one. */
	OSDS_API TArray<int32> Presets();
	OSDS_API int32 DefaultPreset();
	OSDS_API const TArray<FString>& ReferenceOrder();

	/**
	 * The length of a race: the series' real race at the track (or the track's top race, or the series'
	 * fallback) times Percent / 100, or CustomLaps when Percent is 0. LapKm is the track's published lap.
	 */
	OSDS_API FOsdsRaceLength Length(const FOsdsSeriesRules& Rules, const TArray<FOsdsRaceEvent>& Events, const TArray<FString>& RefOrder, bool bOval,
		double LapKm, int32 Percent, int32 CustomLaps);

	/** The race's length in the player's words: "10% of the full 200 laps", "The full 12 hours", "Your own 20 laps". No event's name. */
	OSDS_API FString ShownLength(const FOsdsRaceLength& Length);
	/** The Length row's note in the track menu: the race style, the length and where the stages end. */
	OSDS_API FString MenuNote(const FOsdsSeriesRules& Rules, const FOsdsRaceLength& Length);

	/** The least number of whole laps that exceed DistanceKm (FIA B2.5.2). */
	OSDS_API int32 FiaLaps(double DistanceKm, double LapKm);
	/** The stage ends of a race of Laps from the real race's (FullLaps, FullEnds): in proportion, whole laps,
	 *  each at least a lap after the last and before the finish; an end that does not fit is dropped. */
	OSDS_API TArray<int32> ScaleStages(const TArray<int32>& FullEnds, int32 FullLaps, int32 Laps);
	/** NASCAR's "10 laps or fewer left in the stage" for a race of this share (at least 1). */
	OSDS_API int32 ScaledMergeLaps(int32 MergeLaps, double Share);
	/** The share of the full race a length comes to: its preset's, or for laps of one's own Laps / FullLaps (at most 1; 1 when
	 *  the full race has no lap count). */
	OSDS_API double EffectiveShare(const FOsdsRaceLength& Length);
}

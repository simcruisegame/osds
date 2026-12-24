// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "World/OsdsTracks.h"

/**
 * How a race starts, by the kind of track and the kind of car, as the real series do it, and the rule of a
 * rolling start. Pure C++ (no world): UOsdsRaceSubsystem feeds it; the tests drive it directly
 * (OsdsRaceStartTests.cpp). The sources are beside each number in data/racing/series.json.
 */

/** The kind of racing a car is built for: it picks the series whose rules the race runs to. */
enum class EOsdsRaceCarClass : uint8
{
	/** A road car (every Drivable car that is not a race car): club racing rules. */
	Road,
	/** A stock car: NASCAR rules. */
	StockCar,
	/** An oval open-wheel car: INDYCAR rules. */
	OvalOpenWheel,
	/** A formula car: FIA single-seater rules. */
	Formula,
	/** A prototype or GT car: IMSA rules. */
	SportsCar,
};

enum class EOsdsStartType : uint8
{
	/** On the grid, five red lights (FIA Formula 1 Sporting Regulations 2026 B5.7.1). */
	Standing,
	/** Behind the pace car, in rows (INDYCAR Rulebook 2026 7.6). */
	Rolling,
};

/** What the driver chose in the track menu. */
enum class EOsdsStartChoice : uint8
{
	/** What the series does at this kind of track. */
	Series,
	Standing,
	Rolling,
};

/** The start of one race. */
struct OSDS_API FOsdsStartPlan
{
	EOsdsStartType Type = EOsdsStartType::Standing;
	/** Cars abreast in a row of the rolling formation: 2, or 3 at Indianapolis with oval open-wheel cars. */
	int32 Abreast = 2;
	/** The pace car's speed (m/s). */
	double PaceMps = 22.0;
	/** The way the field is led round before the green (m). */
	double PaceDistanceM = 0.0;
	/** The pace car's lights go off, and it draws away to leave the track, this far before the line (m). */
	double LightsOffM = 600.0;
	/** The restart zone: the leader goes between ZoneFromM and ZoneToM before the line (m). */
	double ZoneFromM = 150.0;
	double ZoneToM = 50.0;
	/** Passing is allowed from the green (an oval, INDYCAR 7.7.1.3) or only past the line (a road course, FIA B5.10.9 b). */
	bool bPassAtGreen = true;
};

namespace OsdsRaceStart
{
	/** Pit road speed is 35 to 55 mph by track size (Wikipedia, "Pit stop"), and the pace car laps at it. */
	constexpr double MphToMps = 0.44704;
	/** A short oval is under a mile (estimate: the split NASCAR's pit speeds follow). */
	constexpr double ShortOvalMi = 1.0;
	/** Rows of the formation are this far apart (m): the grid's, FIA B5.1.3 (16 m a row of two staggered cars, 8 m a car). */
	constexpr double RowGapM = 8.0;

	/** The class a car races in, by its data file's id (data/cars). */
	OSDS_API EOsdsRaceCarClass ClassOf(const FString& CarId);

	/** The start the series uses: ovals roll; on a road or street course formula cars stand (FIA), every other class rolls (NASCAR, INDYCAR 7.6, IMSA, SCCA GCR 6.5.3 A). */
	OSDS_API EOsdsStartType SeriesStart(EOsdsTrackKind Kind, EOsdsRaceCarClass Class);

	/**
	 * The plan of a race's start. An oval always rolls, whatever the choice (no series starts an oval from a
	 * stand). LapM is the lap's length; TrackId picks out Indianapolis (three abreast with oval open-wheel cars).
	 */
	OSDS_API FOsdsStartPlan Plan(EOsdsTrackKind Kind, EOsdsRaceCarClass Class, EOsdsStartChoice Choice, double LapM, double LengthMi, const FString& TrackId);

	/**
	 * Where car Index (0 the pole) rides in the formation: metres behind the front row, and its lane
	 * (0 the inside, Abreast - 1 the outside). The pole is on the inside of the front row (INDYCAR 7.6).
	 */
	OSDS_API void FormationSlot(int32 Index, int32 Abreast, double& OutBehindM, int32& OutLane);

	/**
	 * The plan of a restart after a caution: the start's pace and zone, the pace car's lights off as the
	 * leader takes the one-to-go signal at the line (so for the whole last lap), and the field double file
	 * for stock cars and road cars (NASCAR) or single file for oval open-wheel cars (INDYCAR 7.7.1.2).
	 */
	OSDS_API FOsdsStartPlan RestartPlan(const FOsdsStartPlan& Start, EOsdsRaceCarClass Class, double LapM);
}

enum class EOsdsRollPhase : uint8
{
	/** Behind the pace car, its lights on. */
	Pace,
	/** The pace car's lights are off and it has gone: the leader holds pace speed to the zone. */
	LightsOff,
	/** The leader is in the restart zone and may go. */
	Zone,
	Green,
};

enum class EOsdsRollFault : uint8
{
	None,
	/** The leader went before the zone (INDYCAR 7.7.1.3: "rapid acceleration"; IMSA: early acceleration). */
	WentEarly,
	/** The leader slowed the field after the pace car left (INDYCAR 7.7.1.3: holds at least pace speed). */
	TooSlow,
};

/**
 * The rule of a rolling start, as INDYCAR writes it (Rulebook 2026, 7.6 and 7.7.1.3): the pace car's lights
 * go off, the leader holds at least pace speed to the restart zone and accelerates inside it, which is the
 * green; with no move by the end of the zone the green is declared there.
 */
enum class EOsdsCautionPhase : uint8
{
	Green,
	/** A car is stopped: the pace car is out, the field closes up behind it in single file, no passing. */
	Yellow,
	/** The last lap of the caution: the pace car's lights are off, the field doubles up, the restart at the line. */
	OneToGo,
};

/**
 * When a caution comes out on an oval and how long it lasts, counted in the leader's crossings of the line.
 * Laps under caution count towards the race (NASCAR and INDYCAR both), so a caution near the end can end
 * the race under yellow (as INDYCAR does; NASCAR runs overtime, not done here).
 */
class OSDS_API FOsdsCaution
{
public:
	/** Races shorter than this have no cautions: two laps behind the pace car would be most of the race (estimate). */
	static constexpr int32 MinRaceLaps = 5;
	/** Laps behind the pace car before the one-to-go lap (estimate: real cautions run three to six laps, mostly
	 *  for the clean-up and the pit stops, neither of which OSDS has). */
	static constexpr int32 YellowLaps = 1;
	/** A car stopped this long on the track brings out the caution (s, estimate). */
	static constexpr double StoppedS = 3.0;
	/** A car off the track this long counts as off (s, estimate). */
	static constexpr double OffSeenS = 2.0;
	/** Off the track for race control: the car's middle more than this past the edge (m, estimate). Only the place counts: a
	 *  car on its roof on the racing line is on the track, and is never raced past as one parked beside it. */
	static constexpr double OffPastEdgeM = 6.0;
	static bool IsPastEdge(double FromCentreM, double TrackWidthM) { return FMath::Abs(FromCentreM) > 0.5 * TrackWidthM + OffPastEdgeM; }

	/** A new race: cautions only on ovals and only in a race long enough. */
	void Reset(int32 InRaceLaps, bool bOval);
	/** A caution may come out now (the leader on LeaderLaps, 0 the first lap): green, not on the last lap
	 *  (a car stopped there is left to the finish) and the race is on. */
	bool MayCall(int32 LeaderLaps) const;
	/** The caution comes out with the leader on LeaderLaps. */
	void Call(int32 LeaderLaps);
	/** The leader crossed the line and is now on LeaderLaps: the next phase when it is time. Returns true when the phase changed. */
	bool OnLeaderLap(int32 LeaderLaps);
	/** The green of the restart, or the end of the race under caution. */
	void End();

	EOsdsCautionPhase GetPhase() const { return Phase; }
	bool IsOut() const { return Phase != EOsdsCautionPhase::Green; }
	int32 GetCount() const { return Count; }

private:
	EOsdsCautionPhase Phase = EOsdsCautionPhase::Green;
	int32 RaceLaps = 0;
	int32 CalledOnLap = 0;
	int32 Count = 0;
	bool bAllowed = false;
};

class OSDS_API FOsdsRollingStart
{
public:
	/** Faster than pace by this is going (estimate: a driver holding a speed wanders a few per cent). */
	static constexpr double GoFactor = 1.15;
	/** Slower than pace by this, after the pace car has left, is slowing the field (estimate). */
	static constexpr double SlowFactor = 0.8;
	/** For this long before it is a fault (s, estimate: a lift, not a brake test). */
	static constexpr double SlowForS = 1.0;

	void Reset(const FOsdsStartPlan& InPlan);

	/**
	 * One step: how far the leader has to go to the line (m, on the lap the race starts; large before it)
	 * and the leader's speed. Returns a fault the step it happens (each one once).
	 */
	EOsdsRollFault Update(double LeaderToLineM, double LeaderMps, double DeltaS);

	EOsdsRollPhase GetPhase() const { return Phase; }
	bool IsGreen() const { return Phase == EOsdsRollPhase::Green; }
	/** The pace car's lights are on (it leads the field). */
	bool ArePaceLightsOn() const { return Phase == EOsdsRollPhase::Pace; }

	/**
	 * Whether a car may pass another now: from the green on an oval; on a road course once it is itself past
	 * the line after the green.
	 */
	bool MayPass(bool bCarPastLine) const;

private:
	FOsdsStartPlan StartPlan;
	EOsdsRollPhase Phase = EOsdsRollPhase::Pace;
	double SlowS = 0.0;
	bool bToldEarly = false, bToldSlow = false;
};

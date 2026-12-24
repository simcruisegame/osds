// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsRaceMessages.h"
#include "Gameplay/OsdsRaceSeries.h"

/**
 * Race control: the flags and the officials' calls of one race, by the rules of its series
 * (data/racing/series.json, each rule with its rulebook section). Pure C++ (no world): UOsdsRaceSubsystem
 * tells it where every car is each frame and does what it says (the pace car, the cars' speeds and lanes,
 * the penalties, the messages); the tests (OsdsRaceControlTests.cpp) drive it with cars made up in code.
 *
 * It covers: NASCAR stages, stage-end cautions and the 2026 stage-break rule, the free pass, overtime
 * (green-white-checkered), the choose rule; full course cautions on every kind of track; the FIA safety car
 * (with "lapped cars may now overtake" and "safety car in this lap") and virtual safety car; local yellows;
 * the red flag (stop, line up, resume); blue flags (advice or an order, by series); the black flag served as
 * time where OSDS has no pit lane; the white flag's two meanings; the slippery-surface and mechanical flags;
 * a race to a time (IMSA); the order frozen under a caution; and penalties for passing under yellow, a
 * jumped restart and an ignored blue flag, for every car, not only the player's.
 */

enum class EOsdsFlag : uint8
{
	None,
	Green,
	/** Full course yellow: double yellows at every post, the pace or safety car out. */
	Yellow,
	/** A local yellow at a post: slow, no passing until past the hazard. */
	LocalYellow,
	/** Waved double yellows at a post (FIA Appendix H 2.5.5 b): slow right down, be ready to stop. */
	DoubleYellow,
	/** Virtual safety car (FIA B5.12): a board and yellow flags. */
	Vsc,
	/** The safety car's board, "SC" (FIA B5.13). */
	SafetyCar,
	Red,
	/** The starter's white flag: the last lap (North America). */
	White,
	/** A marshal's white flag: a slow car ahead (FIA Appendix H 2.5.5 f, INDYCAR 7.2.6.2, GCR 6.1.1 E). */
	WhiteSlow,
	Chequered,
	/** A stage's end: the green and white checkered flag (NASCAR). */
	StageEnd,
	/** Blue: let the faster car by (an order: FIA, INDYCAR road and street courses). */
	Blue,
	/** Blue with a yellow stripe: a faster car is coming (advice: NASCAR, SCCA, IMSA). */
	BlueCourtesy,
	/** Black with the car's number: a penalty to serve. */
	Black,
	/** Black with an orange disc: a mechanical problem, come in (GCR 6.1.1 G, FIA Appendix H 2.4.4 c). */
	BlackOrange,
	/** Black and white: a warning for unsporting behaviour or track limits. */
	BlackWhite,
	/** Yellow with red stripes: oil, water or debris, a slippery surface (FIA Appendix H 2.5.5 d, GCR 6.1.1 D). */
	Surface,
};

/** The whole field neutralised. */
enum class EOsdsNeutral : uint8
{
	None,
	/** A full course caution or a safety car period: a car leads the field. */
	Caution,
	/** The virtual safety car: every car holds a slower pace, no car leads. */
	Vsc,
	/** The race is suspended. */
	Red,
};

enum class EOsdsNeutralStep : uint8
{
	/** The field gathers behind the pace or safety car. */
	Gather,
	/** FIA: "LAPPED CARS MAY NOW OVERTAKE" (B5.13.4 c). */
	Unlap,
	/** The last lap of it: "one to go" (US) or "SAFETY CAR IN THIS LAP" (FIA B5.13.6). */
	LastLap,
	/** "VSC ENDING" (FIA B5.12.5): green in 10 to 15 s. */
	Ending,
	/** Red flag: the field slows and lines up behind the leader to stop at the line. */
	Stopping,
	/** Red flag: stopped in line. */
	Held,
};

/** What race control knows of one car this frame. */
struct OSDS_API FOsdsRcCar
{
	/** Laps crossed (-1 before the line) and metres round this lap. */
	int32 Laps = -1;
	double S = 0.0;
	double SpeedMps = 0.0;
	/** The speed its own plan has here (m/s): a car under a third of it is a slow car (INDYCAR 7.2.6.2). */
	double PlanMps = 0.0;
	bool bPlayer = false;
	bool bFinished = false;
	bool bRetired = false;
	/** Does it call for a neutral (a caution, the VSC)? A stopped car, and one off the track that hardly moves (under the
	 *  2 m/s of the stopped car's own timer). One off the track and driving, a car run wide or a player on the grass, brings
	 *  out no more than the local yellow at the posts before it, where the series has one. */
	bool CallsNeutral() const { return bStopped || (bOff && FMath::Abs(SpeedMps) < 2.0); }
	bool IsInactive() const { return bFinished || bRetired; }
	/** Stopped (or nearly) for longer than a stop takes. */
	bool bStopped = false;
	/** Off the racing surface for a while. */
	bool bOff = false;
	/** Just put back on the track and still slow: a local yellow where the series has them (never a full caution by itself). */
	bool bRejoining = false;
	/** Its rolling start or restart is not yet green for it (a road course: not yet past the line). */
	bool bPassLocked = false;
	FString Name;
};

/** One thing race control did this frame, for the subsystem to carry out. */
struct OSDS_API FOsdsRcEvent
{
	enum class EKind : uint8
	{
		/** A message on the race control board (Car: the car told, -1 every car). */
		Message,
		/** A penalty for Car: AddS seconds added to its race time, or Kind Tail / GiveBack (the lineup has it). */
		Penalty,
		/** Car is given a lap (the free pass, an FIA lapped car under the safety car). */
		LapCredit,
	};
	EKind Kind = EKind::Message;
	int32 Car = -1;
	/** At most FOsdsRaceMessages::MaxLetters; "{car}" stands for the car to follow (the subsystem knows its colour). */
	FString Text;
	EOsdsRaceMessage Say = EOsdsRaceMessage::News;
	EOsdsFlag Flag = EOsdsFlag::None;
	EOsdsPenalty Penalty = EOsdsPenalty::None;
	double AddS = 0.0;
	float Seconds = 4.f;
	/** True for this long only (FOsdsRaceMessages::Add); 0: no limit of its own. */
	float ExpireS = 0.f;
};

/** Where a car rides in the line behind the pace or safety car. */
struct OSDS_API FOsdsRcSlot
{
	int32 Car = INDEX_NONE;
	/** Metres behind the first car of the line. */
	double BehindM = 0.0;
	/** 0 the inside lane, 1 the outside (two abreast). */
	int32 Lane = 0;
};

/** A local yellow: a stretch of the lap where no car may pass. */
struct OSDS_API FOsdsRcZone
{
	double FromS = 0.0, ToS = 0.0;
	bool bDouble = false;
	/** The car that brought it out. */
	int32 Car = INDEX_NONE;
	double OpenedS = 0.0, ClearedS = -1.0;
};

class OSDS_API FOsdsRaceControl
{
public:
	/** A caution lasts this many laps behind the pace car before the one-to-go lap (estimate: real ones run three
	 *  to six, mostly for clean-up and pit stops, neither of which OSDS has). */
	static constexpr int32 YellowLaps = 1;
	/** Races shorter than this have no full course cautions (estimate: two laps behind the pace car would be most of it). */
	static constexpr int32 MinCautionLaps = 5;
	/** A local yellow runs from this far before the hazard to this far past it (m, estimate: the flag post before it to the green after). */
	static constexpr double ZoneBeforeM = 250.0;
	static constexpr double ZoneAfterM = 100.0;
	/** A local yellow becomes a full course one when its car stays stopped this long (s, estimate). */
	static constexpr double LocalToFullS = 8.0;
	/** The VSC runs at least this long (s, estimate) and ends 12 s after "VSC ENDING" (FIA B5.12.5: 10 to 15 s). */
	static constexpr double VscMinS = 20.0;
	static constexpr double VscEndingS = 12.0;
	/** Three cars stopped at once is a blocked track: the red flag (estimate). */
	static constexpr int32 RedStoppedCars = 3;
	/** The field holds stopped in line this long under the red (s, estimate: real ones last many minutes). */
	static constexpr double RedHoldS = 20.0;
	/** A car this close behind (s) is about to lap the car ahead: the blue flag (estimate). */
	static constexpr double BlueGapS = 1.2;
	/** A blue flag that is an order, ignored for this long (s, estimate: about three marshal sectors), is a penalty. */
	static constexpr double BlueIgnoreS = 15.0;
	/** A slow car's white flag is shown this far behind it (m, estimate: a marshal sector). */
	static constexpr double SlowFlagM = 300.0;
	/** Two cars this close (m) along the track can pass each other; a pass is counted at half a car length. */
	static constexpr double PassNearM = 60.0;
	static constexpr double PassMarginM = 2.0;
	/** A row of the restart is this far behind the one before (m): the grid's (FIA B5.1.3, 8 m a car). */
	static constexpr double RowGapM = 8.0;
	/** Under the choose rule a driver gives up one row for the lane it likes (estimate); the inside is liked (estimate). */
	static constexpr int32 ChooseRowsGiven = 1;

	/**
	 * A new race: its series' rules and length, an oval or not, the lap (m), the cars in their start order
	 * (car indices, the pole first), and what a drive-through costs here (s: the pit lane OSDS does not have).
	 */
	void Reset(const FOsdsSeriesRules& InRules, const FOsdsRaceLength& InLength, bool bInOval, double InLapM, const TArray<int32>& StartOrder, double InPitLossS);

	/** One frame of the race (after every car's laps and place are up to date). Clock: race time (s). */
	void Update(double Clock, double Dt, const TArray<FOsdsRcCar>& Cars);

	/** Test drives and the tests: bring out a full caution, the safety car, the VSC or the red flag now. */
	void ForceNeutral(EOsdsNeutral Kind, bool bSafetyCar, const TArray<FOsdsRcCar>& Cars, int32 CauseCar = INDEX_NONE);
	/** A penalty from outside race control's own checks (a jumped start); applied at the next Update's events. */
	void PenaliseNow(int32 Car, EOsdsPenalty P, const FString& Why) { Penalise(Car, P, Why, LastCars); }
	/** The track is slippery (rain, oil): the surface flag. */
	void SetSurface(bool bSlippery) { bSurface = bSlippery; }
	/** A car with a mechanical problem (no damage model yet: test drives set it). */
	void SetMechanical(int32 Car, bool bOn);

	/** What happened since the last call. */
	TArray<FOsdsRcEvent> TakeEvents() { return MoveTemp(Events); }

	const FOsdsSeriesRules& GetRules() const { return Rules; }
	const FOsdsRaceLength& GetLength() const { return Length; }
	/** Laps of the race now: overtime adds to them; a timed race sets them when the time is up. */
	int32 GetRaceLaps() const { return RaceLaps; }
	bool IsTimed() const { return Length.IsTimed(); }
	bool IsTimeUp() const { return bTimeUp; }
	double GetTimeLeftS(double Clock) const { return IsTimed() ? FMath::Max(Length.TimeLimitS - Clock, 0.0) : 0.0; }

	EOsdsNeutral GetNeutral() const { return Neutral; }
	EOsdsNeutralStep GetStep() const { return Step; }
	bool IsNeutral() const { return Neutral != EOsdsNeutral::None; }
	/** A pace or safety car leads the field (a caution, or a red flag's line up and resumption). */
	bool IsPaceCarOut() const { return Neutral == EOsdsNeutral::Caution || Neutral == EOsdsNeutral::Red; }
	bool IsSafetyCar() const { return bSafetyCarPeriod; }
	/** The pace car leads with its lights off: the restart (or the race's end) at the line. */
	bool IsLastLap() const { return Step == EOsdsNeutralStep::LastLap; }
	/** The race ends under this caution: no restart. */
	bool EndsUnderCaution() const { return bEndsUnderCaution; }
	/** The green after a caution or a red: the subsystem's restart said go. */
	void Green(double Clock);
	/** Counts. */
	int32 GetCautions() const { return Cautions; }
	int32 GetStage() const { return StageIndex; }
	int32 GetStages() const { return Length.StageEnds.Num() + (Length.StageEnds.Num() > 0 ? 1 : 0); }
	int32 GetStageEnd() const { return Length.StageEnds.IsValidIndex(StageIndex) ? Length.StageEnds[StageIndex] : RaceLaps; }
	bool IsOvertime() const { return OvertimeAttempts > 0; }
	int32 GetOvertimeAttempts() const { return OvertimeAttempts; }
	/** The car given the free pass at this caution (or none). */
	int32 GetFreePass() const { return FreePass; }

	/** The line behind the pace or safety car (or the order the red flag stops them in), the first car first. */
	const TArray<FOsdsRcSlot>& GetLineup() const { return Lineup; }
	int32 GetLineAbreast() const { return LineAbreast; }
	/** The car this one follows in the line: the next one ahead in its lane that is running; none: the pace or safety car. */
	int32 CarToFollow(int32 Car) const;
	/** The order the cars are scored in while the order is frozen (a caution, a red; and a race ended under one), or empty. */
	const TArray<int32>& GetFrozenOrder() const { return FrozenOrder; }
	/** A car in the line that must drop back to its slot (it is ahead of a car that should be ahead of it). */
	bool ShouldDropBack(int32 Car) const { return DropBack.Contains(Car); }
	/** The same, for the cars of its own lane only. Two by two the other lane goes by beside it: with the choose rule every
	 *  second car was told to drop back at each restart, across the lane of the car it let by. */
	bool ShouldDropBackInLane(int32 Car) const { return DropBackInLane.Contains(Car); }

	/** The flag a car sees now (the most important one), for the HUD. */
	EOsdsFlag FlagFor(int32 Car) const;
	/** A car may pass another now (green, not in a local yellow, not before its restart line). */
	bool MayPass(int32 Car) const;
	/** The share of its own plan's speed a car keeps now: a local yellow, the VSC (1 no limit). */
	double SpeedShareFor(int32 Car) const;
	/** The car blue-flagged for (the faster car behind it), or none. */
	int32 BlueFor(int32 Car) const { const int32* B = Blue.Find(Car); return B ? *B : INDEX_NONE; }
	bool IsBlueOrder(int32 Car) const;
	const TArray<FOsdsRcZone>& GetZones() const { return Zones; }
	/** Seconds added to a car's race time by its penalties. */
	double PenaltyFor(int32 Car) const { const double* P = Added.Find(Car); return P ? *P : 0.0; }
	/** The last stage's top ten (car indices), for the board. */
	const TArray<int32>& GetStageTop() const { return StageTop; }
	/** Why the race is slowed and when it goes on, in plain words: "#7 has stopped. Green flag in about 2 laps." Empty under green. */
	FString GetNeutralText() const;

	/** The time a black flag penalty adds with no pit lane (FIA B1.9.7 d's sums where the series has them). */
	double PenaltyTimeS(EOsdsPenalty P) const;
	/** The penalty's words for the board. */
	static FString PenaltyText(EOsdsPenalty P, double AddS);
	/** Seconds as shown: "5", or "13.5" where they are not whole, so a penalty and its total always agree. */
	static FString SecondsText(double S);

private:
	double Progress(const FOsdsRcCar& C) const { return C.Laps * LapM + C.S; }
	/** Metres the car B is ahead of A along the track, within half a lap (negative: behind). */
	double Along(const FOsdsRcCar& A, const FOsdsRcCar& B) const;
	int32 LeaderOf(const TArray<FOsdsRcCar>& Cars) const;
	/** The cars from the leader back round the track (each car once). */
	TArray<int32> TrackOrder(const TArray<FOsdsRcCar>& Cars, int32 Leader) const;
	/** The cars by score: laps and distance, the leader first. */
	TArray<int32> ScoreOrder(const TArray<FOsdsRcCar>& Cars) const;
	bool IsLapped(const TArray<FOsdsRcCar>& Cars, int32 Car, int32 Leader) const;

	void Tell(const FString& Text, EOsdsFlag Flag, EOsdsRaceMessage Say, int32 Car = -1, float Seconds = 4.f, float ExpireS = 0.f);
	/** Two abreast: the player's lane at the restart. */
	void TellLane(const TArray<FOsdsRcCar>& Cars);
	/** A penalty for Car; Victim: the car it passed (a place given back). */
	void Penalise(int32 Car, EOsdsPenalty P, const FString& Why, const TArray<FOsdsRcCar>& Cars, int32 Victim = INDEX_NONE);
	/** At a caution's call or a red flag's resumption: does the race end under it, or go to overtime? */
	void ProjectEnd(const TArray<FOsdsRcCar>& Cars, int32 LeaderLaps, int32 LapsToGreen);
	/** The car's slot in the line (its index in Lineup), or INDEX_NONE. */
	int32 SlotOf(int32 Car) const;
	bool InZone(const FOsdsRcCar& C, const FOsdsRcZone& Z) const;
	void CallCaution(const TArray<FOsdsRcCar>& Cars, int32 Leader, int32 Cause, const FString& Why, bool bStageEnd);
	void CallVsc(const TArray<FOsdsRcCar>& Cars, int32 Cause);
	void CallRed(const TArray<FOsdsRcCar>& Cars, int32 Leader);
	void FreezeOrder(const TArray<FOsdsRcCar>& Cars, int32 Leader);
	void EndStage(const TArray<FOsdsRcCar>& Cars, bool bUnderCaution);
	void OnLeaderCrossed(const TArray<FOsdsRcCar>& Cars, int32 Leader);
	/** The line behind the pace car from Order: double file (with the choose rule) or single. */
	void BuildLineup(const TArray<int32>& Order, int32 Abreast, bool bChoose);
	/** Sets the cars out of their slot (they drop back in the outside lane). */
	void UpdateDropBack(const TArray<FOsdsRcCar>& Cars);
	void CheckPasses(const TArray<FOsdsRcCar>& Cars);
	void UpdateZones(double Clock, const TArray<FOsdsRcCar>& Cars);
	void UpdateBlue(double Dt, const TArray<FOsdsRcCar>& Cars);
	void UpdateSlow(const TArray<FOsdsRcCar>& Cars);
	/** The restart order at the one-to-go: the series' moves of free pass, penalised and lapped cars. */
	void FinalLineup(const TArray<FOsdsRcCar>& Cars, int32 Leader);

	FOsdsSeriesRules Rules;
	FOsdsRaceLength Length;
	bool bOval = true;
	double LapM = 1000.0, PitLossS = 20.0;
	int32 RaceLaps = 1;
	bool bCautionsAllowed = false;
	int32 MergeLaps = 0;

	int32 LastLeaderLaps = -2;
	bool bTimeUp = false;

	EOsdsNeutral Neutral = EOsdsNeutral::None;
	EOsdsNeutralStep Step = EOsdsNeutralStep::Gather;
	bool bSafetyCarPeriod = false;
	int32 CalledAtLaps = 0;
	double CalledAtS = 0.0, StepAtS = 0.0, HeldAtS = 0.0;
	int32 CauseCar = INDEX_NONE;
	/** What brought it out, in words ("#7 has stopped"). */
	FString NeutralWhy;
	/** Cars still parked off the track when their VSC reached its time limit or the race went green again: race control has
	 *  seen them there and let the race go on (estimate), so they call nothing more, only a local yellow, until they move on. */
	TSet<int32> SeenParked;
	int32 Cautions = 0;
	bool bEndsUnderCaution = false;
	/** The red flag resumes into a caution's line up. */
	bool bResumeFromRed = false;

	int32 StageIndex = 0;
	TArray<int32> StageTop;
	bool bStageCautionPending = false;

	int32 OvertimeAttempts = 0;
	/** Since the overtime restart, the leader has crossed the overtime line (the start/finish line): the next caution ends the race. */
	bool bOvertimeLineCrossed = false;
	bool bAwaitOvertimeLine = false;

	int32 FreePass = INDEX_NONE;
	TArray<int32> Unlapping;
	TArray<int32> TailCars;
	TArray<int32> FrozenOrder;
	TArray<FOsdsRcSlot> Lineup;
	int32 LineAbreast = 1;
	bool bLineChoose = false;
	TSet<int32> DropBack, DropBackInLane;
	/** The start or last restart's order, for passes before a car's restart line. */
	TArray<int32> RestartOrder;

	/** Each pair (A passed B) already penalised in this neutral period. */
	TSet<uint64> Passed;
	TArray<double> LastAlong;
	TArray<FOsdsRcCar> LastCars;

	TArray<FOsdsRcZone> Zones;
	TMap<int32, int32> Blue;
	TMap<int32, double> BlueHeldS;
	TSet<int32> Slow;
	TSet<int32> SlowFlagged;
	TSet<int32> Mechanical;
	TMap<int32, double> Added;
	TMap<int32, double> BlackUntil;
	double ClockNow = 0.0;
	double StageFlagUntil = -1.0, GreenUntil = -1.0;
	bool bSurface = false;

	TArray<FOsdsRcEvent> Events;
};

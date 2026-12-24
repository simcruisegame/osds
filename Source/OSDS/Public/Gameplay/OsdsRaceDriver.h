// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsRacingLine.h"

/**
 * How well a race car's driver drives: the share of the car's grip and brakes the driver dares to use,
 * how late they brake and how cleanly they hold the line. Five levels, 1 the gentlest. Every level
 * drives the same car through the same physics: a faster level only uses more of what the car has.
 */
struct OSDS_API FOsdsRaceSkill
{
	int32 Level = 3;
	/** Share of the car's cornering grip in the driver's own speed plan. */
	double GripShare = 0.9;
	/** Share of the car's braking. */
	double BrakeShare = 0.88;
	/** Throttle out of a corner: the share of full throttle while the car is still turning hard. */
	double ExitThrottle = 0.8;
	/** How far the driver wanders off the line (m, a slow drift). */
	double WanderM = 0.4;
	/** Seconds of racing alone between two small mistakes (0: never): a little wide in a bend, a moment late on the power. */
	double SlipEveryS = 0.0;

	static FOsdsRaceSkill ForLevel(int32 Level);
	/** The level's name in the menu: Rookie, Amateur, Club, Pro, Ace. */
	static const TCHAR* Name(int32 Level);
};

/** What the driver sees of its own car, in the line's local metres (+X east, +Y north). */
struct OSDS_API FOsdsRaceDriverView
{
	FVector2d PosM = FVector2d::ZeroVector;
	/** Unit heading of the car's nose. */
	FVector2d Forward = FVector2d(1.0, 0.0);
	double SpeedMps = 0.0;
	/** Unit direction the car is travelling (zero when nearly still): differs from Forward in a slide. */
	FVector2d VelocityDir = FVector2d::ZeroVector;
	/** The road's slope under the car along its heading (rad, + uphill). */
	double GradeRad = 0.0;
	/** A wheel is locked or nearly so (its tread at under 0.6 of the road's speed): the driver feels the tyre let go and, without ABS, eases the pedal. */
	bool bWheelLocked = false;
	/** The car nearest ahead on the line: gap (m, nose to tail, < 0 none) and its speed. */
	double LeaderGapM = -1.0;
	double LeaderSpeedMps = 0.0;
	/** Share of the car's drag left in another car's wake (1 clean air): a straight then goes faster than the plan. */
	double DragShare = 1.0;
	/** Share of the car's downforce left there (the less of its two axles'): a car with wings must slow for a fast corner. */
	double DownforceShare = 1.0;
	/** Racing (not behind the pace car): the driver closes right up where nothing ahead needs the brakes. */
	bool bMayDraft = false;
	/** Racing for the place: the driver follows close enough to pass at any speed, not only flat out (osds.Race.PassAnySpeed). */
	bool bFollowClose = false;
	/** (osds.Race.SpinCare) The driver knows a spin: TravelMps is how fast the car really moves, sideways and backwards too
	 *  (SpeedMps is its forward speed alone: near 0 in a broadside slide). */
	bool bSpinCare = false;
	double TravelMps = 0.0;
	/** Cars are coming: a car that must turn round, stands still and waits (4 s at most). */
	bool bTrafficComes = false;
	/** (osds.Race.SafeRejoin) The car's middle is past the paved edge: gentle hands and feet until it is back. */
	bool bOffRoad = false;
	/** (osds.Race.SeeTrouble) Behind a slower car, count only on the braking the road there leaves: its bends, slope and the wake. */
	bool bBrakeByRoad = false;
	/** (osds.Race.PaceLane) In a formation: gentle speeds, and the gap kept to the car ahead (m; < 0: the driver's own). */
	bool bGentle = false;
	double KeepM = -1.0;
	/** (osds.Race.SteadyHands) From the track's centre to as far out as the car's middle may go (m): the driver's wander stays
	 *  inside it, and stops while it holds a lane beside another car. 0: not known, it wanders freely. */
	double EdgeM = 0.0;
	/** (osds.Race.Untangle) Another car is on top of this one or under it: off the power, on the brakes. */
	bool bTangled = false;
	/** (osds.Race.SmallMistakes) Nobody is near and the driver races on its own line: a small mistake may happen. Needs EdgeM. */
	bool bMayErr = false;
};

/** The pedals and the wheel, as a driver sets them: the front wheels' angle (rad, + right; Steer is the
 *  same as a share of the lock), throttle and brake 0..1. */
struct OSDS_API FOsdsRaceDriverControls
{
	double RackRad = 0.0;
	float Steer = 0.f;
	float Throttle = 0.f;
	float Brake = 0.f;
};

/**
 * A path across the track beside the racing line (FOsdsRacePass): from the lane now to the one wanted, inside a share of the
 * track that stays the car's own while another is alongside. In metres left; the line may swing right across that share.
 */
struct OSDS_API FOsdsLanePath
{
	/** Not used: the driver holds its lane beside the line (FOsdsRaceDriver::SetLaneOffsetM). */
	bool bOn = false;
	/** The lane now and the one it moves to, metres left of the line. */
	double LaneM = 0.0, WantM = 0.0;
	/** The car's own share of the track: metres left of the track's centre. */
	double RightM = 0.0, LeftM = 0.0;
	/** How far the car is from its lane now (m, + left of it). */
	double MissM = 0.0;
	/** Above 0: the lane rounds off the track's kinks with all the others (FOsdsRacingLine::LaneShift), never further out than this
	 *  (m from the centre). For a lane of the formation, not for a way round a wreck. */
	double ShiftEdgeM = 0.0;
};

/**
 * A race car's driver: follows the track's racing line (pure pursuit on a look-ahead point, Coulter 1992)
 * at the speed its own plan allows (the line's plan with its skill's share of grip and brakes), braking
 * for each corner so it arrives at the planned speed. Keeps a gap to a slower car ahead. No knowledge of
 * the physics beyond the car's published figures: it drives through the pedals and the wheel only.
 */
class OSDS_API FOsdsRaceDriver
{
public:
	/** The line it follows (kept by the caller, alive as long as the driver), its car, its skill, the
	 *  car's wheelbase and its front wheels' lock (rad). */
	void Init(const FOsdsRacingLine* InLine, const FOsdsLineCar& InCar, const FOsdsRaceSkill& InSkill, double InWheelbaseM, double InMaxSteerRad, uint32 Seed);
	bool IsReady() const { return Line && Line->IsValid() && Plan.Num() == Line->Line.Num(); }

	FOsdsRaceDriverControls Drive(const FOsdsRaceDriverView& View, double DeltaS);

	/** The throttle (0..1) the driven tyres hold in a corner that takes this share of the grip. */
	static double TractionThrottle(const FOsdsLineCar& Car, double GripShare, double SpeedMps, double Lateral);
	/** A car this far ahead (m, < 0 behind): does the driver keep its own lane for it, not go back to the line? Beside
	 *  it yes, and while it still runs up to it within about 2 s: a car back on the line early ran into the one it passed. */
	static bool KeepsOut(double AheadM, double MyMps, double TheirMps);

	/** Distance along the line (m) where the driver last found its car. */
	double GetS() const { return S; }
	/** The speed the driver wants now (m/s): its plan here and the braking for what comes. */
	double GetTargetMps() const { return TargetMps; }
	/**
	 * The speed this car would really go at a point AheadM further on with no car in its way (m/s; 0 before the first Drive):
	 * what the car there is slower than, or not. Its plan and the braking from there on, less how far under the plan its own
	 * throttle leaves it. A car ahead brakes and speeds up first, and every car runs a little under its plan: against the
	 * speed here, or the plan alone, a car just as fast looked slower.
	 */
	double FreeMpsAhead(double AheadM) const;
	/** The gap (m) it keeps to the car ahead when it follows close (FOsdsRaceDriverView::bFollowClose). */
	double FollowGapM(double SpeedMps) const;
	const TArray<double>& GetPlan() const { return Plan; }
	const FOsdsRaceSkill& GetSkill() const { return Skill; }
	/** A sideways shift from the line (m, + left) the race asks for: a car alongside, the grid. */
	void SetLaneOffsetM(double OffsetM) { LaneOffsetM = OffsetM; Path.bOn = false; }
	/** The same with a path across the track: the driver steers along it and slows for its own bends. */
	void SetLanePath(const FOsdsLanePath& InPath) { LaneOffsetM = InPath.LaneM; Path = InPath; }
	/** The fastest the driver may go now (m/s): the pace behind a pace car. Large: no cap. */
	void SetSpeedCapMps(double CapMps) { SpeedCapMps = CapMps; }
	double GetSpeedCapMps() const { return SpeedCapMps; }
	/** The car was moved (put back on the track): look for it on the whole line next time. */
	void ResetHint() { Hint = INDEX_NONE; LastMps = -1.0; bSpun = bTurning = false; TurnWaitS = 0.0; }
	/** The slope of the track along the line at each of its points (rad, + uphill in the racing direction;
	 *  NaN where not yet known), kept by the caller. The driver brakes earlier downhill. */
	void SetGrades(const TArray<double>* InGrades) { Grades = InGrades; }
	/** The track got wetter or drier: a new speed plan for it when that is worth one (a tenth of the wet loss). Whether it made one. */
	bool SetWet(double WetShare, double RoadWater);
	/** Body slip (rad, + the car travelling to the left of its nose) last frame. */
	double GetSlipRad() const { return SlipRad; }
	/** The car is lost and stands on its brakes, or it turns round to face the race's way (FOsdsRaceDriverView::bSpinCare). */
	bool IsSpun() const { return bSpun; }
	bool IsTurningRound() const { return bTurning; }
	/** Small mistakes made so far (FOsdsRaceSkill::SlipEveryS). */
	int32 GetSlips() const { return Slips; }
	/** The share of its healthy braking the driver feels the pedal give (1; less with hot brakes). */
	double GetBrakeFelt() const { return BrakeFelt; }
	/** The understeer it has learned (rad of lock for each m/s^2 of cornering). */
	double GetUndersteer() const { return Understeer; }

private:
	/** Learns the braking the pedal gave since the last call against what healthy brakes give (osds.Race.DriverFeel). */
	void FeelBrakes(const FOsdsRaceDriverView& View, double SpeedMps, double SlipDeg, double DeltaS);
	/** The lane k line points ahead (m left of the line), at the car's speed. */
	double LaneAhead(int32 At, int32 k, double SpeedMps) const;
	/** What FOsdsRacingLine::LaneShift moves a lane at CentreM by, at line point i (m, + left). */
	double ShiftAt(int32 i, double CentreM) const;
	/** The controls of a lost car, or of one facing the wrong way: false when it is neither. TravelMps: over the ground. */
	bool CatchSpin(const FOsdsRaceDriverView& View, int32 At, double TravelMps, double DeltaS, FOsdsRaceDriverControls& Out);
	/** Turns the wheel toward an angle (rad, + right) at the rate of a driver's hands. */
	double TurnWheel(double WantRackRad, double DeltaS);

	const FOsdsRacingLine* Line = nullptr;
	FOsdsLineCar Car;
	FOsdsRaceSkill Skill;
	TArray<double> Plan;
	double WheelbaseM = 2.3;
	double MaxSteerRad = 0.6;
	int32 Hint = INDEX_NONE;
	double S = 0.0;
	double TargetMps = 0.0;
	double LaneOffsetM = 0.0;
	FOsdsLanePath Path;
	// What the last Drive saw of the line ahead, from the car's own point on: the way to each point (m), twice the braking
	// up to it (m^2/s^2) and the plan there (m/s).
	TArray<double> SeenM, SeenBraking, SeenMps;
	TArray<double> PathCurve;
	double SpeedCapMps = 1.0e9;
	double WanderPhase = 0.0;
	double Clock = 0.0;
	double LastRackRad = 0.0;
	// What the driver has felt of the car: its path's curve (1/m, + left), the lock held, and its understeer.
	FVector2d LastDir = FVector2d::ZeroVector;
	double FeltCurve = 0.0, HeldLock = 0.0, Understeer = 0.0;
	double SlipRad = 0.0;
	// A spin: lost, then turning round (to which side: + left), and how long it has waited for a gap.
	bool bSpun = false, bTurning = false;
	double TurnSide = 1.0, TurnWaitS = 0.0;
	// A small mistake: until the next one may come (s), what is left of this one (s), its side (+ left) and how far wide it is now (m, + left).
	FRandomStream SlipDice;
	double SlipInS = 0.0, SlipLeftS = 0.0, SlipSide = 0.0, SlipM = 0.0;
	int32 Slips = 0;
	/** Moves SlipM for one frame; Kappa: the line's bend at the point steered for (1/m, + left). */
	void StepSlip(const FOsdsRaceDriverView& View, double Kappa, double SpeedMps, double DeltaS);
	// The brakes as felt: the speed and the pedal last time, the braking asked and got (m/s^2, smoothed), and their share.
	bool bFeel = false;
	double LastMps = -1.0, LastBrake = 0.0, AskedMps2 = 0.0, GotMps2 = 0.0, BrakeFelt = 1.0;
	// A car without ABS: the share felt in this stop alone (the pedal goes by it), the lowest of the last stops (the braking
	// point goes by it), what the pedal gives up for wheels that locked in this stop, and the seconds off the pedal and since a lock.
	double StopFelt = 1.0, StopLow = 1.0, LockEase = 1.0, OffPedalS = 0.0, SinceLockS = 1.0;
	bool bFeltStop = false, bWasLocked = false;
	const TArray<double>* Grades = nullptr;
};

/**
 * Where across the track a race car goes among the others: out beside a slower car, past it, back to the line, and
 * room for a car alongside. No knowledge of the cars but where they are and how fast they go. All lanes are metres left of
 * the racing line, as FOsdsRaceDriver::SetLaneOffsetM takes them.
 */
struct OSDS_API FOsdsRacePass
{
	/** A car changes lanes at this speed (m/s, estimate). */
	static constexpr double LaneMps = 1.5;

	/** Another car: how far ahead along the line (m, < 0 behind), metres left of the line, and its speed. */
	struct FOther
	{
		double AlongM = 0.0, LateralM = 0.0, SpeedMps = 0.0;
		/** The speed this car would go at that place with no car in its way (FOsdsRaceDriver::FreeMpsAhead); 0: not known, not passed. */
		double MyFreeMps = 0.0;
	};

	/** The car itself. */
	struct FMe
	{
		/** The line's point it is at. */
		int32 At = 0;
		double LateralM = 0.0, SpeedMps = 0.0, LaneM = 0.0;
		/** The gap it keeps to a car ahead (FOsdsRaceDriver). */
		double FollowGapM = 0.0;
		double LengthM = 4.2;
		/** From the track's centre to as far out as a car's middle may go (m). */
		double EdgeM = 5.0;
		bool bMayPass = false;
		/** The lane it must go to (a blue flag, the pace car leaving): it does not choose one. */
		TOptional<double> AskedLaneM;
		/** Look behind as well before going back to the line or pulling out (osds.Race.SafeRejoin). */
		bool bLookBehind = false;
	};

	/**
	 * The lane this frame, moved from Me.LaneM no faster than a car changes lanes. Cars alongside share the track: each keeps
	 * to its own side of the middle between them, however the line swings, until one is clear. OutPath: what the driver needs
	 * to follow it (FOsdsRaceDriver::SetLanePath), on while a car is alongside and until this one is back on the line.
	 */
	static double Lane(const FOsdsRacingLine& Line, const FMe& Me, const TArray<FOther>& Others, double DeltaS, FOsdsLanePath* OutPath = nullptr);
	/** Is a pass one for the place? The two cars' ways driven (laps times the lap and the metres of this one) are under half
	 *  a lap apart; else one laps the other. */
	static bool IsForPlace(double MyWayM, double TheirWayM, double LapM) { return FMath::Abs(MyWayM - TheirWayM) < 0.5 * LapM; }
};

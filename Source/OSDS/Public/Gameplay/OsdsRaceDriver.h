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
	/** The car nearest ahead on the line: gap (m, nose to tail, < 0 none) and its speed. */
	double LeaderGapM = -1.0;
	double LeaderSpeedMps = 0.0;
	/** Share of the car's drag left in another car's wake (1 clean air): a straight then goes faster than the plan. */
	double DragShare = 1.0;
	/** Share of the car's downforce left there (the less of its two axles'): a car with wings must slow for a fast corner. */
	double DownforceShare = 1.0;
	/** Racing (not behind the pace car): the driver closes right up where nothing ahead needs the brakes. */
	bool bMayDraft = false;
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
	const TArray<double>& GetPlan() const { return Plan; }
	const FOsdsRaceSkill& GetSkill() const { return Skill; }
	/** A sideways shift from the line (m, + left) the race asks for: a car alongside, the grid. */
	void SetLaneOffsetM(double OffsetM) { LaneOffsetM = OffsetM; }
	/** The fastest the driver may go now (m/s): the pace behind a pace car. Large: no cap. */
	void SetSpeedCapMps(double CapMps) { SpeedCapMps = CapMps; }
	double GetSpeedCapMps() const { return SpeedCapMps; }
	/** The car was moved (put back on the track): look for it on the whole line next time. */
	void ResetHint() { Hint = INDEX_NONE; }
	/** The slope of the track along the line at each of its points (rad, + uphill in the racing direction;
	 *  NaN where not yet known), kept by the caller. The driver brakes earlier downhill. */
	void SetGrades(const TArray<double>* InGrades) { Grades = InGrades; }
	/** Body slip (rad, + the car travelling to the left of its nose) last frame. */
	double GetSlipRad() const { return SlipRad; }

private:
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
	double SpeedCapMps = 1.0e9;
	double WanderPhase = 0.0;
	double Clock = 0.0;
	double LastRackRad = 0.0;
	// What the driver has felt of the car: its path's curve (1/m, + left), the lock held, and its understeer.
	FVector2d LastDir = FVector2d::ZeroVector;
	double FeltCurve = 0.0, HeldLock = 0.0, Understeer = 0.0;
	double SlipRad = 0.0;
	const TArray<double>* Grades = nullptr;
};

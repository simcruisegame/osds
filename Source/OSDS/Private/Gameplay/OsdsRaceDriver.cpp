// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceDriver.h"

namespace
{
	constexpr double G = 9.80665;
}

FOsdsRaceSkill FOsdsRaceSkill::ForLevel(int32 Level)
{
	// Shares of the car's grip and brakes by level (estimates, to be tuned against the player's laps): a
	// track-day novice uses about three quarters of a car's grip, a quick club racer a little over 90 %.
	// Even the best keep a margin: the line's grip is the steady skidpad figure, and a lap adds cold tyres,
	// crests, bumps and the transient of turning in (the 2026-12-05 Laguna Seca telemetry: cars slid at
	// 0.75 to 0.8 g with the top level planning 0.88 g).
	static const double Grip[5] = { 0.74, 0.80, 0.85, 0.90, 0.94 };
	static const double Brake[5] = { 0.68, 0.76, 0.83, 0.89, 0.93 };
	static const double Exit[5] = { 0.55, 0.65, 0.78, 0.9, 1.0 };
	static const double Wander[5] = { 0.9, 0.7, 0.45, 0.25, 0.1 };
	FOsdsRaceSkill S;
	S.Level = FMath::Clamp(Level, 1, 5);
	const int32 i = S.Level - 1;
	S.GripShare = Grip[i];
	S.BrakeShare = Brake[i];
	S.ExitThrottle = Exit[i];
	S.WanderM = Wander[i];
	return S;
}

const TCHAR* FOsdsRaceSkill::Name(int32 Level)
{
	static const TCHAR* Names[5] = { TEXT("Rookie"), TEXT("Amateur"), TEXT("Club"), TEXT("Pro"), TEXT("Ace") };
	return Names[FMath::Clamp(Level, 1, 5) - 1];
}

void FOsdsRaceDriver::Init(const FOsdsRacingLine* InLine, const FOsdsLineCar& InCar, const FOsdsRaceSkill& InSkill, double InWheelbaseM, double InMaxSteerRad, uint32 Seed)
{
	Line = InLine;
	Car = InCar;
	Skill = InSkill;
	WheelbaseM = FMath::Max(InWheelbaseM, 1.5);
	MaxSteerRad = FMath::Max(InMaxSteerRad, 0.1);
	Hint = INDEX_NONE;
	WanderPhase = (Seed % 1000) * 0.00628;
	Plan.Reset();
	if (!Line || !Line->IsValid()) return;
	// The driver's own plan: the line's, with the share of grip and brakes this driver uses.
	FOsdsLineCar Mine = Car;
	Mine.GripG *= Skill.GripShare;
	Mine.BrakeG *= Skill.BrakeShare;
	Line->PlanSpeed(Mine, Plan);
}

FOsdsRaceDriverControls FOsdsRaceDriver::Drive(const FOsdsRaceDriverView& View, double DeltaS)
{
	FOsdsRaceDriverControls Out;
	if (!IsReady()) return Out;
	Clock += DeltaS;
	const FOsdsRacingLine& L = *Line;
	const int32 N = L.Line.Num();
	const int32 At = L.Nearest(View.PosM, Hint);
	Hint = At;
	S = L.ProjectS(View.PosM, At);
	const double V = FMath::Max(View.SpeedMps, 0.0);

	// Body slip: the angle from the nose to where the car is going (+ going left of the nose). Small in
	// a clean corner; large in a slide.
	const bool bMoving = V > 4.0 && !View.VelocityDir.IsNearlyZero();
	SlipRad = bMoving ? FMath::Atan2(View.Forward ^ View.VelocityDir, View.Forward | View.VelocityDir) : 0.0;
	const double SlipDeg = FMath::Abs(FMath::RadiansToDegrees(SlipRad));

	// Steering: pure pursuit on a point of the line ahead, further at speed, aimed from the way the car is
	// travelling; the front wheels then turn that far from the travel, not from the nose, so in a slide
	// they point where the car should go (the countersteer a driver gives to catch the rear).
	const FVector2d Dir = bMoving ? View.VelocityDir : View.Forward;
	const double Ahead = FMath::Clamp(5.0 + 0.5 * V, 7.0, 35.0);
	const double Wander = Skill.WanderM * FMath::Sin(0.13 * Clock + WanderPhase);
	const double Steps = Ahead / FOsdsRacingLine::StepM;
	const int32 K = FMath::FloorToInt(Steps);
	const double F = Steps - K;
	const int32 Ia = L.Wrap(At + K), Ib = L.Wrap(At + K + 1);
	const FVector2d Side = FMath::Lerp(L.Left[Ia], L.Left[Ib], F).GetSafeNormal();
	const FVector2d Target = FMath::Lerp(L.Line[Ia], L.Line[Ib], F) + Side * (LaneOffsetM + Wander);
	const FVector2d ToTarget = Target - View.PosM;
	const double Dist = FMath::Max(ToTarget.Size(), 1.0);
	const double SinA = (Dir ^ ToTarget) / Dist;  // + target to the left
	const double Delta = FMath::Atan(2.0 * WheelbaseM * SinA / Dist) + SlipRad;
	const double WantRack = FMath::Clamp(-Delta, -MaxSteerRad, MaxSteerRad);
	// The hands turn the wheel at a human rate: lock to lock in about 0.7 s.
	const double MaxStep = DeltaS * MaxSteerRad / 0.35;
	Out.RackRad = LastRackRad + FMath::Clamp(WantRack - LastRackRad, -MaxStep, MaxStep);
	LastRackRad = Out.RackRad;
	Out.Steer = static_cast<float>(Out.RackRad / MaxSteerRad);

	// Speed: the plan here, and no faster than lets the car brake to the plan at every point ahead. The
	// brakes stop the car later downhill and sooner uphill (g sin of the slope); where the slope ahead is not
	// yet known, the one under the car now.
	const double Brake = FMath::Max(Car.BrakeG * Skill.BrakeShare, 0.3) * G;
	auto GradeAt = [&](int32 i)
	{
		const double Gr = Grades && Grades->IsValidIndex(i) ? (*Grades)[i] : TNumericLimits<double>::Max();
		return (Gr == TNumericLimits<double>::Max() || FMath::IsNaN(Gr)) ? View.GradeRad : Gr;
	};
	const double LatG = FMath::Max(Car.GripG * Skill.GripShare, 0.3) * G;
	double Want = Plan[At];
	const double PlanHere = Want;
	const double Horizon = V * V / (2.0 * FMath::Max(Brake - G * 0.2, 0.3 * G)) + 40.0;
	double Energy = 0.0, LastD = 0.0;
	for (int32 k = 1; k * FOsdsRacingLine::StepM <= Horizon && k < N; ++k)
	{
		const int32 j = L.Wrap(At + k);
		const double D = L.Ahead(S, L.S[j]);
		// Inside the friction circle, as the plan brakes: what the corner there leaves of the driver's grip.
		const double Used = FMath::Clamp(Plan[j] * Plan[j] * FMath::Abs(L.Kappa[j]) / LatG, 0.0, 1.0);
		const double Decel = FMath::Max(Brake * FMath::Sqrt(1.0 - Used * Used) + G * FMath::Sin(GradeAt(j)), 0.05 * G);
		Energy += 2.0 * Decel * FMath::Max(D - LastD, 0.0);
		LastD = D;
		Want = FMath::Min(Want, FMath::Sqrt(Plan[j] * Plan[j] + Energy));
	}
	// A slower car ahead: hold a gap of 6 m and 0.6 s, closing on it no faster than the gap allows.
	if (View.LeaderGapM >= 0.0)
	{
		const double Keep = 6.0 + 0.6 * V;
		if (View.LeaderGapM < Keep) Want = FMath::Min(Want, View.LeaderSpeedMps - 0.4 * (Keep - View.LeaderGapM));
		else Want = FMath::Min(Want, FMath::Sqrt(FMath::Square(View.LeaderSpeedMps) + 2.0 * Brake * (View.LeaderGapM - Keep)));
	}
	Want = FMath::Max(Want, 0.0);
	TargetMps = Want;

	const double Err = Want - V;
	// How much of the tyres the corner takes now (0 straight, 1 at the driver's own limit): the rest is
	// what the throttle and the brakes may use (the friction circle).
	const double Lateral = FMath::Clamp(FMath::Abs(L.Kappa[At]) * V * V / LatG, 0.0, 1.0);
	// In a slide (the rear out past about 4 degrees): ease the throttle and let the brakes go, so the
	// tyres can grip again, as a driver does while catching it.
	const double Calm = 1.0 - FMath::Clamp((SlipDeg - 4.0) / 6.0, 0.0, 1.0);
	if (Err > 0.0)
	{
		// On the power: firmly when well under, gently near the target; held back while still turning hard.
		const double Cap = FMath::Lerp(1.0, Skill.ExitThrottle, Lateral) * FMath::Lerp(0.15, 1.0, Calm);
		Out.Throttle = static_cast<float>(FMath::Clamp(0.25 + 0.35 * Err, 0.0, Cap));
	}
	else
	{
		// In a braking zone (a corner ahead sets the speed): the driver's own braking, as planned, from the
		// first metre (the slope is already in the plan), and a little more for any excess; past the
		// plan in a corner, the brakes in proportion to the excess, full at 4 m/s over. Either inside
		// what the corner leaves of the car's own grip (not the driver's plan: a driver who came in too
		// fast still has the margin).
		// A braking zone: the target falls ahead (the plan brakes here), or a corner or a car ahead holds it
		// under the plan.
		const int32 Soon = L.Wrap(At + FMath::CeilToInt(FMath::Max(3.0, 0.5 * V) / FOsdsRacingLine::StepM));
		const bool bBrakeZone = Plan[Soon] < Want - 0.2 || Want < PlanHere - 0.5;
		const double PlanLateral = FMath::Clamp(FMath::Abs(L.Kappa[At]) * Want * Want / LatG, 0.0, 1.0);
		const double Pedal = bBrakeZone ? Skill.BrakeShare * FMath::Sqrt(1.0 - PlanLateral * PlanLateral) * FMath::SmoothStep(0.0, 0.6, -Err) + 0.25 * FMath::Max(-Err - 0.6, 0.0)
			: (Err < -0.6 ? -Err / 4.0 : 0.0);
		const double CarLateral = FMath::Clamp(FMath::Abs(L.Kappa[At]) * V * V / (FMath::Max(Car.GripG, 0.3) * G), 0.0, 1.0);
		const double Cap = FMath::Max(FMath::Sqrt(1.0 - CarLateral * CarLateral), 0.35) * Calm;
		Out.Brake = static_cast<float>(FMath::Clamp(Pedal, 0.0, Cap));
	}
	return Out;
}

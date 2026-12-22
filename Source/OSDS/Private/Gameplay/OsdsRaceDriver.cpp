// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceDriver.h"

#include "HAL/IConsoleManager.h"

namespace
{
	constexpr double G = 9.80665;
	// The most understeer a driver answers with more lock (about 1.4 degrees per g, estimate): past it the
	// front tyres are sliding and more lock does not help. For a car with no tyre data; with it, FOsdsLineCar::MostLock.
	constexpr double MaxUndersteer = 0.0025;

	TAutoConsoleVariable<int32> CVarDriverFeel(TEXT("osds.Race.DriverFeel"), 1,
		TEXT("1: a race driver feels its brakes fade (it presses harder and brakes earlier) and turns in as far as its own front tyres still answer. 0: it trusts the brakes to stay cool, with one lock limit for every car. Read when a driver gets its car."));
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
	Path = FOsdsLanePath();
	SeenM.Reset();
	SeenBraking.Reset();
	SeenMps.Reset();
	LastDir = FVector2d::ZeroVector;
	FeltCurve = HeldLock = Understeer = 0.0;
	LastMps = -1.0;
	LastBrake = AskedMps2 = GotMps2 = 0.0;
	BrakeFelt = StopFelt = StopLow = LockEase = 1.0;
	OffPedalS = 0.0;
	SinceLockS = 1.0;
	bFeltStop = bWasLocked = false;
	bFeel = CVarDriverFeel.GetValueOnAnyThread() != 0 && Car.Grip.IsValid();
	WanderPhase = (Seed % 1000) * 0.00628;
	Plan.Reset();
	if (!Line || !Line->IsValid()) return;
	// The driver's own plan: the line's, with the share of grip and brakes this driver uses.
	FOsdsLineCar Mine = Car;
	Mine.GripG *= Skill.GripShare;
	Mine.BrakeG *= Skill.BrakeShare;
	Line->PlanSpeed(Mine, Plan);
}

double FOsdsRaceDriver::TractionThrottle(const FOsdsLineCar& Car, double GripShare, double SpeedMps, double Lateral)
{
	// About 0.6 of the weight is on the driven rear tyres on the power, and the first gears' push is about the wheel
	// power at 35 m/s (the Formula car: 18 kN; estimates). Never under 0.15: that much only holds the speed.
	// With the car's own data, the driven tyres' own push at this speed, with the downforce on them.
	const double PushN = Car.Grip.IsValid() ? Car.GoHold(SpeedMps, G) * Car.MassKg : 0.6 * Car.GripG * Car.MassKg * G;
	const double HoldN = PushN * GripShare * FMath::Sqrt(FMath::Max(1.0 - Lateral * Lateral, 0.0));
	return FMath::Clamp(HoldN * FMath::Max(SpeedMps, 35.0) / FMath::Max(Car.WheelPowerW, 1.0), 0.15, 1.0);
}

bool FOsdsRaceDriver::KeepsOut(double AheadM, double MyMps, double TheirMps)
{
	return FMath::Abs(AheadM) < 10.0 || (AheadM > 0.0 && AheadM < 10.0 + 2.0 * FMath::Max(MyMps - TheirMps, 0.0));
}

double FOsdsRaceDriver::FollowGapM(double SpeedMps) const
{
	// The best sit 3 m and 0.08 s back, a Rookie the 6 m and 0.6 s of a queue (estimates).
	return FMath::Lerp(6.0 + 0.6 * SpeedMps, 3.0 + 0.08 * SpeedMps, FMath::Clamp((Skill.Level - 1) / 4.0, 0.0, 1.0));
}

double FOsdsRaceDriver::FreeMpsAhead(double AheadM) const
{
	if (!IsReady() || SeenM.IsEmpty() || Hint == INDEX_NONE) return 0.0;
	const double D = FMath::Clamp(AheadM, 0.0, SeenM.Last());
	int32 k = 1;
	while (k < SeenM.Num() - 1 && SeenM[k] < D) ++k;
	double Free = SeenMps[0];
	if (k < SeenM.Num())
	{
		const double T = FMath::Clamp((D - SeenM[k - 1]) / FMath::Max(SeenM[k] - SeenM[k - 1], 1.0e-6), 0.0, 1.0);
		const double Before = FMath::Lerp(SeenBraking[k - 1], SeenBraking[k], T);
		Free = FMath::Lerp(SeenMps[k - 1], SeenMps[k], T);
		for (int32 j = k; j < SeenM.Num(); ++j) Free = FMath::Min(Free, FMath::Sqrt(SeenMps[j] * SeenMps[j] + FMath::Max(SeenBraking[j] - Before, 0.0)));
	}
	// Under power the driver's foot goes down with the speed still missing (Drive: 0.25 and 0.35 for each m/s): the
	// throttle the plan needs there says how far under it the car runs.
	const int32 Here = Line->Wrap(Hint + k - 1), Next = Line->Wrap(Here + 1);
	const double V = Plan[Here], Ds = FMath::Max(FVector2d::Distance(Line->Line[Here], Line->Line[Next]), 0.1);
	const double Need = (Car.MassKg * ((Plan[Next] * Plan[Next] - V * V) / (2.0 * Ds) + 0.015 * G) + 0.6 * Car.DragAreaM2 * V * V) * V / FMath::Max(Car.WheelPowerW, 1.0);
	return FMath::Clamp(Free - FMath::Clamp((Need - 0.25) / 0.35, 0.0, 0.75 / 0.35), 0.0, FMath::Max(SpeedCapMps, 0.0));
}

double FOsdsRaceDriver::LaneAhead(int32 At, int32 k, double SpeedMps) const
{
	if (!Path.bOn) return LaneOffsetM;
	const double Moved = FOsdsRacePass::LaneMps * FMath::Max(k, 0) * FOsdsRacingLine::StepM / FMath::Max(SpeedMps, 8.0);
	const double Off = Line->Offset[Line->Wrap(At + k)];
	return FMath::Clamp(Off + Path.LaneM + FMath::Clamp(Path.WantM - Path.LaneM, -Moved, Moved), Path.RightM, Path.LeftM) - Off;
}

double FOsdsRacePass::Lane(const FOsdsRacingLine& Line, const FMe& Me, const TArray<FOther>& Others, double DeltaS, FOsdsLanePath* OutPath)
{
	// All estimates: beside a car is 2.8 m from its middle (a car's width and a hand), 2.4 m apart is clear of it.
	constexpr double BesideM = 2.8, ClearM = 2.4;
	const double V = Me.SpeedMps, Len = Me.LengthM;
	const double Reach = FMath::Max(14.0, Me.FollowGapM + 6.0);
	auto OffsetAt = [&Line, &Me](int32 k) { return Line.Offset[Line.Wrap(Me.At + k)]; };

	// The car ahead in this car's way, and whether to keep the lane for the cars round it.
	double GapM = -1.0, AheadLateralM = 0.0;
	bool bKeep = false, bSlower = false;
	for (const FOther& O : Others)
	{
		// Slower than this car at the same place by enough to be worth a pass: 1.5 % (0.45 m/s at 30 m/s), at most 1 m/s.
		const bool bSlow = O.SpeedMps < O.MyFreeMps - FMath::Min(1.0, 0.015 * V);
		bKeep |= FOsdsRaceDriver::KeepsOut(O.AlongM, V, O.SpeedMps);
		// Pulled out for a slower car and not yet beside it: stay out, or it goes back behind it and out again.
		bKeep |= O.AlongM > 0.0 && O.AlongM < Reach + Len && bSlow && FMath::Abs(Me.LaneM) > 0.5;
		if (O.AlongM > 0.0 && O.AlongM < 80.0 && FMath::Abs(O.LateralM - Me.LateralM) < ClearM && (GapM < 0.0 || O.AlongM - Len < GapM))
		{
			GapM = FMath::Max(O.AlongM - Len, 0.0);
			AheadLateralM = O.LateralM;
			bSlower = bSlow;
		}
	}

	// Cars alongside, or just behind or ahead and pulled out: the track is split at the middle between the two, half the
	// 2.8 m to each side of it. The line swings from edge to edge through a left-right, and two cars that kept their
	// distance from it met at 2.7 m/s or left the track (Laguna Seca, Lime Rock, COTA: 2026-12-21).
	const double MyCentreM = OffsetAt(0) + Me.LateralM;
	double RightM = -Me.EdgeM, LeftM = Me.EdgeM;
	bool bSplit = false;
	for (const FOther& O : Others)
	{
		const double Points = O.AlongM / FOsdsRacingLine::StepM;
		const int32 k = FMath::FloorToInt32(Points);
		const double TheirCentreM = FMath::Lerp(OffsetAt(k), OffsetAt(k + 1), Points - k) + O.LateralM;
		const double Across = MyCentreM - TheirCentreM, Apart = FMath::Abs(O.AlongM);
		if (Apart >= Len + 2.0 && (Apart >= Len + 6.0 || FMath::Abs(Across) <= 1.8)) continue;
		bSplit = true;
		const double Room = FMath::Max(Me.EdgeM - 0.5 * BesideM, 0.0);
		const double Middle = FMath::Clamp(0.5 * (MyCentreM + TheirCentreM), -Room, Room);
		if (Across >= 0.0) RightM = FMath::Max(RightM, Middle + 0.5 * BesideM);
		else LeftM = FMath::Min(LeftM, Middle - 0.5 * BesideM);
	}
	if (RightM > LeftM) RightM = LeftM = 0.5 * (RightM + LeftM);

	double Want = Me.LaneM;
	if (Me.AskedLaneM.IsSet())
	{
		Want = Me.AskedLaneM.GetValue();
	}
	else if (bSplit)
	{
		Want = 0.0; // as near the line as its own share of the track lets it
	}
	else if (Me.bMayPass && GapM >= 0.0 && GapM < Reach && bSlower)
	{
		// Out beside it, on the side with more room over the next second and a half, the side it is on already first.
		const int32 Far = FMath::FloorToInt32(1.5 * V / FOsdsRacingLine::StepM);
		double Best = TNumericLimits<double>::Lowest();
		for (const double Side : { 1.0, -1.0 })
		{
			const double To = AheadLateralM + Side * BesideM;
			double Room = TNumericLimits<double>::Max();
			for (int32 k = 0; k <= Far; ++k) Room = FMath::Min(Room, Me.EdgeM - Side * (OffsetAt(k) + To));
			if (Room < -0.4) continue;
			// Look before pulling out: the lane must be free beside this car and the one it passes.
			const bool bTaken = Others.ContainsByPredicate([&](const FOther& O)
			{
				return O.AlongM > -Len - 6.0 && O.AlongM < GapM + 2.0 * Len && FMath::Abs(O.LateralM - To) < ClearM;
			});
			if (bTaken) continue;
			const double Score = Room + ((Me.LateralM - AheadLateralM) * Side > 0.5 ? 2.0 : 0.0);
			if (Score > Best) { Best = Score; Want = To; }
		}
	}
	else if (!bKeep)
	{
		Want = 0.0;
	}

	const double Step = LaneMps * DeltaS;
	double LaneM = Me.LaneM + FMath::Clamp(Want - Me.LaneM, -Step, Step);
	LaneM = FMath::Clamp(OffsetAt(0) + LaneM, RightM, LeftM) - OffsetAt(0);
	if (!bSplit)
	{
		// The lanes on the track, from here to where the driver steers for (its look-ahead): the line swings across the track.
		const int32 Look = FMath::FloorToInt32(FMath::Clamp(5.0 + 0.5 * V, 7.0, 35.0) / FOsdsRacingLine::StepM) + 1;
		double MostLeft = TNumericLimits<double>::Max(), MostRight = TNumericLimits<double>::Lowest();
		for (int32 k = 0; k <= Look; ++k)
		{
			MostLeft = FMath::Min(MostLeft, Me.EdgeM - OffsetAt(k));
			MostRight = FMath::Max(MostRight, -Me.EdgeM - OffsetAt(k));
		}
		if (MostRight > MostLeft) MostRight = MostLeft = 0.5 * (MostRight + MostLeft);
		LaneM = FMath::Clamp(LaneM, MostRight, MostLeft);
	}
	if (OutPath)
	{
		// Off after a pass only once the car is back within a metre of the line: until then its way back is a bend of its own.
		OutPath->bOn = bSplit || (Want == 0.0 && FMath::Abs(Me.LateralM) > 1.0);
		OutPath->LaneM = LaneM;
		OutPath->WantM = Want;
		OutPath->RightM = RightM;
		OutPath->LeftM = LeftM;
		OutPath->MissM = Me.LateralM - LaneM;
	}
	return LaneM;
}

void FOsdsRaceDriver::FeelBrakes(const FOsdsRaceDriverView& View, double SpeedMps, double SlipDeg, double DeltaS)
{
	if (LastMps >= 0.0 && DeltaS > 1.0e-4)
	{
		// What slowed the car, less the hill, the air and the rolling: the brakes' part (1.2 kg/m^3 and 0.015, as the plan).
		const double Others = G * FMath::Sin(View.GradeRad) + 0.6 * Car.DragAreaM2 * View.DragShare * SpeedMps * SpeedMps / FMath::Max(Car.MassKg, 1.0) + 0.015 * G;
		// (Bounded wide: a frame may hold no physics step or two, which must average out; a knock from another car must not count for much.)
		// Nothing with the pedal up: the engine's push before a stop read as brakes that gave nothing, and the first press came too hard.
		const double Got = LastBrake > 0.0 ? FMath::Clamp((LastMps - SpeedMps) / DeltaS, -G, 15.0 * G) - Others : 0.0;
		const double Blend = 1.0 - FMath::Exp(-DeltaS / 0.2);
		GotMps2 += Blend * (Got - GotMps2);
		AskedMps2 += Blend * (LastBrake * Car.PedalG * G - AskedMps2);
		// Learned only while braking in earnest, straight enough and with no wheel locked, nor just before: then the shortfall is the brakes'.
		SinceLockS = View.bWheelLocked ? 0.0 : SinceLockS + DeltaS;
		if (AskedMps2 > 0.25 * G && SpeedMps > 10.0 && SlipDeg < 4.0 && SinceLockS > (Car.bAbs ? 0.0 : 0.4))
		{
			const double Share = FMath::Clamp(GotMps2 / AskedMps2, 0.4, 1.0), Learn = 1.0 - FMath::Exp(-DeltaS / 0.2);
			BrakeFelt += Learn * (Share - BrakeFelt);
			StopFelt += Learn * (Share - StopFelt);
			bFeltStop = true;
		}
	}
	if (!Car.bAbs)
	{
		// The disc cools down the next straight and the brakes come back: a pedal still set for the faded disc locked a wheel at
		// the next corner. So the pedal is learned anew in each stop; only the braking point remembers how low the last ones went.
		OffPedalS = LastBrake < 0.02 && !View.bWheelLocked ? OffPedalS + DeltaS : 0.0;
		if (OffPedalS > 0.5)
		{
			if (bFeltStop) StopLow = StopFelt < StopLow ? StopFelt : FMath::Lerp(StopLow, StopFelt, 0.25);
			bFeltStop = false;
			StopFelt = LockEase = 1.0;
		}
		// Each time a wheel locks: 8 % less pedal for the rest of the stop (estimate).
		if (View.bWheelLocked && !bWasLocked) LockEase = FMath::Max(0.92 * LockEase, 0.5);
		bWasLocked = View.bWheelLocked;
	}
	LastMps = SpeedMps;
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

	// Brakes that give less than they did: press harder, and brake earlier where the pedal's end is not enough. With ABS
	// pressing harder costs nothing; without it a shortfall under 7 % may be a tyre close to locking, and is left (estimate).
	const bool bFeelBrakes = bFeel && Car.PedalG > 0.0;
	if (bFeelBrakes) FeelBrakes(View, V, SlipDeg, DeltaS);
	// Felt: the brakes' share for the braking point. Firmer: how much more pedal than healthy brakes need. Even: what the four
	// tyres still give together, as the front discs fade before the rear ones and the rear wheels then lock first (half the
	// fade; estimate); the ABS sees to that by itself.
	double Felt = 1.0, Firmer = 1.0, Even = 1.0;
	if (bFeelBrakes && Car.bAbs)
	{
		Felt = BrakeFelt;
		Firmer = 1.0 / BrakeFelt;
	}
	else if (bFeelBrakes)
	{
		const double Low = FMath::Min(BrakeFelt, StopLow);
		Felt = FMath::Min(Low / 0.93, 1.0);
		Even = 1.0 - 0.5 * (1.0 - Low);
		// Off a locked wheel's brake until it turns again: a sliding tyre holds about 0.8 of its peak.
		Firmer = (View.bWheelLocked ? 0.6 : 1.0) * LockEase / FMath::Min(StopFelt / 0.93, 1.0);
	}
	const double FullPedal = bFeelBrakes ? Felt * Car.PedalG * G : TNumericLimits<double>::Max();
	const double MostUndersteer = bFeel ? Car.MostLock(V) : MaxUndersteer;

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
	const FVector2d Target = FMath::Lerp(L.Line[Ia], L.Line[Ib], F) + Side * (FMath::Lerp(LaneAhead(At, K, V), LaneAhead(At, K + 1, V), F) + Wander);
	const FVector2d ToTarget = Target - View.PosM;
	const double Dist = FMath::Max(ToTarget.Size(), 1.0);
	const double SinA = (Dir ^ ToTarget) / Dist;  // + target to the left
	// At speed a car turns in less than its wheels point (the tyres' slip angles: understeer, K m per (m/s)^2).
	// The driver feels it, so learns it as it goes: the lock it holds against the curve the car really drives.
	// Without it every car drifted 9 m wide into Daytona's wall at 60 m/s (2026-12-15).
	if (bMoving && V > 15.0 && !LastDir.IsNearlyZero() && DeltaS > 1e-4)
	{
		const double Curve = FMath::Atan2(LastDir ^ View.VelocityDir, LastDir | View.VelocityDir) / (V * DeltaS);
		const double Blend = 1.0 - FMath::Exp(-DeltaS / 0.2);
		FeltCurve += Blend * (Curve - FeltCurve);
		HeldLock += Blend * (-LastRackRad - SlipRad - HeldLock);
		if (FMath::Abs(FeltCurve) > 0.0015 && FeltCurve * HeldLock > 0.0 && SlipDeg < 4.0)
		{
			const double Needs = (FMath::Tan(HeldLock) / FeltCurve - WheelbaseM) / (V * V);
			Understeer += (1.0 - FMath::Exp(-DeltaS / 0.5)) * (FMath::Clamp(Needs, 0.0, MostUndersteer) - Understeer);
		}
	}
	LastDir = bMoving ? View.VelocityDir : FVector2d::ZeroVector;
	const double Delta = FMath::Atan(2.0 * (WheelbaseM + FMath::Min(Understeer, MostUndersteer) * V * V) * SinA / Dist) + SlipRad;
	const double WantRack = FMath::Clamp(-Delta, -MaxSteerRad, MaxSteerRad);
	// The hands turn the wheel at a human rate: lock to lock in about 0.7 s.
	const double MaxStep = DeltaS * MaxSteerRad / 0.35;
	Out.RackRad = LastRackRad + FMath::Clamp(WantRack - LastRackRad, -MaxStep, MaxStep);
	LastRackRad = Out.RackRad;
	Out.Steer = static_cast<float>(Out.RackRad / MaxSteerRad);

	// Speed: the plan here, and no faster than lets the car brake to the plan at every point ahead. The
	// brakes stop the car later downhill and sooner uphill (g sin of the slope); where the slope ahead is not
	// yet known, the one under the car now.
	const double Brake = FMath::Min(FMath::Max(Car.BrakeG * Skill.BrakeShare * Even, 0.3) * G, FullPedal);
	auto GradeAt = [&](int32 i)
	{
		const double Gr = Grades && Grades->IsValidIndex(i) ? (*Grades)[i] : TNumericLimits<double>::Max();
		return (Gr == TNumericLimits<double>::Max() || FMath::IsNaN(Gr)) ? View.GradeRad : Gr;
	};
	// The car as this driver uses it (its corners), and the brakes as this driver uses them.
	FOsdsLineCar Mine = Car;
	Mine.GripG = FMath::Max(Car.GripG * Skill.GripShare, 0.3);
	const double Air = FMath::Clamp(View.DownforceShare, 0.2, 1.0);
	auto BrakeAt = [&](int32 i, double Mps)
	{
		return Car.Grip.IsValid() ? FMath::Min(FMath::Max(Skill.BrakeShare * Even * Car.StopHold(Mps * FMath::Sqrt(Air), L.NormalAccel(i, Mps)), 0.3 * G), FullPedal) : Brake * L.NormalAccel(i, Mps) / G;
	};
	// In a tow the same power holds a higher speed (drag power goes with its cube): where the plan is set by the
	// engine and not by a corner, the driver keeps the throttle down past it. No tow helps in a corner.
	const double TowGain = FMath::Pow(FMath::Clamp(View.DragShare, 0.5, 1.0), -1.0 / 3.0);
	auto Towed = [&](int32 i, double PlanMps)
	{
		const double InCorner = FMath::Clamp((L.GripUse(Mine, i, PlanMps * TowGain) - 0.5) / 0.35, 0.0, 1.0);
		// In the wake the wings hold less: the corner's speed goes with the root of what the tyres still hold.
		double Wake = 1.0;
		if (Air < 1.0 && InCorner > 0.0 && Car.Grip.IsValid())
		{
			const double Press = L.NormalAccel(i, PlanMps);
			Wake = FMath::Sqrt(FMath::Clamp(Car.SideHold(PlanMps * FMath::Sqrt(Air), Press) / FMath::Max(Car.SideHold(PlanMps, Press), 1.0e-3), 0.5, 1.0));
		}
		return PlanMps * FMath::Lerp(TowGain, Wake, InCorner);
	};
	// Beside the line in a bend the car drives a tighter curve on the inside, a wider one on the outside: the speed goes
	// with the root of the radius.
	const double Horizon = V * V / (2.0 * FMath::Max(Brake - G * 0.2, 0.3 * G)) + 40.0;
	// On a path of its own across the track, the bends of that path: from where the car is, onto it over 0.8 s (estimate).
	constexpr int32 Back = 4;
	PathCurve.Reset();
	if (Path.bOn)
	{
		const int32 Num = FMath::Min(FMath::CeilToInt32(Horizon / FOsdsRacingLine::StepM) + 4, N - 1) + Back + 1;
		TArray<FVector2d, TInlineAllocator<160>> Way;
		for (int32 q = 0; q < Num; ++q)
		{
			const int32 i = L.Wrap(At + q - Back);
			const double T = FMath::Clamp(FMath::Max(q - Back, 0) * FOsdsRacingLine::StepM / (0.8 * FMath::Max(V, 8.0)), 0.0, 1.0);
			Way.Add(L.Centre[i] + L.Left[i] * (L.Offset[i] + LaneAhead(At, q - Back, V) + Path.MissM * (1.0 - T) * (1.0 - T) * (1.0 + 2.0 * T)));
		}
		TArray<double, TInlineAllocator<160>> Raw;
		Raw.SetNumZeroed(Num);
		for (int32 q = 2; q + 2 < Num; ++q)
		{
			const FVector2d A = Way[q - 2], B = Way[q], C = Way[q + 2];
			const double M = FVector2d::Distance(A, B) * FVector2d::Distance(B, C) * FVector2d::Distance(A, C);
			Raw[q] = M > 1.0e-9 ? 2.0 * ((B - A) ^ (C - A)) / M : 0.0;
		}
		for (int32 q = Back; q + 2 < Num; ++q)
		{
			double Sum = 0.0;
			for (int32 z = -2; z <= 2; ++z) Sum += Raw[FMath::Clamp(q + z, 2, Num - 3)];
			PathCurve.Add(Sum / 5.0);
		}
	}
	// (k: line points ahead of the car.)
	auto InLane = [&](int32 k, int32 i, double Mps)
	{
		if (Path.bOn) return PathCurve.IsValidIndex(k) ? L.CurveSpeed(Mine, i, PathCurve[k], Mps, Air) : Mps;
		return View.bFollowClose ? Mps * FMath::Sqrt(FMath::Clamp(1.0 - LaneOffsetM * L.Kappa[i], 0.5, 1.0)) : Mps;
	};
	const double FreeHere = Towed(At, Plan[At]);
	double Want = InLane(0, At, FreeHere);
	const double PlanHere = Want;
	double Slowest = Want;
	SeenM.Reset();
	SeenBraking.Reset();
	SeenMps.Reset();
	SeenM.Add(0.0);
	SeenBraking.Add(0.0);
	SeenMps.Add(FreeHere);
	double Energy = 0.0, LastD = 0.0;
	for (int32 k = 1; k * FOsdsRacingLine::StepM <= Horizon && k < N; ++k)
	{
		const int32 j = L.Wrap(At + k);
		const double D = L.Ahead(S, L.S[j]);
		// Inside the friction circle, as the plan brakes: what the corner there leaves of the driver's grip.
		const double Used = L.GripUse(Mine, j, Plan[j]);
		// On a banking the tyres carry more than the car's weight: the brakes have that much more.
		const double Decel = FMath::Max(BrakeAt(j, Plan[j]) * FMath::Sqrt(1.0 - Used * Used) + G * FMath::Sin(GradeAt(j)), 0.05 * G);
		Energy += 2.0 * Decel * FMath::Max(D - LastD, 0.0);
		LastD = D;
		const double FreeThere = Towed(j, Plan[j]);
		SeenM.Add(D);
		SeenBraking.Add(Energy);
		SeenMps.Add(FreeThere);
		const double There = InLane(k, j, FreeThere);
		Slowest = FMath::Min(Slowest, There);
		Want = FMath::Min(Want, FMath::Sqrt(There * There + Energy));
	}
	// A slower car ahead: hold a gap of 6 m and 0.6 s, closing on it no faster than the gap allows. Racing flat out with no
	// braking in sight a driver sits in the tow instead: 3 m and 0.08 s (about a car length and a half at 60 m/s; estimate),
	// the gentler drivers further back.
	if (View.LeaderGapM >= 0.0)
	{
		const bool bTuck = View.bMayDraft && V > 35.0 && Slowest > 0.95 * V;
		const double Nerve = FMath::Clamp((Skill.Level - 1) / 4.0, 0.0, 1.0);
		const double Keep = bTuck ? FMath::Lerp(6.0 + 0.25 * V, 3.0 + 0.08 * V, Nerve) : View.bFollowClose ? FollowGapM(V) : 6.0 + 0.6 * V;
		if (View.LeaderGapM < Keep) Want = FMath::Min(Want, View.LeaderSpeedMps - 0.4 * (Keep - View.LeaderGapM));
		else Want = FMath::Min(Want, FMath::Sqrt(FMath::Square(View.LeaderSpeedMps) + 2.0 * Brake * (View.LeaderGapM - Keep)));
	}
	Want = FMath::Clamp(Want, 0.0, FMath::Max(SpeedCapMps, 0.0));
	TargetMps = Want;

	const double Err = Want - V;
	// How much of the tyres the corner takes now (0 straight, 1 at the driver's own limit): the rest is
	// what the throttle and the brakes may use (the friction circle).
	const double Lateral = L.GripUse(Mine, At, V, Air);
	// In a slide (the rear out past about 4 degrees): ease the throttle and let the brakes go, so the
	// tyres can grip again, as a driver does while catching it.
	const double Calm = 1.0 - FMath::Clamp((SlipDeg - 4.0) / 6.0, 0.0, 1.0);
	if (Err > 0.0)
	{
		// On the power: firmly when well under, gently near the target; held back while still turning hard.
		// While turning, no more than the driven tyres still hold: the Formula car's first gear gives about three times
		// that, and its drivers spun in COTA's first hairpin and blocked it (2026-12-20). In a full slide, none at all.
		// With the car's own data that holds on a straight too: a car without traction control spins its wheels there as well.
		const double Held = Car.Grip.IsValid() ? 1.0 : FMath::SmoothStep(0.1, 0.3, Lateral);
		const double Cap = FMath::Min(FMath::Lerp(1.0, Skill.ExitThrottle, Lateral), FMath::Lerp(1.0, TractionThrottle(Car, Skill.GripShare, V, Lateral), Held)) * Calm;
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
		const double PlanLateral = L.GripUse(Mine, At, Want, Air);
		const double Pedal = bBrakeZone ? Skill.BrakeShare * FMath::Sqrt(1.0 - PlanLateral * PlanLateral) * FMath::SmoothStep(0.0, 0.6, -Err) + 0.25 * FMath::Max(-Err - 0.6, 0.0)
			: (Err < -0.6 ? -Err / 4.0 : 0.0);
		const double CarLateral = Car.Grip.IsValid() ? L.GripUse(Car, At, V, Air) : L.GripUse(FMath::Max(Car.GripG, 0.3), At, V);
		const double Cap = FMath::Max(FMath::Sqrt(1.0 - CarLateral * CarLateral), 0.35) * Calm;
		// The pedal is a share of the brakes' torque, the braking above a share of what the tyres hold now: a race car's
		// brakes can lock its wheels at low speed, and at high speed, with the wings' load, they cannot.
		const double PerPedal = Car.Grip.IsValid() && Car.PedalG > 0.0 ? Car.StopHold(V * FMath::Sqrt(Air), L.NormalAccel(At, V)) * Firmer / (Car.PedalG * G) : 1.0;
		Out.Brake = static_cast<float>(FMath::Clamp(FMath::Clamp(Pedal, 0.0, Cap) * PerPedal, 0.0, 1.0));
	}
	LastBrake = Out.Brake;
	return Out;
}

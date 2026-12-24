// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsRaceControl.h"

namespace
{
	uint64 PairKey(int32 A, int32 B) { return (uint64(uint32(A)) << 32) | uint64(uint32(B)); }

	FString CarName(const TArray<FOsdsRcCar>& Cars, int32 i)
	{
		return Cars.IsValidIndex(i) ? (Cars[i].bPlayer ? FString(TEXT("You")) : Cars[i].Name) : FString(TEXT("A car"));
	}

	/** What a car standing where it should not is doing, as a sentence. */
	FString HazardText(const TArray<FOsdsRcCar>& Cars, int32 i)
	{
		const bool bOff = Cars.IsValidIndex(i) && Cars[i].bOff;
		if (Cars.IsValidIndex(i) && Cars[i].bPlayer) return bOff ? TEXT("You are off the track") : TEXT("You have stopped");
		return CarName(Cars, i) + (bOff ? TEXT(" is off the track") : TEXT(" has stopped"));
	}
}

void FOsdsRaceControl::Reset(const FOsdsSeriesRules& InRules, const FOsdsRaceLength& InLength, bool bInOval, double InLapM, const TArray<int32>& StartOrder, double InPitLossS)
{
	*this = FOsdsRaceControl();
	Rules = InRules;
	Length = InLength;
	bOval = bInOval;
	LapM = FMath::Max(InLapM, 1.0);
	PitLossS = FMath::Max(InPitLossS, 0.0);
	// A timed race runs until the time is up; its laps are set then.
	RaceLaps = Length.IsTimed() ? 100000 : FMath::Max(Length.Laps, 1);
	bCautionsAllowed = Length.IsTimed() || RaceLaps >= MinCautionLaps;
	MergeLaps = Rules.bStages ? OsdsRaceSeries::ScaledMergeLaps(Rules.StageBreakMergeLaps, OsdsRaceSeries::EffectiveShare(Length)) : 0;
	RestartOrder = StartOrder;
	BuildLineup(StartOrder, 1, false);
}

double FOsdsRaceControl::Along(const FOsdsRcCar& A, const FOsdsRcCar& B) const
{
	double D = FMath::Fmod(B.S - A.S, LapM);
	if (D < 0.0) D += LapM;
	return D > 0.5 * LapM ? D - LapM : D;
}

int32 FOsdsRaceControl::LeaderOf(const TArray<FOsdsRcCar>& Cars) const
{
	int32 Best = INDEX_NONE;
	for (int32 i = 0; i < Cars.Num(); ++i)
	{
		if (Cars[i].bRetired) continue;
		if (Best == INDEX_NONE || Progress(Cars[i]) > Progress(Cars[Best])) Best = i;
	}
	return Best;
}

TArray<int32> FOsdsRaceControl::TrackOrder(const TArray<FOsdsRcCar>& Cars, int32 Leader) const
{
	TArray<int32> Order;
	for (int32 i = 0; i < Cars.Num(); ++i) if (!Cars[i].bRetired) Order.Add(i);
	if (!Cars.IsValidIndex(Leader)) return Order;
	auto Behind = [&](int32 i)
	{
		if (i == Leader) return -1.0;
		double D = FMath::Fmod(Cars[Leader].S - Cars[i].S, LapM);
		return D < 0.0 ? D + LapM : D;
	};
	Order.StableSort([&](int32 A, int32 B) { return Behind(A) < Behind(B); });
	return Order;
}

TArray<int32> FOsdsRaceControl::ScoreOrder(const TArray<FOsdsRcCar>& Cars) const
{
	TArray<int32> Order;
	for (int32 i = 0; i < Cars.Num(); ++i) if (!Cars[i].bRetired) Order.Add(i);
	Order.StableSort([&](int32 A, int32 B) { return Progress(Cars[A]) > Progress(Cars[B]); });
	return Order;
}

bool FOsdsRaceControl::IsLapped(const TArray<FOsdsRcCar>& Cars, int32 Car, int32 Leader) const
{
	return Cars.IsValidIndex(Car) && Cars.IsValidIndex(Leader) && Progress(Cars[Leader]) - Progress(Cars[Car]) >= LapM;
}

int32 FOsdsRaceControl::SlotOf(int32 Car) const
{
	return Lineup.IndexOfByPredicate([Car](const FOsdsRcSlot& S) { return S.Car == Car; });
}

bool FOsdsRaceControl::InZone(const FOsdsRcCar& C, const FOsdsRcZone& Z) const
{
	double D = FMath::Fmod(C.S - Z.FromS, LapM);
	if (D < 0.0) D += LapM;
	double Span = FMath::Fmod(Z.ToS - Z.FromS, LapM);
	if (Span < 0.0) Span += LapM;
	return D <= Span;
}

void FOsdsRaceControl::Tell(const FString& Text, EOsdsFlag Flag, EOsdsRaceMessage Say, int32 Car, float Seconds, float ExpireS)
{
	FOsdsRcEvent E;
	E.Kind = FOsdsRcEvent::EKind::Message;
	E.Car = Car;
	E.Text = Text;
	E.Say = Say;
	E.Flag = Flag;
	E.Seconds = Seconds;
	E.ExpireS = ExpireS;
	Events.Add(MoveTemp(E));
}

void FOsdsRaceControl::TellLane(const TArray<FOsdsRcCar>& Cars)
{
	if (LineAbreast < 2) return;
	for (const FOsdsRcSlot& S : Lineup)
	{
		if (!Cars.IsValidIndex(S.Car) || !Cars[S.Car].bPlayer) continue;
		Tell(S.Lane == 0 ? TEXT("You restart in the inside lane") : TEXT("You restart in the outside lane"), EOsdsFlag::Yellow, EOsdsRaceMessage::Order, S.Car, 5.f);
		return;
	}
}

int32 FOsdsRaceControl::CarToFollow(int32 Car) const
{
	const int32 Mine = SlotOf(Car);
	if (Mine == INDEX_NONE) return INDEX_NONE;
	int32 Best = INDEX_NONE;
	double BestM = -1.0;
	for (const FOsdsRcSlot& S : Lineup)
	{
		if (S.Car == Car || S.Lane != Lineup[Mine].Lane || S.BehindM >= Lineup[Mine].BehindM || S.BehindM <= BestM || !LastCars.IsValidIndex(S.Car)) continue;
		const FOsdsRcCar& C = LastCars[S.Car];
		// Under a red flag every car stops; under a caution a stopped one is what the line drives round.
		if (C.IsInactive() || (Neutral != EOsdsNeutral::Red && (C.bStopped || C.bOff))) continue;
		Best = S.Car;
		BestM = S.BehindM;
	}
	return Best;
}

double FOsdsRaceControl::PenaltyTimeS(EOsdsPenalty P) const
{
	switch (P)
	{
	case EOsdsPenalty::Time5: return 5.0;
	// No pit lane: the series' own sum where it has one (FIA B1.9.7 d: 20 s and 30 s), else what the pit lane
	// would cost here (the subsystem's estimate), and a stop's 10 s more (FIA B1.9.6 d: a 10 s stop and go).
	case EOsdsPenalty::DriveThrough: return Rules.DriveThroughS > 0.0 ? Rules.DriveThroughS : PitLossS;
	case EOsdsPenalty::StopGo: return Rules.StopGoS > 0.0 ? Rules.StopGoS : PitLossS + 10.0;
	default: return 0.0;
	}
}

FString FOsdsRaceControl::SecondsText(double S)
{
	const double Tenths = FMath::RoundToDouble(S * 10.0);
	return FMath::Fmod(Tenths, 10.0) == 0.0 ? FString::Printf(TEXT("%.0f"), Tenths / 10.0) : FString::Printf(TEXT("%.1f"), Tenths / 10.0);
}

FString FOsdsRaceControl::PenaltyText(EOsdsPenalty P, double AddS)
{
	switch (P)
	{
	case EOsdsPenalty::Time5: return TEXT("5 s added");
	// A drive-through or a stop and go, served as time (no pit lane).
	case EOsdsPenalty::DriveThrough:
	case EOsdsPenalty::StopGo: return FString::Printf(TEXT("black flag, %s s added"), *SecondsText(AddS));
	case EOsdsPenalty::Tail: return TEXT("restart at the back");
	case EOsdsPenalty::GiveBack: return TEXT("give the place back");
	default: return TEXT("warning");
	}
}

void FOsdsRaceControl::Penalise(int32 Car, EOsdsPenalty P, const FString& Why, const TArray<FOsdsRcCar>& Cars, int32 Victim)
{
	if (P == EOsdsPenalty::None || Car < 0) return;
	// A tail or a place given back only means something in a line behind the pace car; under green it is a drive-through
	// (INDYCAR 9.2.2.4 and the NASCAR penalty card's green-flag column; estimate for the others).
	if ((P == EOsdsPenalty::Tail || P == EOsdsPenalty::GiveBack) && !IsNeutral()) P = EOsdsPenalty::DriveThrough;
	const double AddS = PenaltyTimeS(P);
	if (P == EOsdsPenalty::Tail)
	{
		TailCars.AddUnique(Car);
		if (Step == EOsdsNeutralStep::LastLap)
		{
			TArray<int32> Order;
			for (const FOsdsRcSlot& S : Lineup) if (S.Car != Car) Order.Add(S.Car);
			Order.Add(Car);
			BuildLineup(Order, LineAbreast, bLineChoose);
			TellLane(Cars);
		}
	}
	else if (P == EOsdsPenalty::GiveBack)
	{
		// Behind the car it passed.
		const int32 Mine = SlotOf(Car), Theirs = SlotOf(Victim);
		if (Mine != INDEX_NONE && Theirs != INDEX_NONE && Mine < Theirs)
		{
			TArray<int32> Order;
			for (const FOsdsRcSlot& S : Lineup) Order.Add(S.Car);
			Order.RemoveAt(Mine);
			Order.Insert(Car, Order.IndexOfByKey(Victim) + 1);
			BuildLineup(Order, LineAbreast, false);
		}
	}
	else
	{
		Added.FindOrAdd(Car) += AddS;
		if (P == EOsdsPenalty::DriveThrough || P == EOsdsPenalty::StopGo) BlackUntil.Add(Car, ClockNow + 8.0);
	}
	FOsdsRcEvent E;
	E.Kind = FOsdsRcEvent::EKind::Penalty;
	E.Car = Car;
	E.Penalty = P;
	E.AddS = AddS;
	E.Flag = (P == EOsdsPenalty::DriveThrough || P == EOsdsPenalty::StopGo) ? EOsdsFlag::Black : EOsdsFlag::None;
	E.Say = EOsdsRaceMessage::Order;
	E.Text = FString::Printf(TEXT("%s %s: %s"), *CarName(Cars, Car), *Why, *PenaltyText(P, AddS));
	if (P == EOsdsPenalty::GiveBack && Cars.IsValidIndex(Victim)) E.Text += TEXT(" to ") + Cars[Victim].Name;
	E.Seconds = 5.f;
	Events.Add(MoveTemp(E));
}

void FOsdsRaceControl::SetMechanical(int32 Car, bool bOn)
{
	if (bOn)
	{
		if (!Mechanical.Contains(Car)) Tell(TEXT("Black flag, orange disc: a fault on your car. Slow down."), EOsdsFlag::BlackOrange, EOsdsRaceMessage::Order, Car, 5.f);
		Mechanical.Add(Car);
	}
	else Mechanical.Remove(Car);
}

void FOsdsRaceControl::BuildLineup(const TArray<int32>& Order, int32 Abreast, bool bChoose)
{
	Lineup.Reset();
	const int32 Wide = FMath::Clamp(Abreast, 1, 2);
	LineAbreast = Wide;
	bLineChoose = bChoose;
	int32 NextRow[2] = { 0, 0 };
	for (int32 k = 0; k < Order.Num(); ++k)
	{
		FOsdsRcSlot S;
		S.Car = Order[k];
		if (Wide == 1)
		{
			S.BehindM = k * RowGapM;
		}
		else if (!bChoose || k == 0)
		{
			// The leader on the inside of the front row (INDYCAR 7.6; NASCAR the same), then in turn.
			const int32 Row = k / 2;
			S.Lane = k % 2;
			S.BehindM = Row * RowGapM;
			NextRow[S.Lane] = FMath::Max(NextRow[S.Lane], Row + 1);
		}
		else
		{
			// The choose rule: each driver in turn picks a lane at the cone; the inside is the one liked, worth a row (estimates).
			S.Lane = NextRow[0] <= NextRow[1] + ChooseRowsGiven ? 0 : 1;
			S.BehindM = NextRow[S.Lane] * RowGapM;
			++NextRow[S.Lane];
		}
		Lineup.Add(S);
	}
}

void FOsdsRaceControl::UpdateDropBack(const TArray<FOsdsRcCar>& Cars)
{
	DropBack.Reset();
	DropBackInLane.Reset();
	const int32 FrontSlot = Lineup.IndexOfByPredicate(
		[&](const FOsdsRcSlot& Slot) { return Cars.IsValidIndex(Slot.Car) && !Cars[Slot.Car].IsInactive(); });
	if (FrontSlot == INDEX_NONE) return;
	const FOsdsRcCar& Front = Cars[Lineup[FrontSlot].Car];
	auto Behind = [&](int32 i)
	{
		double D = FMath::Fmod(Front.S - Cars[i].S, LapM);
		return D < 0.0 ? D + LapM : D;
	};
	// A car physically ahead of one whose slot is ahead of its own drops back (the outside lane, slower) to let it by.
	for (int32 j = FrontSlot + 1; j < Lineup.Num(); ++j)
	{
		const int32 Cj = Lineup[j].Car;
		if (!Cars.IsValidIndex(Cj) || Cars[Cj].IsInactive()) continue;
		for (int32 i = 0; i < Lineup.Num(); ++i)
		{
			const int32 Ci = Lineup[i].Car;
			if (Ci == Cj || !Cars.IsValidIndex(Ci) || Cars[Ci].IsInactive() || Lineup[i].BehindM >= Lineup[j].BehindM) continue;
			if (Behind(Cj) < Behind(Ci) - PassMarginM && Behind(Ci) < 0.5 * LapM)
			{
				DropBack.Add(Cj);
				if (Lineup[i].Lane != Lineup[j].Lane) continue;
				DropBackInLane.Add(Cj);
				break;
			}
		}
	}
}

void FOsdsRaceControl::FreezeOrder(const TArray<FOsdsRcCar>& Cars, int32 Leader)
{
	// The scoring order is the one at the moment the neutralisation began (NASCAR 2025 penalty card item 24, rule 8.5.3.3.2;
	// INDYCAR 7.1.3.3; FIA B5.15.1 b iii for a red flag).
	FrozenOrder = ScoreOrder(Cars);
	BuildLineup(TrackOrder(Cars, Leader), 1, false);
	Passed.Reset();
	TailCars.Reset();
	Unlapping.Reset();
}

void FOsdsRaceControl::ProjectEnd(const TArray<FOsdsRcCar>& Cars, int32 LeaderLaps, int32 LapsToGreen)
{
	bEndsUnderCaution = false;
	if (IsTimed()) return;
	const int32 GreenAt = LeaderLaps + LapsToGreen;
	if (LeaderLaps >= RaceLaps - 1 || bOvertimeLineCrossed)
	{
		// The leader has the white flag (or, in overtime, has passed the overtime line): the caution ends the race, the
		// order as it was at the caution (NASCAR: Wikipedia "Green-white-checker finish"; INDYCAR 7.1.3.3).
		bEndsUnderCaution = true;
		Tell(TEXT("The race ends under this caution. The order stays."), EOsdsFlag::Yellow, EOsdsRaceMessage::News);
	}
	else if (Rules.bOvertime && RaceLaps - GreenAt < Rules.OvertimeLaps)
	{
		// NASCAR Overtime: a restart with two laps to go, as many times as it takes (nascar.com, 3 Jul 2024). A restart with
		// a single lap left is extended too (estimate).
		RaceLaps = GreenAt + Rules.OvertimeLaps;
		++OvertimeAttempts;
		Tell(Rules.OvertimeLaps == 2 ? FString(TEXT("Overtime: two laps to go after the green")) : FString::Printf(TEXT("Overtime: %d laps to go after the green"), Rules.OvertimeLaps),
			EOsdsFlag::Yellow, EOsdsRaceMessage::News, -1, 6.f);
	}
	else if (!Rules.bOvertime && RaceLaps <= GreenAt)
	{
		bEndsUnderCaution = true;
		Tell(TEXT("Too few laps for a restart: the race ends under caution"), EOsdsFlag::Yellow, EOsdsRaceMessage::News);
	}
}

void FOsdsRaceControl::EndStage(const TArray<FOsdsRcCar>& Cars, bool bUnderCaution)
{
	const int32 Done = StageIndex + 1;
	StageTop.Reset();
	const TArray<int32> Order = FrozenOrder.Num() > 0 && IsNeutral() ? FrozenOrder : ScoreOrder(Cars);
	for (int32 k = 0; k < Order.Num() && k < 10; ++k) StageTop.Add(Order[k]);
	++StageIndex;
	StageFlagUntil = ClockNow + 6.0;
	const int32 Winner = StageTop.Num() ? StageTop[0] : INDEX_NONE;
	Tell(FString::Printf(TEXT("End of stage %d%s. %s it."), Done, bUnderCaution ? TEXT(", under caution") : TEXT(""),
		Cars.IsValidIndex(Winner) && Cars[Winner].bPlayer ? TEXT("You win") : *(CarName(Cars, Winner) + TEXT(" wins"))), EOsdsFlag::StageEnd, EOsdsRaceMessage::News, -1, 6.f);
}

void FOsdsRaceControl::CallCaution(const TArray<FOsdsRcCar>& Cars, int32 Leader, int32 Cause, const FString& Why, bool bStageEnd)
{
	if (Neutral == EOsdsNeutral::Caution || Neutral == EOsdsNeutral::Red || !Cars.IsValidIndex(Leader)) return;
	const int32 LeaderLaps = Cars[Leader].Laps;
	// NASCAR's 2026 stage-break rule: a caution with 10 or fewer laps left in stage 1 or 2 ends the stage there (nascar.com,
	// 6 Aug 2026), the 10 laps in proportion to the race's length (estimate).
	if (!bStageEnd && Rules.bStages && Length.StageEnds.IsValidIndex(StageIndex) && MergeLaps > 0)
	{
		const int32 Left = Length.StageEnds[StageIndex] - LeaderLaps;
		if (Left > 0 && Left <= MergeLaps)
		{
			FrozenOrder = ScoreOrder(Cars);
			Neutral = EOsdsNeutral::Caution;  // so the stage's order is the one at the caution
			EndStage(Cars, true);
			Neutral = EOsdsNeutral::None;
		}
	}
	Neutral = EOsdsNeutral::Caution;
	Step = EOsdsNeutralStep::Gather;
	bSafetyCarPeriod = !bOval && Rules.bSafetyCar;
	bResumeFromRed = false;
	CalledAtLaps = LeaderLaps;
	CalledAtS = StepAtS = ClockNow;
	CauseCar = Cause;
	NeutralWhy = bStageEnd ? FString(TEXT("The stage is over")) : Why;
	++Cautions;
	Zones.Reset();
	Blue.Reset();
	FreezeOrder(Cars, Leader);
	if (bSafetyCarPeriod)
	{
		Tell(TEXT("Safety car deployed. Slow down. Follow {car}."), EOsdsFlag::SafetyCar, EOsdsRaceMessage::Flag, -1, 5.f);
	}
	else
	{
		Tell(TEXT("Yellow flag. Slow down. Follow {car}."), EOsdsFlag::Yellow, EOsdsRaceMessage::Flag, -1, 5.f);
	}
	if (!Why.IsEmpty()) Tell(Why, EOsdsFlag::Yellow, EOsdsRaceMessage::News);
	// Called now, the leader completes the lap, YellowLaps behind the car, the one-to-go lap, then the green at the line.
	ProjectEnd(Cars, LeaderLaps, 2 + YellowLaps);
	// The free pass: the first car not on the lead lap, unless it caused the caution (Wikipedia "Free pass (NASCAR)").
	FreePass = INDEX_NONE;
	if (Rules.bFreePass && !bEndsUnderCaution)
	{
		for (const int32 i : FrozenOrder)
		{
			if (i != Cause && !Cars[i].IsInactive() && IsLapped(Cars, i, Leader))
			{
				FreePass = i;
				Tell(Cars[i].bPlayer ? FString(TEXT("Free pass: you get one lap back")) : FString::Printf(TEXT("Free pass: %s gets one lap back"), *Cars[i].Name), EOsdsFlag::Yellow, EOsdsRaceMessage::News, -1, 5.f);
				break;
			}
		}
	}
}

void FOsdsRaceControl::CallVsc(const TArray<FOsdsRcCar>& Cars, int32 Cause)
{
	if (IsNeutral()) return;
	Neutral = EOsdsNeutral::Vsc;
	Step = EOsdsNeutralStep::Gather;
	CalledAtS = StepAtS = ClockNow;
	CauseCar = Cause;
	NeutralWhy = Cause != INDEX_NONE ? HazardText(Cars, Cause) : FString();
	++Cautions;
	FrozenOrder = ScoreOrder(Cars);
	Passed.Reset();
	Blue.Reset();
	Tell(TEXT("Virtual safety car. Hold the slow pace. Do not pass."), EOsdsFlag::Vsc, EOsdsRaceMessage::Flag, -1, 5.f);
}

void FOsdsRaceControl::CallRed(const TArray<FOsdsRcCar>& Cars, int32 Leader)
{
	if (Neutral == EOsdsNeutral::Red) return;
	Neutral = EOsdsNeutral::Red;
	Step = EOsdsNeutralStep::Stopping;
	bSafetyCarPeriod = !bOval && Rules.bSafetyCar;
	CalledAtS = StepAtS = ClockNow;
	CalledAtLaps = Cars.IsValidIndex(Leader) ? Cars[Leader].Laps : 0;
	++Cautions;
	Zones.Reset();
	Blue.Reset();
	// The order is the physical one at the red (INDYCAR 7.7.2.1; FIA B5.15.1 b; GCR 6.8): the line forms in it.
	NeutralWhy.Reset();
	FreezeOrder(Cars, Leader);
	Tell(TEXT("Red flag. Slow down. Do not pass. Stop at the line."), EOsdsFlag::Red, EOsdsRaceMessage::Flag, -1, 7.f);
}

FString FOsdsRaceControl::GetNeutralText() const
{
	if (Neutral == EOsdsNeutral::None) return FString();
	const FString Why = NeutralWhy.IsEmpty() ? FString() : NeutralWhy + TEXT(". ");
	const FString Leads = bSafetyCarPeriod ? FString(TEXT("safety car")) : Rules.SafetyCarName;
	if (Neutral == EOsdsNeutral::Red) return Step == EOsdsNeutralStep::Held ? TEXT("The race is stopped. It goes on in a moment.") : TEXT("The track is blocked. The race stops at the line.");
	if (Neutral == EOsdsNeutral::Vsc) return Why + (Step == EOsdsNeutralStep::Ending ? TEXT("Green flag in a few seconds.") : TEXT("Everyone drives slowly until it is clear."));
	if (bEndsUnderCaution) return FString::Printf(TEXT("The race ends behind the %s. Places stay as they are."), *Leads);
	if (Step == EOsdsNeutralStep::LastLap) return TEXT("Green flag at the end of this lap.");
	// The laps behind the car, then the one to the restart (OnLeaderCrossed); one more while lapped cars go past.
	const int32 OneToGoAt = CalledAtLaps + 1 + (bResumeFromRed ? 0 : YellowLaps) + (Step == EOsdsNeutralStep::Unlap ? 1 : 0);
	const int32 Left = FMath::Max(OneToGoAt + 1 - FMath::Max(LastLeaderLaps, CalledAtLaps), 1);
	return Why + FString::Printf(TEXT("Green flag in about %d %s."), Left, Left == 1 ? TEXT("lap") : TEXT("laps"));
}

void FOsdsRaceControl::ForceNeutral(EOsdsNeutral Kind, bool bSafetyCar, const TArray<FOsdsRcCar>& Cars, int32 Cause)
{
	const int32 Leader = LeaderOf(Cars);
	if (Leader == INDEX_NONE) return;
	if (Kind == EOsdsNeutral::Red) CallRed(Cars, Leader);
	else if (Kind == EOsdsNeutral::Vsc) CallVsc(Cars, Cause);
	else if (Kind == EOsdsNeutral::Caution)
	{
		const bool bWas = Rules.bSafetyCar;
		if (bSafetyCar) Rules.bSafetyCar = true;
		CallCaution(Cars, Leader, Cause, Cause != INDEX_NONE ? HazardText(Cars, Cause) : FString(TEXT("Debris on the track")), false);
		Rules.bSafetyCar = bWas;
	}
	LastCars = Cars;
}

void FOsdsRaceControl::FinalLineup(const TArray<FOsdsRcCar>& Cars, int32 Leader)
{
	TArray<int32> Order = Rules.bLineupByScore ? ScoreOrder(Cars) : TrackOrder(Cars, Leader);
	Order.RemoveAll([&](int32 i) { return Cars[i].IsInactive(); });
	auto ToRear = [&Order](const TArray<int32>& Move)
	{
		for (const int32 i : Move) if (Order.Remove(i) > 0) Order.Add(i);
	};
	// INDYCAR 7.7.1.2: late in the race the cars not on the lead lap go to the rear.
	if (Rules.LappedToRearLateShare > 0.0 && !IsTimed() && Cars[Leader].Laps >= FMath::FloorToInt32(Rules.LappedToRearLateShare * RaceLaps))
	{
		TArray<int32> Lapped;
		for (const int32 i : Order) if (IsLapped(Cars, i, Leader)) Lapped.Add(i);
		ToRear(Lapped);
	}
	// FIA B5.13.4 c: the cars that unlapped themselves join the back of the queue.
	ToRear(Unlapping);
	// The free pass car, then the cars sent to the tail.
	if (Cars.IsValidIndex(FreePass) && !Cars[FreePass].IsInactive())
	{
		FOsdsRcEvent E;
		E.Kind = FOsdsRcEvent::EKind::LapCredit;
		E.Car = FreePass;
		Events.Add(E);
		ToRear({ FreePass });
		if (Cars[FreePass].bPlayer) Tell(TEXT("You got one lap back. You restart at the back."), EOsdsFlag::Yellow, EOsdsRaceMessage::Order, FreePass, 5.f);
	}
	ToRear(TailCars);
	BuildLineup(Order, FMath::Max(Rules.RestartAbreast, 1), Rules.bChooseRule);
	RestartOrder = Order;
	TellLane(Cars);
}

void FOsdsRaceControl::OnLeaderCrossed(const TArray<FOsdsRcCar>& Cars, int32 Leader)
{
	const int32 L = Cars[Leader].Laps;
	if (L < 1) return;
	// Overtime: past the overtime line (the start/finish line, nascar.com 2 Aug 2017) under green after the restart.
	if (bAwaitOvertimeLine && Neutral == EOsdsNeutral::None)
	{
		bAwaitOvertimeLine = false;
		bOvertimeLineCrossed = true;
		Tell(TEXT("Overtime: the next yellow or the finish ends the race"), EOsdsFlag::Green, EOsdsRaceMessage::News, -1, 5.f);
	}
	// A stage's end: the green and white checkered flag, then (by series) a caution.
	if (Rules.bStages && Length.StageEnds.IsValidIndex(StageIndex) && L >= Length.StageEnds[StageIndex] && L < RaceLaps)
	{
		const bool bUnder = IsNeutral();
		EndStage(Cars, bUnder);
		if (!bUnder && Rules.bStageCaution) CallCaution(Cars, Leader, INDEX_NONE, FString(), true);
	}
	else if (Rules.bStages && Length.StageEnds.IsValidIndex(StageIndex) && L == Length.StageEnds[StageIndex] - 1 && !IsNeutral())
	{
		Tell(FString::Printf(TEXT("Stage %d: last lap"), StageIndex + 1), EOsdsFlag::None, EOsdsRaceMessage::News, -1, 3.f);
	}
	// (The last lap is told by the subsystem, once, as the player begins it.)
	if (Neutral != EOsdsNeutral::Caution || bEndsUnderCaution) return;
	if (Step == EOsdsNeutralStep::Gather && L >= CalledAtLaps + 1 + (bResumeFromRed ? 0 : YellowLaps))
	{
		if (bSafetyCarPeriod && Rules.bUnlapUnderCaution && !bResumeFromRed)
		{
			// FIA B5.13.4 c: the cars lapped at the line overtake the lead-lap cars and the safety car and take the back of the
			// queue: OSDS gives them the lap and sends them to the back (the same outcome without the lap round).
			for (const int32 i : FrozenOrder)
			{
				if (i != CauseCar && !Cars[i].IsInactive() && IsLapped(Cars, i, Leader)) Unlapping.Add(i);
			}
			if (Unlapping.Num() > 0)
			{
				Step = EOsdsNeutralStep::Unlap;
				StepAtS = ClockNow;
				for (const int32 i : Unlapping)
				{
					FOsdsRcEvent E;
					E.Kind = FOsdsRcEvent::EKind::LapCredit;
					E.Car = i;
					Events.Add(E);
				}
				Tell(TEXT("Lapped cars may now overtake"), EOsdsFlag::SafetyCar, EOsdsRaceMessage::News, -1, 5.f);
				for (const int32 i : Unlapping) if (Cars[i].bPlayer) Tell(TEXT("You got one lap back. You restart at the back."), EOsdsFlag::SafetyCar, EOsdsRaceMessage::Order, i, 5.f);
				return;
			}
		}
		Step = EOsdsNeutralStep::LastLap;
		StepAtS = ClockNow;
		FinalLineup(Cars, Leader);
		if (bSafetyCarPeriod) Tell(TEXT("Safety car in this lap. No passing until the line."), EOsdsFlag::SafetyCar, EOsdsRaceMessage::Flag, -1, 5.f);
		else Tell(Rules.RestartAbreast > 1 ? TEXT("One lap to the restart. Two by two.") : TEXT("One lap to the restart. Single file."), EOsdsFlag::Yellow, EOsdsRaceMessage::Flag, -1, 5.f);
	}
	else if (Step == EOsdsNeutralStep::Unlap)
	{
		Step = EOsdsNeutralStep::LastLap;
		StepAtS = ClockNow;
		FinalLineup(Cars, Leader);
		Tell(TEXT("Safety car in this lap. No passing until the line."), EOsdsFlag::SafetyCar, EOsdsRaceMessage::Flag, -1, 5.f);
	}
}

void FOsdsRaceControl::Green(double Clock)
{
	if (Neutral == EOsdsNeutral::None) return;
	const bool bWasSc = bSafetyCarPeriod;
	Neutral = EOsdsNeutral::None;
	Step = EOsdsNeutralStep::Gather;
	FrozenOrder.Reset();
	DropBack.Reset();
	DropBackInLane.Reset();
	Passed.Reset();
	FreePass = INDEX_NONE;
	Unlapping.Reset();
	TailCars.Reset();
	bResumeFromRed = false;
	bSafetyCarPeriod = false;
	CauseCar = INDEX_NONE;
	// A car parked off the track brought a caution, the race went green with it there, and it brought the next, for good.
	// Any car off the track at the green, still rolling or not: it may stop there a moment later.
	for (int32 i = 0; i < LastCars.Num(); ++i)
	{
		if (!LastCars[i].IsInactive() && LastCars[i].bOff) SeenParked.Add(i);
	}
	GreenUntil = Clock + 4.0;
	if (OvertimeAttempts > 0 && !bOvertimeLineCrossed) bAwaitOvertimeLine = true;
	Tell(bWasSc ? TEXT("Green flag. No passing before the line.") : TEXT("Green flag"), EOsdsFlag::Green, EOsdsRaceMessage::Flag, -1, 3.f);
}

void FOsdsRaceControl::UpdateZones(double Clock, const TArray<FOsdsRcCar>& Cars)
{
	for (int32 i = 0; i < Cars.Num(); ++i)
	{
		const FOsdsRcCar& C = Cars[i];
		const bool bHazard = !C.IsInactive() && (C.bStopped || C.bOff || C.bRejoining);
		FOsdsRcZone* Z = Zones.FindByPredicate([i](const FOsdsRcZone& Q) { return Q.Car == i; });
		if (bHazard)
		{
			if (!Z)
			{
				Z = &Zones.AddDefaulted_GetRef();
				Z->Car = i;
				Z->OpenedS = Clock;
				// A player knows its own trouble, and a car getting going again is only the flag at the posts before it.
				if (!C.bPlayer && (C.bStopped || C.bOff)) Tell(HazardText(Cars, i) + TEXT(". Slow down there."), EOsdsFlag::LocalYellow, EOsdsRaceMessage::Danger);
			}
			Z->FromS = FMath::Fmod(C.S - ZoneBeforeM + 2.0 * LapM, LapM);
			Z->ToS = FMath::Fmod(C.S + ZoneAfterM, LapM);
			// Waved double yellows for a car stopped on the track itself (FIA Appendix H 2.5.5 b: wholly or partly blocking).
			Z->bDouble = C.bStopped && !C.bOff;
			Z->ClearedS = -1.0;
		}
		else if (Z && Z->ClearedS < 0.0)
		{
			Z->ClearedS = Clock;
		}
	}
	// The green at the next post once the hazard is gone (estimate: 3 s).
	Zones.RemoveAll([Clock](const FOsdsRcZone& Z) { return Z.ClearedS >= 0.0 && Clock - Z.ClearedS > 3.0; });
}

void FOsdsRaceControl::UpdateBlue(double Dt, const TArray<FOsdsRcCar>& Cars)
{
	TMap<int32, int32> Now;
	if (Rules.Blue != EOsdsBlueFlag::None && !IsNeutral())
	{
		for (int32 x = 0; x < Cars.Num(); ++x)
		{
			if (Cars[x].IsInactive()) continue;
			double Best = TNumericLimits<double>::Max();
			for (int32 y = 0; y < Cars.Num(); ++y)
			{
				if (y == x || Cars[y].IsInactive()) continue;
				const double Gap = -Along(Cars[x], Cars[y]);  // y behind x
				const double Near = FMath::Max(Cars[y].SpeedMps * BlueGapS, 15.0);
				// y close behind and about a lap ahead on the road: it is about to lap x (Appendix H 2.5.5 e).
				if (Gap > 0.0 && Gap < Near && Gap < Best && Progress(Cars[y]) - Progress(Cars[x]) > 0.5 * LapM)
				{
					Best = Gap;
					Now.Add(x, y);
				}
			}
		}
	}
	for (const TPair<int32, int32>& P : Now)
	{
		const int32* Was = Blue.Find(P.Key);
		double& Held = BlueHeldS.FindOrAdd(P.Key);
		Held = Was && *Was == P.Value ? Held + Dt : 0.0;
		if (Held > BlueIgnoreS && IsBlueOrder(P.Key) && Rules.BlueIgnore != EOsdsPenalty::None && !Passed.Contains(PairKey(P.Value, P.Key) ^ 0x8000000000000000ull))
		{
			Passed.Add(PairKey(P.Value, P.Key) ^ 0x8000000000000000ull);
			Penalise(P.Key, Rules.BlueIgnore, TEXT("ignored the blue flags"), Cars);
		}
		if (!Was && Cars[P.Key].bPlayer)
		{
			Tell(IsBlueOrder(P.Key) ? TEXT("Blue flag. Let the faster car by.") : TEXT("Faster car behind. Hold your line."),
				IsBlueOrder(P.Key) ? EOsdsFlag::Blue : EOsdsFlag::BlueCourtesy, EOsdsRaceMessage::Order, P.Key, 3.f, float(FOsdsRaceMessages::MomentS));
		}
	}
	for (auto It = BlueHeldS.CreateIterator(); It; ++It) if (!Now.Contains(It.Key())) It.RemoveCurrent();
	Blue = MoveTemp(Now);
}

bool FOsdsRaceControl::IsBlueOrder(int32 Car) const
{
	if (!Blue.Contains(Car)) return false;
	return Rules.Blue == EOsdsBlueFlag::Mandatory || (Rules.Blue == EOsdsBlueFlag::CommandRoad && !bOval);
}

void FOsdsRaceControl::UpdateSlow(const TArray<FOsdsRcCar>& Cars)
{
	Slow.Reset();
	SlowFlagged.Reset();
	// Marshal posts' white flag: road and street courses of the series with marshal posts (not NASCAR, not ovals).
	if (bOval || !Rules.bLocalYellow || IsNeutral()) return;
	for (int32 i = 0; i < Cars.Num(); ++i)
	{
		const FOsdsRcCar& C = Cars[i];
		if (!C.IsInactive() && !C.bStopped && C.SpeedMps > 1.0 && C.PlanMps > 0.0 && C.SpeedMps < C.PlanMps / 3.0) Slow.Add(i);
	}
	for (const int32 s : Slow)
	{
		for (int32 i = 0; i < Cars.Num(); ++i)
		{
			const double Ahead = Along(Cars[i], Cars[s]);
			if (i != s && Ahead > 0.0 && Ahead < SlowFlagM) SlowFlagged.Add(i);
		}
	}
}

void FOsdsRaceControl::CheckPasses(const TArray<FOsdsRcCar>& Cars)
{
	if (LastCars.Num() != Cars.Num()) return;
	const bool bHeld = Neutral == EOsdsNeutral::Red && Step == EOsdsNeutralStep::Held;
	for (int32 a = 0; a < Cars.Num(); ++a)
	{
		if (Cars[a].IsInactive() || Cars[a].Laps < 0) continue;
		for (int32 b = 0; b < Cars.Num(); ++b)
		{
			if (a == b || Cars[b].IsInactive() || Cars[b].bStopped || Cars[b].bOff || Cars[b].SpeedMps < 8.0 || b == CauseCar) continue;
			const double Was = Along(LastCars[a], LastCars[b]);
			const double Now = Along(Cars[a], Cars[b]);
			if (!(Was > 0.0 && Now < -PassMarginM && FMath::Abs(Now) < PassNearM)) continue;
			// a passed b. Was it allowed?
			EOsdsPenalty P = EOsdsPenalty::None;
			FString Why;
			if (IsNeutral() && !bHeld)
			{
				const int32 Sa = SlotOf(a), Sb = SlotOf(b);
				const bool bBehindInLine = Sa != INDEX_NONE && Sb != INDEX_NONE && Lineup[Sa].BehindM > Lineup[Sb].BehindM;
				if (bBehindInLine && !DropBack.Contains(b))
				{
					P = Rules.CautionPass;
					Why = Neutral == EOsdsNeutral::Vsc ? TEXT("passed under the VSC") : Neutral == EOsdsNeutral::Red ? TEXT("passed under the red flag") : TEXT("passed under caution");
				}
			}
			else if (!IsNeutral() && Cars[a].bPassLocked)
			{
				const int32 Ra = RestartOrder.IndexOfByKey(a), Rb = RestartOrder.IndexOfByKey(b);
				if (Ra != INDEX_NONE && Rb != INDEX_NONE && Ra > Rb)
				{
					P = Rules.RestartJump;
					Why = TEXT("passed before the restart line");
				}
			}
			else if (!IsNeutral())
			{
				for (const FOsdsRcZone& Z : Zones)
				{
					if (InZone(Cars[a], Z) && InZone(Cars[b], Z) && Z.Car != b)
					{
						P = Rules.LocalYellowPass;
						Why = TEXT("passed under a local yellow");
						break;
					}
				}
			}
			if (P == EOsdsPenalty::None || Passed.Contains(PairKey(a, b))) continue;
			Passed.Add(PairKey(a, b));
			Penalise(a, P, Why, Cars, b);
		}
	}
}

void FOsdsRaceControl::Update(double Clock, double Dt, const TArray<FOsdsRcCar>& Cars)
{
	ClockNow = Clock;
	FrozenOrder.RemoveAll([&](int32 i) { return !Cars.IsValidIndex(i) || Cars[i].bRetired; });
	const int32 Leader = LeaderOf(Cars);
	if (Leader == INDEX_NONE) return;
	const bool bFlagOut = Cars.ContainsByPredicate([](const FOsdsRcCar& C) { return C.bFinished; });

	// A race to a time: the leader's next crossing after the time is up is the checkered flag.
	if (IsTimed() && !bTimeUp && Clock >= Length.TimeLimitS)
	{
		bTimeUp = true;
		RaceLaps = FMath::Max(Cars[Leader].Laps + 1, 1);
		// An order, not a flag: a waiting yellow stays.
		Tell(Rules.bWhiteFlagLastLap ? TEXT("Time is up. White flag: the leader is on the last lap.") : TEXT("Time is up. The leader is on the last lap."),
			Rules.bWhiteFlagLastLap ? EOsdsFlag::White : EOsdsFlag::None, EOsdsRaceMessage::Order, -1, 5.f);
	}
	if (Cars[Leader].Laps > LastLeaderLaps)
	{
		const bool bFirst = LastLeaderLaps == -2;
		LastLeaderLaps = Cars[Leader].Laps;
		if (!bFirst && !bFlagOut) OnLeaderCrossed(Cars, Leader);
	}

	if (!bFlagOut && Cars[Leader].Laps >= 0)
	{
		// What a stopped or crashed car brings out.
		// (A car stopped on the track counts before one off it, which may call only the VSC.)
		int32 Stopped = 0, Cause = INDEX_NONE;
		auto OnTrack = [&Cars](int32 i) { return Cars[i].bStopped && !Cars[i].bOff; };
		for (int32 i = 0; i < Cars.Num(); ++i)
		{
			if (Cars[i].IsInactive()) continue;
			if (Cars[i].bStopped) ++Stopped;
			if (!Cars[i].bStopped && !Cars[i].bOff) SeenParked.Remove(i);
			// A car race control went green past while it stood off the track calls nothing more there; back on the track and stopped, it does.
			else if (Cars[i].CallsNeutral() && !(SeenParked.Contains(i) && Cars[i].bOff) && (Cause == INDEX_NONE || (OnTrack(i) && !OnTrack(Cause)))) Cause = i;
		}
		if (Stopped >= RedStoppedCars && Neutral != EOsdsNeutral::Red && bCautionsAllowed)
		{
			CallRed(Cars, Leader);
		}
		else if (Neutral == EOsdsNeutral::None && Cause != INDEX_NONE)
		{
			const FString Why = HazardText(Cars, Cause);
			if (bOval || !Rules.bLocalYellow)
			{
				// Ovals, and NASCAR everywhere: a full course caution (NASCAR uses no local yellows: NBC Sports, 22 Feb 2021).
				if (bCautionsAllowed) CallCaution(Cars, Leader, Cause, Why, false);
			}
			else
			{
				UpdateZones(Clock, Cars);
				const FOsdsRcZone* Z = Zones.FindByPredicate([Cause](const FOsdsRcZone& Q) { return Q.Car == Cause; });
				const double For = Z ? Clock - Z->OpenedS : 0.0;
				if (bCautionsAllowed && Rules.bVsc && Cars[Cause].bOff && For >= Rules.VscAfterS)
				{
					CallVsc(Cars, Cause);  // FIA B5.12.1: double yellows needed, the safety car not (estimate: a car stopped off the track)
				}
				else if (bCautionsAllowed && For >= LocalToFullS && (!Cars[Cause].bOff || !Rules.bVsc))
				{
					// (A car stopped off the track is the VSC's, above: it was taken here first, at 8 s, before the VSC's 10.)
					CallCaution(Cars, Leader, Cause, Why, false);  // a car stopped on the track: the safety car (FIA B5.13.1) or a full course yellow
				}
			}
		}
	}
	if (!bOval && Rules.bLocalYellow && !IsNeutral()) UpdateZones(Clock, Cars);
	else if (IsNeutral()) Zones.Reset();

	// The VSC's end: once the car is clear and it has run its time, or at its limit with the car still there.
	if (Neutral == EOsdsNeutral::Vsc)
	{
		const bool bClear = !Cars.IsValidIndex(CauseCar) || !Cars[CauseCar].CallsNeutral();
		const bool bLimit = Clock - CalledAtS >= FMath::Max(Rules.VscMaxS, VscMinS);
		if (Step == EOsdsNeutralStep::Gather && ((bClear && Clock - CalledAtS >= VscMinS) || bLimit))
		{
			if (!bClear) SeenParked.Add(CauseCar);
			Step = EOsdsNeutralStep::Ending;
			StepAtS = Clock;
			Tell(TEXT("VSC ending: green in 10 to 15 s"), EOsdsFlag::Vsc, EOsdsRaceMessage::Flag, -1, 5.f);
		}
		else if (Step == EOsdsNeutralStep::Ending && Clock - StepAtS >= VscEndingS)
		{
			Green(Clock);
		}
	}
	// The red flag: stopped in line, held, then the resumption behind the pace or safety car.
	if (Neutral == EOsdsNeutral::Red)
	{
		if (Step == EOsdsNeutralStep::Stopping)
		{
			bool bAllStill = Clock - CalledAtS > 3.0;
			for (const FOsdsRcCar& C : Cars) bAllStill &= C.IsInactive() || C.SpeedMps < 1.0;
			if (bAllStill || Clock - CalledAtS > 150.0)
			{
				Step = EOsdsNeutralStep::Held;
				HeldAtS = StepAtS = Clock;
				Tell(TEXT("Red flag. The field is stopped in order."), EOsdsFlag::Red, EOsdsRaceMessage::News, -1, 4.f);
			}
		}
		else if (Step == EOsdsNeutralStep::Held && Clock - HeldAtS >= RedHoldS)
		{
			Neutral = EOsdsNeutral::Caution;
			Step = EOsdsNeutralStep::Gather;
			bResumeFromRed = true;
			CalledAtLaps = Cars[Leader].Laps;
			Tell(TEXT("The restart is in one lap. Follow {car}."), EOsdsFlag::Yellow, EOsdsRaceMessage::Flag, -1, 5.f);
			// Its line crossing comes at once (stopped just before the line), then one lap: the green two crossings on.
			ProjectEnd(Cars, Cars[Leader].Laps, 2);
		}
	}

	if (IsNeutral()) UpdateDropBack(Cars);
	UpdateBlue(Dt, Cars);
	UpdateSlow(Cars);
	CheckPasses(Cars);
	LastCars = Cars;
}

EOsdsFlag FOsdsRaceControl::FlagFor(int32 Car) const
{
	if (Neutral == EOsdsNeutral::Red) return EOsdsFlag::Red;
	if (const double* Until = BlackUntil.Find(Car)) if (ClockNow < *Until) return EOsdsFlag::Black;
	if (Neutral == EOsdsNeutral::Vsc) return EOsdsFlag::Vsc;
	if (Neutral == EOsdsNeutral::Caution) return bSafetyCarPeriod ? EOsdsFlag::SafetyCar : EOsdsFlag::Yellow;
	if (LastCars.IsValidIndex(Car))
	{
		for (const FOsdsRcZone& Z : Zones)
		{
			// The flag is seen from the post before the hazard: anywhere in the zone.
			if (InZone(LastCars[Car], Z)) return Z.bDouble ? EOsdsFlag::DoubleYellow : EOsdsFlag::LocalYellow;
		}
	}
	if (ClockNow < StageFlagUntil) return EOsdsFlag::StageEnd;
	if (Blue.Contains(Car)) return IsBlueOrder(Car) ? EOsdsFlag::Blue : EOsdsFlag::BlueCourtesy;
	if (SlowFlagged.Contains(Car)) return EOsdsFlag::WhiteSlow;
	if (Mechanical.Contains(Car)) return EOsdsFlag::BlackOrange;
	if (bSurface) return EOsdsFlag::Surface;
	if (ClockNow < GreenUntil) return EOsdsFlag::Green;
	return EOsdsFlag::None;
}

bool FOsdsRaceControl::MayPass(int32 Car) const
{
	if (IsNeutral()) return false;
	if (!LastCars.IsValidIndex(Car)) return true;
	if (LastCars[Car].bPassLocked) return false;
	for (const FOsdsRcZone& Z : Zones) if (InZone(LastCars[Car], Z)) return false;
	return true;
}

double FOsdsRaceControl::SpeedShareFor(int32 Car) const
{
	if (Neutral == EOsdsNeutral::Vsc) return Rules.VscSpeedShare;
	if (IsNeutral() || !LastCars.IsValidIndex(Car)) return 1.0;
	double Share = 1.0;
	// Single yellow: reduce speed; double: significantly (Appendix H 2.5.5 b; the shares are estimates).
	for (const FOsdsRcZone& Z : Zones) if (InZone(LastCars[Car], Z)) Share = FMath::Min(Share, Z.bDouble ? 0.6 : 0.8);
	return Share;
}

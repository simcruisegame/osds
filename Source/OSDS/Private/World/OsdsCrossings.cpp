// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsCrossings.h"

#include "HAL/IConsoleManager.h"
#include "World/OsdsRoadNetwork.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsCrossings, Log, All);

namespace OsdsCrossingsImpl
{
	TAutoConsoleVariable<int32> CVarCrossings(TEXT("osds.World.Crossings"), 1,
		TEXT("Where two roads cross in plan one goes over, one under, or they join: by the map's level, then by height, and a bridge too low over a road is raised. 0: by height alone, as in 4.3. Tiles built after the change."));

	constexpr double CellM = 16.0;
	constexpr double EndM = 3.0;          // a road that ends this near the crossing meets the other there (the helper's JOIN)
	constexpr double MinSin = 0.17;       // under 10 degrees two roads merge, they do not cross (estimate)
	constexpr double FreewaySin = 0.34;   // the untagged freeway rule wants a clear crossing: 20 degrees ... (estimate)
	constexpr double FreewayEndM = 15.0;  // ... well away from either road's end (estimate)
	constexpr double SideM = 2.0;         // shoulder and parapet past each edge
	constexpr double SamePlaceM = 4.0;    // two hits of one pair this close are one crossing (a corner of the line)
	constexpr int32 Rounds = 4;           // a stack: raising one deck can bring it under the next

	/** Index of the segment of St that holds S. */
	int32 SegmentAt(const TArray<FOsdsRibbonStation>& St, double S)
	{
		int32 Lo = 0, Hi = St.Num() - 1;
		while (Hi - Lo > 1)
		{
			const int32 Mid = (Lo + Hi) / 2;
			if (St[Mid].S <= S) Lo = Mid; else Hi = Mid;
		}
		return Lo;
	}

	double AtS(const TArray<FOsdsRibbonStation>& St, double S, double FOsdsRibbonStation::* What)
	{
		const int32 I = SegmentAt(St, S);
		if (!St.IsValidIndex(I + 1)) return St[I].*What;
		const double L = St[I + 1].S - St[I].S;
		return FMath::Lerp(St[I].*What, St[I + 1].*What, L > 1e-9 ? FMath::Clamp((S - St[I].S) / L, 0.0, 1.0) : 0.0);
	}
	double HeightAtS(const TArray<FOsdsRibbonStation>& St, double S) { return AtS(St, S, &FOsdsRibbonStation::HC); }
	double LiftAtS(const TArray<FOsdsRibbonStation>& St, double S) { return AtS(St, S, &FOsdsRibbonStation::LiftM); }

	/** The level at S: the one nearest the ground within EndM, so a bridge that starts in the middle of a junction is at grade there. */
	int32 LevelAtS(const TArray<FOsdsRibbonStation>& St, double S)
	{
		const int32 Mid = SegmentAt(St, S);
		int32 Level = St[Mid].Level;
		auto Take = [&](int32 I) { if (FMath::Abs(static_cast<int32>(St[I].Level)) < FMath::Abs(Level)) Level = St[I].Level; };
		for (int32 I = Mid; I >= 0 && S - St[I].S <= EndM; --I) Take(I);
		for (int32 I = Mid + 1; I < St.Num() && St[I].S - S <= EndM; ++I) Take(I);
		return Level;
	}

	const TCHAR* Word(EOsdsCrossWhy Why)
	{
		switch (Why)
		{
		case EOsdsCrossWhy::Tags: return TEXT("map level");
		case EOsdsCrossWhy::WrongTags: return TEXT("measured height, against the map level");
		case EOsdsCrossWhy::Heights: return TEXT("measured height");
		case EOsdsCrossWhy::Freeway: return TEXT("freeway, no tag");
		case EOsdsCrossWhy::NoRoom: return TEXT("no room to climb");
		default: return TEXT("one level");
		}
	}
}

bool OsdsCrossings::Enabled()
{
	return OsdsCrossingsImpl::CVarCrossings.GetValueOnAnyThread() != 0;
}

EOsdsCross OsdsCrossings::Decide(const FSide& A, const FSide& B, EOsdsCrossWhy* OutWhy)
{
	const double Dz = A.HeightM - B.HeightM;
	auto Say = [OutWhy](EOsdsCrossWhy Why, bool bOver)
	{
		if (OutWhy) *OutWhy = Why;
		return bOver ? EOsdsCross::Over : EOsdsCross::Under;
	};
	if (A.Level != B.Level)
	{
		const bool bOver = A.Level > B.Level;
		// Two bridges: the elevation model has neither deck, so their heights are worked out and the tag is the better word.
		const bool bLowerPlain = FMath::Min(A.Level, B.Level) <= 0;
		if (bLowerPlain && (bOver ? -Dz : Dz) >= WrongTagM) return Say(EOsdsCrossWhy::WrongTags, !bOver);
		return Say(EOsdsCrossWhy::Tags, bOver);
	}
	if (FMath::Abs(Dz) >= (A.Level > 0 ? ApartDecksM : ApartM)) return Say(EOsdsCrossWhy::Heights, Dz > 0.0);
	if (A.Level == 0 && A.bFreeway != B.bFreeway)
	{
		constexpr double HigherM = 0.5; // the elevation model's noise on a road (estimate)
		return Say(EOsdsCrossWhy::Freeway, FMath::Abs(Dz) >= HigherM ? Dz > 0.0 : B.bFreeway);
	}
	if (OutWhy) *OutWhy = EOsdsCrossWhy::OneLevel;
	return EOsdsCross::Join;
}

bool FOsdsRoadNetwork::SeparatedAt(int32 A, double SA, int32 B, double SB) const
{
	if (!CrossingsOf.IsValidIndex(A)) return false;
	for (const int32 I : CrossingsOf[A])
	{
		const FOsdsCrossing& C = Crossings[I];
		if (C.bJoin) continue;
		if (C.Over == A && C.Under == B && FMath::Abs(SA - C.OverS) <= C.OverReachM && FMath::Abs(SB - C.UnderS) <= C.UnderReachM) return true;
		if (C.Over == B && C.Under == A && FMath::Abs(SB - C.OverS) <= C.OverReachM && FMath::Abs(SA - C.UnderS) <= C.UnderReachM) return true;
	}
	return false;
}

void FOsdsRoadNetwork::ResolveCrossings()
{
	// Named one by one: a whole namespace would be ambiguous with another file's constants in a unity build.
	using OsdsCrossingsImpl::CellM;
	using OsdsCrossingsImpl::EndM;
	using OsdsCrossingsImpl::MinSin;
	using OsdsCrossingsImpl::FreewaySin;
	using OsdsCrossingsImpl::FreewayEndM;
	using OsdsCrossingsImpl::SideM;
	using OsdsCrossingsImpl::SamePlaceM;
	using OsdsCrossingsImpl::Rounds;
	using OsdsCrossingsImpl::HeightAtS;
	using OsdsCrossingsImpl::LiftAtS;
	using OsdsCrossingsImpl::LevelAtS;
	using OsdsCrossingsImpl::Word;
	using OsdsCrossings::ClearM;
	using OsdsCrossings::DeckM;
	using OsdsCrossings::TruckM;
	using OsdsCrossings::KeepApartM;
	using OsdsCrossings::ApartM;
	using OsdsCrossings::ApartDecksM;
	using OsdsCrossings::MaxGrade;
	using OsdsCrossings::EasyGrade;
	using OsdsCrossings::FSide;
	using OsdsCrossings::Decide;
	Crossings.Reset();
	CrossingsOf.Reset();
	CrossingsOf.SetNum(Ribbons.Num());

	// 1. Where the centre lines cross.
	TMap<FIntPoint, TArray<TPair<int32, int32>>> Grid;
	for (int32 r = 0; r < Ribbons.Num(); ++r)
	{
		const TArray<FOsdsRibbonStation>& St = Ribbons[r].St;
		for (int32 i = 0; i + 1 < St.Num(); ++i)
		{
			const FVector2d A = St[i].C, D = St[i + 1].C - A;
			const double Length = D.Size();
			if (Length < 1e-6) continue;
			const int32 X0 = FMath::FloorToInt(FMath::Min(A.X, A.X + D.X) / CellM), X1 = FMath::FloorToInt(FMath::Max(A.X, A.X + D.X) / CellM);
			const int32 Y0 = FMath::FloorToInt(FMath::Min(A.Y, A.Y + D.Y) / CellM), Y1 = FMath::FloorToInt(FMath::Max(A.Y, A.Y + D.Y) / CellM);
			for (int32 y = Y0; y <= Y1; ++y)
			for (int32 x = X0; x <= X1; ++x)
			{
				TArray<TPair<int32, int32>>& Cell = Grid.FindOrAdd(FIntPoint(x, y));
				for (const TPair<int32, int32>& Seg : Cell)
				{
					if (Seg.Key == r) continue;
					const TArray<FOsdsRibbonStation>& Other = Ribbons[Seg.Key].St;
					const FVector2d B = Other[Seg.Value].C, E = Other[Seg.Value + 1].C - B;
					const double OtherLength = E.Size();
					const double Det = FVector2d::CrossProduct(D, E);
					const double Sin = OtherLength > 1e-6 ? FMath::Abs(Det) / (Length * OtherLength) : 0.0;
					if (Sin < MinSin) continue;
					const double T = FVector2d::CrossProduct(B - A, E) / Det, U = FVector2d::CrossProduct(B - A, D) / Det;
					if (T < 0.0 || T > 1.0 || U < 0.0 || U > 1.0) continue;
					const double SA = FMath::Lerp(St[i].S, St[i + 1].S, T);
					const double SB = FMath::Lerp(Other[Seg.Value].S, Other[Seg.Value + 1].S, U);
					bool bKnown = false;
					for (const int32 K : CrossingsOf[r])
					{
						const FOsdsCrossing& C = Crossings[K];
						bKnown |= (C.Over == r && C.Under == Seg.Key && FMath::Abs(C.OverS - SA) < SamePlaceM)
							|| (C.Under == r && C.Over == Seg.Key && FMath::Abs(C.UnderS - SA) < SamePlaceM);
					}
					if (bKnown) continue;
					const double EndA = FMath::Min(SA - St[0].S, St.Last().S - SA), EndB = FMath::Min(SB - Other[0].S, Other.Last().S - SB);
					// A road that ends here is joined to the other, not crossed by it.
					const bool bEnds = FMath::Min(EndA, EndB) <= EndM;
					const bool bFreewayRule = Sin >= FreewaySin && FMath::Min(EndA, EndB) >= FreewayEndM
						&& !Ribbons[r].bService && !Ribbons[Seg.Key].bService && !Ribbons[r].bTrack && !Ribbons[Seg.Key].bTrack;
					const FSide SideA{ LevelAtS(St, SA), HeightAtS(St, SA), bFreewayRule && St[i].bFreeway };
					const FSide SideB{ LevelAtS(Other, SB), HeightAtS(Other, SB), bFreewayRule && Other[Seg.Value].bFreeway };
					FOsdsCrossing C;
					const EOsdsCross What = bEnds ? EOsdsCross::Join : Decide(SideA, SideB, &C.Why);
					const bool bOver = What != EOsdsCross::Under;
					const double Cos = FMath::Sqrt(FMath::Max(0.0, 1.0 - Sin * Sin));
					const double ReachA = (Other[Seg.Value].HalfW + St[i].HalfW * Cos) / Sin + SideM;
					const double ReachB = (St[i].HalfW + Other[Seg.Value].HalfW * Cos) / Sin + SideM;
					C.bJoin = What == EOsdsCross::Join;
					C.Over = bOver ? r : Seg.Key;
					C.Under = bOver ? Seg.Key : r;
					C.OverS = bOver ? SA : SB;
					C.UnderS = bOver ? SB : SA;
					C.OverReachM = bOver ? ReachA : ReachB;
					C.UnderReachM = bOver ? ReachB : ReachA;
					C.P = A + D * T;
					const int32 New = Crossings.Add(C);
					CrossingsOf[r].Add(New);
					CrossingsOf[Seg.Key].Add(New);
				}
				Cell.Emplace(r, i);
			}
		}
	}
	if (Crossings.IsEmpty()) return;

	// 2. Raise what is too low, the lower levels first; a raised deck may then be too near the next one up.
	// The rise is kept in LiftM, beside the heights, until all of it is settled.
	auto Now = [this](int32 R, double S) { return HeightAtS(Ribbons[R].St, S) + LiftAtS(Ribbons[R].St, S); };
	auto GapOf = [&Now](const FOsdsCrossing& C) { return Now(C.Over, C.OverS) - Now(C.Under, C.UnderS); };
	// Free road on each side of the crossing: to the ribbon's end, or to the first place where another road meets it.
	auto RoomOf = [this](const FOsdsCrossing& C, double (&OutRoom)[2])
	{
		const TArray<FOsdsRibbonStation>& St = Ribbons[C.Over].St;
		double Stop[2] = { St[0].S, St.Last().S };
		auto Hold = [&](double S) { if (S < C.OverS) Stop[0] = FMath::Max(Stop[0], S); else Stop[1] = FMath::Min(Stop[1], S); };
		for (const int32 K : CrossingsOf[C.Over])
		{
			const FOsdsCrossing& J = Crossings[K];
			if (J.bJoin) Hold(J.Over == C.Over ? J.OverS : J.UnderS);
		}
		for (int32 o = 0; o < Ribbons.Num(); ++o)
		{
			if (o == C.Over) continue;
			for (int32 End = 0; End < 2; ++End)
			{
				const FOsdsRibbonStation& E = End == 0 ? Ribbons[o].St[0] : Ribbons[o].St.Last();
				double Best = TNumericLimits<double>::Max();
				int32 At = INDEX_NONE;
				for (int32 i = 0; i < St.Num(); ++i)
				{
					const double DistSq = FVector2d::DistSquared(St[i].C, E.C);
					if (DistSq < Best) { Best = DistSq; At = i; }
				}
				if (At == INDEX_NONE || Best > FMath::Square(St[At].HalfW + E.HalfW)) continue;
				if (FMath::Abs(St[At].HC - E.HC) >= ApartM || SeparatedAt(C.Over, St[At].S, o, E.S)) continue;
				Hold(St[At].S);
			}
		}
		OutRoom[0] = FMath::Max(0.0, C.OverS - C.OverReachM - Stop[0]);
		OutRoom[1] = FMath::Max(0.0, Stop[1] - C.OverS - C.OverReachM);
	};
	TArray<int32> Order;
	for (int32 K = 0; K < Crossings.Num(); ++K) if (!Crossings[K].bJoin) Order.Add(K);
	TArray<int32> LevelOf;
	LevelOf.SetNumZeroed(Crossings.Num());
	for (const int32 K : Order) LevelOf[K] = LevelAtS(Ribbons[Crossings[K].Over].St, Crossings[K].OverS);
	Order.StableSort([&LevelOf](int32 L, int32 R) { return LevelOf[L] < LevelOf[R]; });
	// Only a mapped bridge is raised, or the road the freeway rule makes one: never a race track or plain ground.
	auto Rises = [this, &LevelOf](int32 K)
	{
		const FOsdsCrossing& C = Crossings[K];
		const FOsdsRibbon& Over = Ribbons[C.Over];
		return !Over.bTrack && !Over.bOnOval && (LevelOf[K] > 0 || C.Why == EOsdsCrossWhy::Freeway);
	};
	// A pair that ends up too close joins, and a join is a place no climb may move. So all climbs are then worked out
	// anew from none. Each pass but the last adds a join, so it ends.
	for (bool bAgain = true; bAgain;)
	{
		bAgain = false;
		for (const int32 K : Order) for (FOsdsRibbonStation& St : Ribbons[Crossings[K].Over].St) St.LiftM = 0.0;
		TArray<FVector2d> RoomAt; // per crossing: free road before and after it, under 0 until it is asked for
		RoomAt.Init(FVector2d(-1.0, -1.0), Crossings.Num());
		for (int32 Round = 0; Round < Rounds; ++Round)
		{
			bool bMoved = false;
			for (const int32 K : Order)
			{
				const FOsdsCrossing& C = Crossings[K];
				if (C.bJoin || !Rises(K)) continue;
				const double Need = ClearM - GapOf(C);
				if (Need <= 0.01) continue;
				if (RoomAt[K].X < 0.0)
				{
					double Room[2];
					RoomOf(C, Room);
					RoomAt[K] = FVector2d(Room[0], Room[1]);
				}
				TArray<FOsdsRibbonStation>& Stations = Ribbons[C.Over].St;
				// A smoothstep's steepest slope is 1.5 x rise / length.
				const double Most = FMath::Min(RoomAt[K].X, RoomAt[K].Y) * MaxGrade / 1.5;
				// The whole climb, with what the road has here already: never one climb on top of another. The higher of
				// two climbs at each place is no steeper than the steeper one; their sum is.
				const double Has = LiftAtS(Stations, C.OverS), Rise = FMath::Min(Has + Need, Most);
				if (Rise <= Has + 0.01) continue;
				const double Easy = 1.5 * Rise / EasyGrade;
				const double Length[2] = { FMath::Min(RoomAt[K].X, Easy), FMath::Min(RoomAt[K].Y, Easy) };
				for (FOsdsRibbonStation& St : Stations)
				{
					const double Past = FMath::Abs(St.S - C.OverS) - C.OverReachM;
					const double Up = Past <= 0.0 ? Rise : Rise * (1.0 - FMath::SmoothStep(0.0, FMath::Max(Length[St.S < C.OverS ? 0 : 1], 0.01), Past));
					St.LiftM = FMath::Max(St.LiftM, Up);
				}
				bMoved = true;
			}
			if (!bMoved) break;
		}
		for (const int32 K : Order)
		{
			FOsdsCrossing& C = Crossings[K];
			// Rather one level than a deck in the way of the cars under it.
			if (C.bJoin || GapOf(C) >= (C.Why == EOsdsCrossWhy::Heights && !Rises(K) ? ApartDecksM : KeepApartM)) continue;
			C.bJoin = true;
			C.Why = EOsdsCrossWhy::NoRoom;
			bAgain = true;
		}
	}

	// 3. What stands: it is counted, and an untagged overpass becomes a bridge with a deck, rails and piers.
	int32 Separate = 0, Joined = 0, Raised = 0, NoRoom = 0, Low = 0;
	double Most = 0.0;
	for (FOsdsCrossing& C : Crossings)
	{
		C.GapM = GapOf(C);
		C.RaisedM = LiftAtS(Ribbons[C.Over].St, C.OverS);
		C.bLow = !C.bJoin && C.GapM - DeckM < TruckM;
		if (C.bJoin) { C.Why == EOsdsCrossWhy::NoRoom ? ++NoRoom : ++Joined; }
		else
		{
			++Separate;
			if (C.bLow) ++Low;
			if (C.RaisedM > 0.0) { ++Raised; Most = FMath::Max(Most, C.RaisedM); }
			if (C.Why == EOsdsCrossWhy::Freeway)
			{
				for (FOsdsRibbonStation& St : Ribbons[C.Over].St)
				{
					if (FMath::Abs(St.S - C.OverS) > C.OverReachM) continue;
					St.bBridge = true;
					St.Level = 1;
				}
			}
		}
		if (C.RaisedM > 0.0 || C.bLow || C.Why == EOsdsCrossWhy::NoRoom || C.Why == EOsdsCrossWhy::WrongTags || C.Why == EOsdsCrossWhy::Freeway)
		{
			UE_LOG(LogOsdsCrossings, Verbose, TEXT("crossing at (%.0f, %.0f) m: %s %s %s %s %s, %s; %.1f m apart, raised %.1f m%s"), C.P.X, C.P.Y,
				*Ribbons[C.Over].Class, *Ribbons[C.Over].Name, C.bJoin ? TEXT("joins") : TEXT("over"), *Ribbons[C.Under].Class, *Ribbons[C.Under].Name,
				Word(C.Why), C.GapM, C.RaisedM, C.bLow ? TEXT(", too low for a truck") : TEXT(""));
		}
	}
	for (FOsdsRibbon& Ribbon : Ribbons)
	{
		for (FOsdsRibbonStation& St : Ribbon.St)
		{
			if (St.LiftM <= 0.0) continue;
			St.Z += St.LiftM;
			for (int32 c = 0; c < 5; ++c) St.Column(c) += St.LiftM;
		}
	}
	UE_LOG(LogOsdsCrossings, Display, TEXT("crossings: %d over and under (%d raised, at most %.1f m; %d too low for a truck), %d on one level, %d bridges joined for want of room"),
		Separate, Raised, Most, Low, Joined, NoRoom);
}

// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsMapLabels.h"

#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTracks.h"

namespace OsdsMapLabels
{
	namespace
	{
		// All four numbers are tuning (estimate): chosen by looking at frames, not measured.
		/** Anchors lie this far apart along a road (m): a label slides along its street, then hands over to the next anchor. */
		constexpr double AnchorSpacingM = 40.0;
		/** A label counts as lying on the road while the road stays within this many metres of its straight line. */
		constexpr double StraightToleranceM = 3.0;
		constexpr double PlateGapPx = 4.0;
		constexpr double RimMarginPx = 3.0;

		int32 PlaceClassWeight(const FString& Class)
		{
			if (Class == TEXT("city")) return 9;
			if (Class == TEXT("town")) return 8;
			if (Class == TEXT("village")) return 7;
			if (Class == TEXT("suburb") || Class == TEXT("quarter")) return 6;
			if (Class == TEXT("neighbourhood") || Class == TEXT("neighborhood")) return 5;
			return 3;
		}

		/** The straight run (m) round the polyline's arc position S: how far each way the road stays within the tolerance of its tangent there. */
		double StraightRun(const FOsdsRibbon& Ribbon, int32 Seg, const FVector2d& At, const FVector2d& Dir)
		{
			auto Deviation = [&](const FVector2d& P) { return FMath::Abs(FVector2d::CrossProduct(P - At, Dir)); };
			double Run = 0.0;
			// Forward from the anchor's segment end, then backward from its start.
			FVector2d Prev = At;
			for (int32 i = Seg + 1; i < Ribbon.St.Num(); ++i)
			{
				const FVector2d& P = Ribbon.St[i].C;
				if (Deviation(P) > StraightToleranceM) break;
				Run += FVector2d::Distance(Prev, P);
				Prev = P;
			}
			Prev = At;
			for (int32 i = Seg; i >= 0; --i)
			{
				const FVector2d& P = Ribbon.St[i].C;
				if (Deviation(P) > StraightToleranceM) break;
				Run += FVector2d::Distance(Prev, P);
				Prev = P;
			}
			return Run;
		}

		struct FBox
		{
			FVector2D Centre;
			FVector2D AxisX;   // unit, along the text
			FVector2D AxisY;
			FVector2D Half;
		};

		FBox BoxOf(const FPlaced& L, double Grow)
		{
			const double A = FMath::DegreesToRadians(static_cast<double>(L.AngleDeg));
			FBox B;
			B.Centre = L.Centre;
			B.AxisX = FVector2D(FMath::Cos(A), FMath::Sin(A));
			B.AxisY = FVector2D(-B.AxisX.Y, B.AxisX.X);
			B.Half = L.Size * 0.5 + FVector2D(Grow, Grow);
			return B;
		}

		double ProjectedRadius(const FBox& B, const FVector2D& Axis)
		{
			return B.Half.X * FMath::Abs(FVector2D::DotProduct(B.AxisX, Axis)) + B.Half.Y * FMath::Abs(FVector2D::DotProduct(B.AxisY, Axis));
		}

		bool Separated(const FBox& A, const FBox& B)
		{
			const FVector2D D = B.Centre - A.Centre;
			for (const FVector2D& Axis : { A.AxisX, A.AxisY, B.AxisX, B.AxisY })
			{
				if (FMath::Abs(FVector2D::DotProduct(D, Axis)) > ProjectedRadius(A, Axis) + ProjectedRadius(B, Axis)) return true;
			}
			return false;
		}

		struct FFit
		{
			FPlaced Label;
			double DistToCentre = 0.0;
			int32 Rank = 0;
			bool bChosenBefore = false;
		};
	}

	FZoomRule RuleForZoom(int32 Zoom)
	{
		// Fewer names the wider the map: a 200 m map names its streets; a 2 km map names the highways and the towns.
		FZoomRule R;
		switch (FMath::Clamp(Zoom, 0, 4))
		{
		case 0: R.MaxPlaces = 2; R.MaxRoutes = 3; R.MaxStreets = 6; R.MinStreetRank = 0; break;
		case 1: R.MaxPlaces = 2; R.MaxRoutes = 3; R.MaxStreets = 5; R.MinStreetRank = 0; break;
		case 2: R.MaxPlaces = 2; R.MaxRoutes = 3; R.MaxStreets = 4; R.MinStreetRank = 3; break;
		case 3: R.MaxPlaces = 2; R.MaxRoutes = 2; R.MaxStreets = 2; R.MinStreetRank = 4; break;
		default: R.MaxPlaces = 2; R.MaxRoutes = 2; R.MaxStreets = 1; R.MinStreetRank = 5; break;
		}
		return R;
	}

	FString Abbreviate(const FString& Street)
	{
		// Street types and directions: USPS Publication 28, Appendix C1 and B.
		static const TMap<FString, FString> Words = {
			{ TEXT("Street"), TEXT("St") }, { TEXT("Avenue"), TEXT("Ave") }, { TEXT("Boulevard"), TEXT("Blvd") }, { TEXT("Drive"), TEXT("Dr") },
			{ TEXT("Road"), TEXT("Rd") }, { TEXT("Lane"), TEXT("Ln") }, { TEXT("Highway"), TEXT("Hwy") }, { TEXT("Parkway"), TEXT("Pkwy") },
			{ TEXT("Court"), TEXT("Ct") }, { TEXT("Place"), TEXT("Pl") }, { TEXT("Terrace"), TEXT("Ter") }, { TEXT("Circle"), TEXT("Cir") },
			{ TEXT("Trail"), TEXT("Trl") }, { TEXT("Expressway"), TEXT("Expy") }, { TEXT("North"), TEXT("N") }, { TEXT("South"), TEXT("S") },
			{ TEXT("East"), TEXT("E") }, { TEXT("West"), TEXT("W") }, { TEXT("Northeast"), TEXT("NE") }, { TEXT("Northwest"), TEXT("NW") },
			{ TEXT("Southeast"), TEXT("SE") }, { TEXT("Southwest"), TEXT("SW") } };
		TArray<FString> Parts;
		Street.ParseIntoArray(Parts, TEXT(" "), true);
		if (Parts.Num() < 2) return Street;
		// The street type is the last word, a direction the first or last; a name made of one word and its type stays whole.
		const int32 Last = Parts.Num() - 1;
		if (const FString* Short = Words.Find(Parts[Last])) Parts[Last] = *Short;
		// Only a leading direction shortens ("North Main Street" -> "N Main St"); "Trail Ridge Road" keeps its first word.
		static const TSet<FString> Directions = { TEXT("North"), TEXT("South"), TEXT("East"), TEXT("West"), TEXT("Northeast"), TEXT("Northwest"), TEXT("Southeast"), TEXT("Southwest") };
		if (Parts.Num() > 2 && Directions.Contains(Parts[0]))
		{
			Parts[0] = Words[Parts[0]];
		}
		return FString::Join(Parts, TEXT(" "));
	}

	void BuildTileCandidates(const FOsdsTileBuild& Build, FIntPoint Tile, TArray<FCandidate>& Out)
	{
		const uint64 TileKey = static_cast<uint64>(GetTypeHash(Tile)) << 32;
		const TArray<FOsdsRibbon>& Ribbons = Build.Roads.Ribbons;
		// At a curated track every racing surface has the city and state, not the map's way name.
		double TileLon = 0.0, TileLat = 0.0;
		OsdsGeo::TileToLonLat(FVector2d(Tile.X + 0.5, Tile.Y + 0.5), TileLon, TileLat);
		const FOsdsTrack* Venue = OsdsTracks::Near(TileLon, TileLat);
		for (int32 r = 0; r < Ribbons.Num(); ++r)
		{
			const FOsdsRibbon& Ribbon = Ribbons[r];
			if (Ribbon.St.Num() < 2 || (Ribbon.Name.IsEmpty() && Ribbon.Ref.IsEmpty())) continue;
			const double S0 = Ribbon.St[0].S, S1 = Ribbon.St.Last().S;
			if (S1 - S0 < 8.0) continue;
			const int32 Count = FMath::Max(1, FMath::FloorToInt((S1 - S0) / AnchorSpacingM));
			int32 Seg = 0;
			for (int32 k = 0; k < Count; ++k)
			{
				const double S = S0 + (S1 - S0) * (k + 0.5) / Count;
				while (Seg + 2 < Ribbon.St.Num() && Ribbon.St[Seg + 1].S < S) ++Seg;
				const FOsdsRibbonStation& A = Ribbon.St[Seg];
				const FOsdsRibbonStation& B = Ribbon.St[Seg + 1];
				const double Span = FMath::Max(B.S - A.S, 0.001);
				const FVector2d At = FMath::Lerp(A.C, B.C, FMath::Clamp((S - A.S) / Span, 0.0, 1.0));
				const FVector2d Dir = (B.C - A.C).GetSafeNormal();
				if (Dir.IsNearlyZero()) continue;
				const double Run = StraightRun(Ribbon, Seg, At, Dir);
				FCandidate C;
				C.CentreM = At;
				C.RoadAngle = FMath::Atan2(Dir.Y, Dir.X);
				C.RunM = Run;
				C.Rank = Ribbon.Rank;
				C.bHasRef = !Ribbon.Ref.IsEmpty();
				C.Id = TileKey | (static_cast<uint64>(r) * 256u + static_cast<uint64>(FMath::Min(k, 255)));
				if (!Ribbon.Name.IsEmpty())
				{
					C.Text = !Ribbon.bTrack ? Abbreviate(OsdsTracks::Shown(Ribbon.Name)) : Venue && !Ribbon.bPit ? Venue->Place : OsdsTracks::Shown(Ribbon.Name);
					C.Kind = EKind::Street;
					Out.Add(C);
				}
				if (!Ribbon.Ref.IsEmpty())
				{
					C.Text = Ribbon.Ref;
					C.Kind = EKind::Route;
					C.Id ^= 0x8000000000000000ull;
					Out.Add(C);
				}
			}
		}
		for (int32 p = 0; p < Build.MapPlaces.Num(); ++p)
		{
			const FOsdsMapPlace& Place = Build.MapPlaces[p];
			if (Place.Unit.X < 0.0 || Place.Unit.Y < 0.0 || Place.Unit.X >= 1.0 || Place.Unit.Y >= 1.0) continue;
			FCandidate C;
			C.Text = OsdsTracks::Shown(Place.Name);
			C.Kind = EKind::Place;
			C.Rank = PlaceClassWeight(Place.Class) * 10 + FMath::Clamp(10 - Place.Rank, 0, 9);
			C.CentreM = Place.Unit * Build.TileSizeM;
			C.RunM = 1.0e9;
			C.Id = TileKey | (0x40000000ull + static_cast<uint64>(p));
			Out.Add(C);
		}
	}

	bool Overlap(const FPlaced& A, const FPlaced& B, double Gap)
	{
		return !Separated(BoxOf(A, Gap * 0.5), BoxOf(B, Gap * 0.5));
	}

	bool InsideDisc(const FPlaced& L, const FVector2D& Centre, double Radius)
	{
		const FBox B = BoxOf(L, 0.0);
		for (const double Sx : { -1.0, 1.0 })
		{
			for (const double Sy : { -1.0, 1.0 })
			{
				const FVector2D Corner = B.Centre + B.AxisX * (B.Half.X * Sx) + B.AxisY * (B.Half.Y * Sy);
				if (FVector2D::Distance(Corner, Centre) > Radius) return false;
			}
		}
		return true;
	}

	void Layout(const TArray<FCandidate>& Candidates, const FView& View, int32 Zoom, FMeasure Measure, FLayoutState& State, TArray<FPlaced>& Out)
	{
		Out.Reset();
		const FZoomRule Rule = RuleForZoom(Zoom);
		const double RangeM = View.Radius * 1.15 / FMath::Max(View.PxPerM, 1.0e-6);
		// Every spot that fits, grouped by its text: a street is named once.
		TMap<FString, TArray<FFit>> Groups;
		for (const FCandidate& C : Candidates)
		{
			if (FVector2D::DistSquared(C.CentreM, View.CarM) > RangeM * RangeM) continue;
			if (C.Kind == EKind::Street && (C.Rank < Rule.MinStreetRank || (C.bHasRef && Zoom >= Rule.NameYieldsToRefFrom))) continue;
			if (C.Kind == EKind::Route && C.Rank < Rule.MinStreetRank - 1) continue;
			FFit Fit;
			FPlaced& L = Fit.Label;
			L.Text = C.Text;
			L.Kind = C.Kind;
			L.Id = C.Id;
			L.Size = Measure(C.Text, C.Kind);
			// Street names lie along the road and need a straight run; plates and places stand upright and do not.
			if (C.Kind == EKind::Street && C.RunM < L.Size.X / View.PxPerM) continue;
			L.Centre = View.ToScreen(C.CentreM);
			// Route numbers stay upright, like a sign; street names lie along their road.
			if (C.Kind == EKind::Street)
			{
				const FVector2D D(FMath::Cos(C.RoadAngle), FMath::Sin(C.RoadAngle));
				const FVector2D Screen(FVector2D::DotProduct(D, View.Right), -FVector2D::DotProduct(D, View.Forward));
				double Deg = FMath::RadiansToDegrees(FMath::Atan2(Screen.Y, Screen.X));
				if (Deg > 90.0) Deg -= 180.0;
				if (Deg <= -90.0) Deg += 180.0;
				L.AngleDeg = static_cast<float>(Deg);
			}
			if (!InsideDisc(L, View.Centre, View.Radius - RimMarginPx)) continue;
			bool bKeep = true;
			// Not over the car's arrow.
			{
				const FBox B = BoxOf(L, View.CarKeepClearPx);
				const FVector2D D = View.CarAt - B.Centre;
				if (FMath::Abs(FVector2D::DotProduct(D, B.AxisX)) <= B.Half.X && FMath::Abs(FVector2D::DotProduct(D, B.AxisY)) <= B.Half.Y) continue;
			}
			for (const TPair<FVector2D, double>& Mark : View.KeepClear)
			{
				const FBox B = BoxOf(L, Mark.Value);
				const FVector2D D = Mark.Key - B.Centre;
				if (FMath::Abs(FVector2D::DotProduct(D, B.AxisX)) <= B.Half.X && FMath::Abs(FVector2D::DotProduct(D, B.AxisY)) <= B.Half.Y) { bKeep = false; break; }
			}
			if (!bKeep) continue;
			Fit.DistToCentre = FVector2D::Distance(L.Centre, View.Centre);
			Fit.Rank = C.Rank;
			const uint64* Before = State.Chosen.Find(C.Text);
			Fit.bChosenBefore = Before && *Before == C.Id;
			Groups.FindOrAdd(C.Text).Add(MoveTemp(Fit));
		}

		struct FGroup { FString Text; EKind Kind; int32 Rank; bool bKept; double Dist; TArray<FFit>* Fits; };
		TArray<FGroup> Order;
		for (TPair<FString, TArray<FFit>>& Pair : Groups)
		{
			TArray<FFit>& Fits = Pair.Value;
			Fits.Sort([](const FFit& A, const FFit& B)
			{
				if (A.bChosenBefore != B.bChosenBefore) return A.bChosenBefore;
				return A.DistToCentre < B.DistToCentre;
			});
			Order.Add({ Pair.Key, Fits[0].Label.Kind, Fits[0].Rank, Fits[0].bChosenBefore, Fits[0].DistToCentre, &Fits });
		}
		Order.Sort([](const FGroup& A, const FGroup& B)
		{
			if (A.Kind != B.Kind) return static_cast<uint8>(A.Kind) < static_cast<uint8>(B.Kind);
			if (A.Rank != B.Rank) return A.Rank > B.Rank;
			if (A.bKept != B.bKept) return A.bKept;
			if (A.Dist != B.Dist) return A.Dist < B.Dist;
			return A.Text < B.Text;
		});

		int32 Used[3] = { 0, 0, 0 };
		const int32 Budget[3] = { Rule.MaxPlaces, Rule.MaxRoutes, Rule.MaxStreets };
		State.Chosen.Reset();
		for (const FGroup& G : Order)
		{
			const int32 K = static_cast<int32>(G.Kind);
			if (Used[K] >= Budget[K]) continue;
			for (const FFit& Fit : *G.Fits)
			{
				bool bFree = true;
				for (const FPlaced& Other : Out)
				{
					if (Overlap(Fit.Label, Other, PlateGapPx)) { bFree = false; break; }
				}
				if (!bFree) continue;
				Out.Add(Fit.Label);
				State.Chosen.Add(G.Text, Fit.Label.Id);
				++Used[K];
				break;
			}
		}
	}

	bool PickRoadHere(const TArray<FRoadTouch>& Touches, FRoadHere& Out)
	{
		Out = FRoadHere();
		double BestScore = TNumericLimits<double>::Max();
		for (const FRoadTouch& Touch : Touches)
		{
			const bool bUnder = Touch.bUnder;
			const bool bRacing = Touch.bTrack && !Touch.bPit;
			const bool bNamed = !Touch.Name.IsEmpty() || !Touch.Ref.IsEmpty();
			// More than every other term together: what is under the car wins.
			double Score = Touch.OffM + (bUnder ? 0.0 : 20.0);
			// The racing surface lies over its pit lane and the access roads.
			if (!(bUnder && bRacing) && !bNamed) Score += 3.0;
			if (bUnder && bRacing) Score -= 3.0;
			// At a junction the road the car points along is the one it is on.
			if (Touch.bAlong) Score -= 2.0;
			if (Score < BestScore)
			{
				BestScore = Score;
				Out.Name = Touch.Name;
				Out.Ref = Touch.Ref;
				Out.OffM = Touch.OffM;
				Out.bOnTrack = bRacing && bUnder;
			}
		}
		return Out.IsValid() || Out.bOnTrack;
	}

	void NameOnTrack(double Lon, double Lat, FRoadHere& InOut)
	{
		if (!InOut.bOnTrack)
		{
			InOut.Name = OsdsTracks::Shown(InOut.Name);  // a pit lane or a service road with the venue's name
			return;
		}
		if (const FOsdsTrack* Track = OsdsTracks::At(Lon, Lat))
		{
			// A track found in the map can have no name of its own ("Oval track") or be named after its pit lane.
			const bool bPlain = Track->bMapped && (Track->Name == TEXT("Oval track") || Track->Name == TEXT("Race track") || OsdsTracks::IsPitName(Track->Name));
			if (!bPlain) InOut.Name = Track->Name;
		}
		else if (const FOsdsTrack* Venue = OsdsTracks::Near(Lon, Lat))
		{
			InOut.Name = Venue->Place;  // another racing surface of a curated track's grounds
		}
	}

	// A ribbon is under the car within this much of a station segment's ends (m). Project measures along the turning
	// station normal, so in a curve a point on the ribbon is off by about its lateral offset x half the segment's turn:
	// 0.5 m at 7 m out on a 15 m radius with 2 m stations.
	static constexpr double UnderAlongM = 1.0;

	bool FindRoadHere(const TArray<FRoadSource>& Sources, const FVector2D& CarM, const FVector2D& Forward, FRoadHere& Out)
	{
		TArray<FRoadTouch> Touches;
		for (const FRoadSource& Source : Sources)
		{
			if (!Source.Roads) continue;
			const FVector2d P = CarM - Source.OriginM;
			TArray<TPair<int32, int32>> Segments;
			Source.Roads->GatherSegments(P, 16.0, Segments);
			for (const TPair<int32, int32>& Seg : Segments)
			{
				if (!Source.Roads->Ribbons.IsValidIndex(Seg.Key)) continue;
				const FOsdsRibbon& Ribbon = Source.Roads->Ribbons[Seg.Key];
				if (!Ribbon.St.IsValidIndex(Seg.Value + 1)) continue;
				const FOsdsRoadHit Hit = Source.Roads->Project(Seg.Key, Seg.Value, P);
				const double Off = FMath::Max(0.0, FMath::Abs(Hit.Lateral) - Hit.HalfW) + FMath::Abs(Hit.Along);
				if (Off > 8.0) continue;
				const FVector2D T(Ribbon.St[Seg.Value].T.X, Ribbon.St[Seg.Value].T.Y);
				const bool bUnder = FMath::Abs(Hit.Lateral) <= Hit.HalfW && FMath::Abs(Hit.Along) < UnderAlongM;
				Touches.Add({ Ribbon.Name, Ribbon.Ref, Off, bUnder, FMath::Abs(FVector2D::DotProduct(T, Forward)) > 0.7, Ribbon.bTrack, Ribbon.bPit });
			}
		}
		return PickRoadHere(Touches, Out);
	}
}

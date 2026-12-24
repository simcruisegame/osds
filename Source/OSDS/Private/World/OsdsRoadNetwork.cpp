// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsRoadNetwork.h"

#include "HAL/IConsoleManager.h"
#include "World/OsdsGeo.h"
#include "World/OsdsSeamWeb.h"
#include "World/OsdsTileBuilder.h"
#include "OsdsStreetFronts.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTracks.h"
#include "World/OsdsTransitions.h"

#include <limits>

namespace
{
	TAutoConsoleVariable<int32> CVarDividedParking(TEXT("osds.World.DividedParking"), 1,
		TEXT("Parking on a divided road. 1: none on the side that faces the other half (the median's); 0: on both sides of each half, as any one-way street (4.2). Tiles built after the change."));

	constexpr double LapShareMin = 0.5;      // a raceway ribbon with less of itself on the oval's loop is not the lap (estimate)
	constexpr double LapStrayM = 2.5;        // ... nor one whose line is on average further than this from the mapped line (estimate)
	// A street is cut at an oval's surface (paved_joins venue_clear_m). With the Seam Web it runs on until both its edges are
	// this far under the lap's bottom edge, which cuts it there. The lap that is drawn can lie 0.8 m off the curated
	// edge this is measured from (Daytona, OsdsTracks::ApronAt); 0.4 m more (estimate).
	constexpr double VenueUnderM = 1.2;
	constexpr double VenueBridgeM = 30.0;    // ... but not on a bridge over the track, nor this far along its approaches (estimate)
	constexpr double MergeM = 2.0;            // endpoint tolerance when chaining (road-grade.mjs MERGE)
	constexpr double JoinLevelM = 3.0;        // roads more than this apart in height cross, they do not join
	constexpr double JoinDeckLevelM = 1.0;    // a road off a bridge joins a deck only this close in height (a ramp deck 2.7 m over I-285 at Doraville tilted the motorway's edge up to it)
	constexpr double SigmaM = 16.0;           // profile fit (road-grade.mjs SIGMA)
	constexpr double TukeyScale = 3.5;
	constexpr double SharedFadeM = 60.0;      // a bank's rise eases out toward a shared carriageway over this (estimate)
	constexpr double RiseClearSigmaM = 20.0;  // smooths the ground a bank must clear (estimate)
	constexpr double RiseSigmaM = 6.0;        // smooths the elevation model's noise out of a bank's rise (estimate)
	constexpr double TrackSigmaM = 40.0;      // profile fit on a race track (estimate)
	constexpr double FilletMaxM = 1.0;        // largest plan offset from a mapped vertex on gentle bends (edge-authority)
	constexpr double FilletClearance = 1.15;  // a sharp bend gets a radius this many times the ribbon's outer half width
	constexpr double PinSpanM = 30.0;         // boundary pin fade (and superelevation run-out)
	constexpr double JoinFadeM = 15.0;        // RoadSurface.gd JOIN_FADE_M
	constexpr double TrackJoinFadeM = 45.0;   // the same on a race track (estimate)
	constexpr double JoinProtectM = 10.0;     // joins fade out this close to a pinned boundary end
	constexpr double JoinReleaseM = 4.0;      // a road held down to a crossing road's edge comes back to its own height over this (estimate)
	constexpr double JoinStepM = 0.5;         // station spacing where ribbons overlap
	constexpr double SeamClearM = 0.02;       // a seam section's lowest edge over the shared ground
	constexpr double LapBlendM = 40.0;        // a lap's end eases to its start's height over this (estimate)
	constexpr double PadMaxRadiusM = 16.0;    // closed rings up to this size are turnaround pads
	constexpr int32 PadSegments = 32;
	constexpr double JoinEdgeMarginM = 1.0;   // a lower ribbon stays under a higher one's edge this far out
	constexpr double CornerSplitDeg = 55.0;   // a sharper bend the fillet cannot round for the whole section is a corner
	constexpr double WidthTaperM = 10.0;      // road-grade.mjs WIDTH_TAPER
	constexpr double PlanSigmaM = 4.0;        // plan-view smoothing of the mapped centreline
	constexpr double PlanEndM = 6.0;          // chain ends keep their exact point and direction
	constexpr double ContractBlendM = 10.0;   // a seam end takes the neighbour's direction and width over this
	constexpr double BoundaryEps = 1e-3;      // m: a point this near the edge lies on it
	constexpr double DeckFaceWindowM = 2.5;   // a deck within this of a road under it stands its parapet or slab in a car's way (0.85 over, 1.2 under the deck)

	// Kerb evidence (RoadSurface.gd classify_edges).
	constexpr double KerbSidewalkMinM = 0.3;
	constexpr double KerbSidewalkMaxM = 12.0;
	constexpr double KerbParallel = 0.93;
	constexpr int32 KerbFillStations = 5;
	constexpr int32 KerbMinStations = 5;
	constexpr double TownCellM = 50.0;
	constexpr int32 TownBuildings = 15;
	constexpr double KerbCornerM = 40.0; // estimate

	/** A sidewalk that stops a few metres short of the corner runs on to it (4.2): a flush town edge of up to KerbCornerM
	 *  between a kerb and a junction's cut becomes kerb. True when anything changed. */
	bool KerbToCorners(const TArray<FOsdsRibbonStation>& St, FOsdsRibbonSide& RS, bool bNever)
	{
		if (bNever) return false;
		const int32 N = St.Num();
		bool bChanged = false;
		for (int32 i = 0; i < N;)
		{
			if (RS.Cut[i] || RS.Edge[i] != EOsdsRoadEdge::Town || St[i].bBridge) { ++i; continue; }
			int32 j = i;
			while (j + 1 < N && !RS.Cut[j + 1] && RS.Edge[j + 1] == EOsdsRoadEdge::Town && !St[j + 1].bBridge) ++j;
			const bool bKerbBefore = i > 0 && !RS.Cut[i - 1] && RS.Edge[i - 1] == EOsdsRoadEdge::Kerb;
			const bool bKerbAfter = j + 1 < N && !RS.Cut[j + 1] && RS.Edge[j + 1] == EOsdsRoadEdge::Kerb;
			const bool bCutBefore = i > 0 && RS.Cut[i - 1], bCutAfter = j + 1 < N && RS.Cut[j + 1];
			if (((bKerbBefore && bCutAfter) || (bCutBefore && bKerbAfter)) && St[j].S - St[i].S <= KerbCornerM)
			{
				const float Walk = RS.SidewalkM[bKerbBefore ? i - 1 : j + 1];
				for (int32 k = i; k <= j; ++k) { RS.Edge[k] = EOsdsRoadEdge::Kerb; RS.SidewalkM[k] = Walk; }
				bChanged = true;
			}
			i = j + 1;
		}
		return bChanged;
	}

	double Smooth01(double T)
	{
		T = FMath::Clamp(T, 0.0, 1.0);
		return T * T * (3.0 - 2.0 * T);
	}

	double Cross2(const FVector2d& A, const FVector2d& B) { return A.X * B.Y - A.Y * B.X; }

	double DesignSpeedKmh(const FString& Class)
	{
		if (Class == TEXT("motorway") || Class == TEXT("trunk")) return 90.0;
		if (Class == TEXT("primary") || Class == TEXT("secondary")) return 60.0;
		// County and rural roads bank their bends too (AASHTO Green Book 3.3: e max 4-8 % on
		// rural roads at their 50-70 km/h design speeds); residential streets and service ways
		// keep a normal crown (low-speed urban streets, AASHTO 3.3.6).
		if (Class == TEXT("tertiary")) return 55.0;
		if (Class == TEXT("unclassified")) return 45.0;
		return 0.0;
	}

	struct FPiece
	{
		TArray<FVector2d> P;
		TArray<double> S;
		double Length = 0.0;
		double WidthM = 8.0;
		int32 OneWay = 0;
		int32 Lanes = 0;
		int32 Rank = 0;
		FString Class;
		FString Name;
		FString Ref;
		int32 Contract[2] = { INDEX_NONE, INDEX_NONE }; // neighbour seam end each piece end was snapped to
		bool bBridge = false;
		bool bSeamBridge = false; // an end snapped to a neighbour's bridge-deck end: the deck continues here (N4/H4)
		bool bUnpaved = false;
		int32 Level = 0;
		bool bFreeway = false;
	};

	struct FPart
	{
		int32 Piece = 0;
		bool bReversed = false;
		double Offset = 0.0;
	};

	bool BridgeDeckHeightAt(const FOsdsTileData& Tile, double Side, const FVector2d& P,
		const FString& Class, const FString& Name, double& OutHeightM, int32* OutDeck = nullptr, int32 OnlyDeck = INDEX_NONE)
	{
		int32 BestDeck = INDEX_NONE;
		const FVector2d UnitP = P / FMath::Max(Side, 1.0);
		double BestDistanceSq = TNumericLimits<double>::Max();
		double BestHeightM = 0.0;
		double BestReachM = 0.0;
		bool bBestNameMatch = false;
		for (int32 DeckIndex = 0; DeckIndex < Tile.Bridges.Num(); ++DeckIndex)
		{
			const FOsdsBridgeDeck& Deck = Tile.Bridges[DeckIndex];
			if (OnlyDeck != INDEX_NONE && DeckIndex != OnlyDeck) continue;
			if ((OnlyDeck == INDEX_NONE && Deck.Class != Class) || Deck.Points.Num() < 2 || Deck.Points.Num() != Deck.HeightsM.Num()) continue;
			const bool bNameMatch = !Name.IsEmpty() && !Deck.Name.IsEmpty() && Name == Deck.Name;
			for (int32 i = 0; i + 1 < Deck.Points.Num(); ++i)
			{
				const FVector2d A = Deck.Points[i], D = Deck.Points[i + 1] - A;
				const double LengthSq = D.SizeSquared();
				if (LengthSq <= UE_DOUBLE_SMALL_NUMBER) continue;
				const double T = FMath::Clamp(FVector2d::DotProduct(UnitP - A, D) / LengthSq, 0.0, 1.0);
				const FVector2d Nearest = A + D * T;
				const double DistanceSq = FVector2d::DistSquared(UnitP, Nearest) * Side * Side;
				if (DistanceSq < BestDistanceSq - 1e-6 || (FMath::Abs(DistanceSq - BestDistanceSq) <= 1e-6 && bNameMatch && !bBestNameMatch))
				{
					BestDistanceSq = DistanceSq;
					BestHeightM = FMath::Lerp(Deck.HeightsM[i], Deck.HeightsM[i + 1], T);
					BestReachM = FMath::Max(3.0, 0.5 * Deck.WidthM + 1.0) * (OnlyDeck != INDEX_NONE ? 2.0 : 1.0);
					bBestNameMatch = bNameMatch;
					BestDeck = DeckIndex;
				}
			}
		}
		if (BestReachM <= 0.0 || BestDistanceSq > BestReachM * BestReachM) return false;
		OutHeightM = BestHeightM;
		if (OutDeck) *OutDeck = BestDeck;
		return true;
	}

	/** One smooth deck over a bridge run: a straight grade between its two end heights plus, at most,
	 *  one crest (never a sag), fitted to the exported per-station heights. A bridge deck is a straight
	 *  grade or a crest vertical curve; the stations' own heights carry noise (a neighbouring deck's
	 *  height, the elevation model's bumps, a chain split at a ramp that dropped one point to the valley
	 *  floor), which made decks go up and down. Residuals are clipped to +-3 m so one wrong station
	 *  cannot bend the deck; the crest is at most 6 % of the span. Ground that stands more than 1 m
	 *  over the straight grade (a levee, a ridge the deck crosses) raises the crest to clear it. */
	void FitSmoothDeck(const TArray<double>& S, TArray<double>& Deck, const TArray<double>& GroundZ, int32 First, int32 Last)
	{
		const double L = S[Last] - S[First];
		if (Last <= First || L < 1.0) return;
		const double ZA = Deck[First], ZB = Deck[Last];
		double Num = 0.0, Den = 0.0, Clear = 0.0;
		for (int32 j = First + 1; j < Last; ++j)
		{
			const double T = (S[j] - S[First]) / L;
			const double Line = FMath::Lerp(ZA, ZB, T);
			const double Basis = 4.0 * T * (1.0 - T);
			Num += FMath::Clamp(Deck[j] - Line, -3.0, 3.0) * Basis;
			Den += Basis * Basis;
			if (Basis > 0.3 && GroundZ[j] + 0.5 - Line > 1.0)
			{
				Clear = FMath::Max(Clear, (GroundZ[j] + 0.5 - Line) / Basis);
			}
		}
		const double Crest = FMath::Clamp(FMath::Max(Den > 0.0 ? Num / Den : 0.0, Clear), 0.0, 0.06 * L);
		for (int32 j = First; j <= Last; ++j)
		{
			const double T = (S[j] - S[First]) / L;
			Deck[j] = FMath::Lerp(ZA, ZB, T) + Crest * 4.0 * T * (1.0 - T);
		}
	}

	struct FChainVertex
	{
		FVector2d P;
		double S = 0.0;
		bool bHard = false;
		double TLen = 0.0;   // fillet tangent length
		double Theta = 0.0;
		double Turn = 0.0;
		FVector2d A = FVector2d::ZeroVector; // unit direction of the incoming leg
	};

	/** Weighted Gaussian local-linear estimate at s (road-grade.mjs gaussianLinear). */
	double GaussianLinear(const TArray<double>& S, const TArray<double>& Z, const TArray<double>& W, double At, double Sigma)
	{
		const double Window = 3.0 * Sigma;
		int32 Lo = 0, Hi = S.Num();
		while (Lo < Hi)
		{
			const int32 M = (Lo + Hi) >> 1;
			if (S[M] < At - Window) Lo = M + 1; else Hi = M;
		}
		double Sw = 0, Swx = 0, Swy = 0, Swxx = 0, Swxy = 0;
		for (int32 i = Lo; i < S.Num() && S[i] <= At + Window; ++i)
		{
			if (!(W[i] > 0.0)) continue;
			const double X = S[i] - At;
			const double Wt = W[i] * FMath::Exp(-0.5 * X * X / (Sigma * Sigma));
			Sw += Wt; Swx += Wt * X; Swy += Wt * Z[i]; Swxx += Wt * X * X; Swxy += Wt * X * Z[i];
		}
		if (Sw <= 1e-9) return std::numeric_limits<double>::quiet_NaN();
		const double Det = Sw * Swxx - Swx * Swx;
		if (Det <= 1e-9 * FMath::Max(Sw * Swxx, 1e-12)) return Swy / Sw;
		return (Swy - Swx * (Sw * Swxy - Swx * Swy) / Det) / Sw;
	}

	/** Join pieces end to end (road-grade.mjs chainPieces). */
	TArray<TArray<FPart>> ChainPieces(const TArray<FPiece>& Pieces, double Side)
	{
		struct FEnd { int32 Piece; int32 At; FVector2d P; FVector2d D; };
		TArray<FEnd> Ends;
		Ends.Reserve(Pieces.Num() * 2);
		for (int32 i = 0; i < Pieces.Num(); ++i)
		{
			const TArray<FVector2d>& P = Pieces[i].P;
			Ends.Add({ i, 0, P[0], P[1] - P[0] });
			Ends.Add({ i, 1, P.Last(), P[P.Num() - 2] - P.Last() });
		}
		TMap<FIntPoint, TArray<int32>> Grid;
		auto Key = [](const FVector2d& P) { return FIntPoint(FMath::FloorToInt(P.X / MergeM), FMath::FloorToInt(P.Y / MergeM)); };
		// An end on the tile edge is where the map was clipped: the road goes on in the
		// neighbour tile, so it never joins another piece that happens to end nearby.
		for (int32 e = 0; e < Ends.Num(); ++e)
		{
			const FVector2d& P = Ends[e].P;
			if (P.X <= BoundaryEps || P.Y <= BoundaryEps || P.X >= Side - BoundaryEps || P.Y >= Side - BoundaryEps) continue;
			Grid.FindOrAdd(Key(P)).Add(e);
		}

		TArray<int32> Link; Link.Init(INDEX_NONE, Ends.Num());
		TArray<bool> Seen; Seen.Init(false, Ends.Num());
		for (int32 e = 0; e < Ends.Num(); ++e)
		{
			if (Seen[e]) continue;
			{
				const FVector2d& P = Ends[e].P;
				if (P.X <= BoundaryEps || P.Y <= BoundaryEps || P.X >= Side - BoundaryEps || P.Y >= Side - BoundaryEps) { Seen[e] = true; continue; }
			}
			TArray<int32> Cluster;
			const FIntPoint K = Key(Ends[e].P);
			for (int32 x = K.X - 1; x <= K.X + 1; ++x)
			for (int32 y = K.Y - 1; y <= K.Y + 1; ++y)
			{
				if (const TArray<int32>* Cell = Grid.Find(FIntPoint(x, y)))
				{
					for (int32 j : *Cell)
					{
						if (!Seen[j] && FVector2d::Distance(Ends[j].P, Ends[e].P) <= MergeM) Cluster.Add(j);
					}
				}
			}
			for (int32 j : Cluster) Seen[j] = true;
			struct FPair { double Score; int32 A; int32 B; };
			TArray<FPair> Pairs;
			for (int32 a = 0; a < Cluster.Num(); ++a)
			for (int32 b = a + 1; b < Cluster.Num(); ++b)
			{
				const FEnd& A = Ends[Cluster[a]];
				const FEnd& B = Ends[Cluster[b]];
				if (A.Piece == B.Piece) continue;
				const double La = FMath::Max(A.D.Size(), 1e-9), Lb = FMath::Max(B.D.Size(), 1e-9);
				const double Straight = -FVector2d::DotProduct(A.D, B.D) / (La * Lb);
				const FPiece& PA = Pieces[A.Piece];
				const FPiece& PB = Pieces[B.Piece];
				// A race track's lap goes on along the racing surface: a raceway end takes the raceway that
				// meets it over any other road. At Sebring, Collier Curve's end met the next (unnamed) piece
				// of track and an unnamed service road; the two unnamed lines scored "same name", the
				// track went on as the service road and the lap ended in the grass.
				const bool bRaceway = OsdsTracks::IsRacewayClass(PA.Class) && OsdsTracks::IsRacewayClass(PB.Class);
				const double Same = (PA.Name == PB.Name ? 0.3 : 0.0) + (PA.Class == PB.Class ? 0.2 : 0.0) + (bRaceway ? 0.5 : 0.0);
				if (Cluster.Num() > 2 && Straight < 0.5) continue;
				Pairs.Add({ Straight + Same, Cluster[a], Cluster[b] });
			}
			Pairs.Sort([](const FPair& L, const FPair& R) { return L.Score > R.Score; });
			for (const FPair& Pair : Pairs)
			{
				if (Link[Pair.A] < 0 && Link[Pair.B] < 0) { Link[Pair.A] = Pair.B; Link[Pair.B] = Pair.A; }
			}
		}

		TArray<bool> Used; Used.Init(false, Pieces.Num());
		TArray<TArray<FPart>> Chains;
		auto Walk = [&](int32 StartEnd)
		{
			TArray<FPart> Parts;
			TArray<FVector2d> Joints;
			int32 End = StartEnd;
			double Offset = 0.0;
			while (End >= 0)
			{
				const FEnd& E = Ends[End];
				if (Used[E.Piece]) break;
				Used[E.Piece] = true;
				Parts.Add({ E.Piece, E.At == 1, Offset });
				Offset += Pieces[E.Piece].Length;
				Joints.Add(E.P);
				// A race track's lap closes on itself: the chain ends there, and what goes on from that
				// point (a pit entry, an access) is its own ribbon. At Bristol the lap ran on 50 m into
				// such a branch, and a driver following the ribbon left the track.
				const FVector2d Here = Ends[End ^ 1].P;
				if (OsdsTracks::IsRacewayClass(Pieces[E.Piece].Class) && Joints.ContainsByPredicate(
					[&Here](const FVector2d& J) { return FVector2d::Distance(J, Here) <= MergeM; })) break;
				End = Link[End ^ 1];
			}
			if (Parts.Num()) Chains.Add(MoveTemp(Parts));
		};
		for (int32 e = 0; e < Ends.Num(); ++e) if (!Used[Ends[e].Piece] && Link[e] < 0) Walk(e);
		for (int32 e = 0; e < Ends.Num(); ++e) if (!Used[Ends[e].Piece] && Ends[e].At == 0) Walk(e); // closed loops
		return Chains;
	}

	/** Vertices of a chain in chain order with fillets (edge-authority chainVertices). */
	TArray<FChainVertex> ChainVertices(const TArray<FPiece>& Pieces, const TArray<FPart>& Parts, double OuterHalfM)
	{
		TArray<FChainVertex> V;
		for (const FPart& Part : Parts)
		{
			const FPiece& Piece = Pieces[Part.Piece];
			const int32 N = Piece.P.Num();
			for (int32 j = 0; j < N; ++j)
			{
				const int32 K = Part.bReversed ? N - 1 - j : j;
				const FVector2d& P = Piece.P[K];
				const double Station = Part.Offset + (Part.bReversed ? Piece.Length - Piece.S[K] : Piece.S[K]);
				if (V.Num())
				{
					FChainVertex& Last = V.Last();
					if (FVector2d::Distance(Last.P, P) < 0.05)
					{
						if (j == 0) continue;
						if (Station - Last.S < 0.05) continue;
					}
					else if (j == 0)
					{
						Last.bHard = true;
						FChainVertex Joint; Joint.P = P; Joint.S = Station; Joint.bHard = true;
						V.Add(Joint);
						continue;
					}
				}
				FChainVertex Vertex; Vertex.P = P; Vertex.S = Station;
				V.Add(Vertex);
			}
		}
		if (V.Num())
		{
			V[0].bHard = true;
			V.Last().bHard = true;
		}
		for (int32 i = 1; i + 1 < V.Num(); ++i)
		{
			FChainVertex& Vx = V[i];
			if (Vx.bHard) continue;
			const FVector2d A = Vx.P - V[i - 1].P;
			const FVector2d B = V[i + 1].P - Vx.P;
			const double La = A.Size(), Lb = B.Size();
			if (La < 1e-6 || Lb < 1e-6 || Vx.S - V[i - 1].S < 1e-6 || V[i + 1].S - Vx.S < 1e-6) continue;
			const double Cross = Cross2(A, B) / (La * Lb);
			const double Dot = FVector2d::DotProduct(A, B) / (La * Lb);
			const double Theta = FMath::Atan2(FMath::Abs(Cross), Dot);
			if (Theta < 1e-4 || Theta > 2.6) continue;
			// A gentle bend stays within FilletMaxM of its mapped vertex; a sharp one gets a
			// radius its whole cross-section can follow without folding on the inside.
			const double Gentle = FilletMaxM / FMath::Tan(Theta / 4.0);
			const double Clear = FilletClearance * OuterHalfM * FMath::Tan(Theta / 2.0);
			Vx.TLen = FMath::Min3(0.5 * La, 0.5 * Lb, FMath::Max(Gentle, Clear));
			Vx.Theta = Theta;
			Vx.Turn = FMath::Sign(Cross);
			Vx.A = A / La;
		}
		return V;
	}

	void ArcPoint(const FChainVertex& V, double W, FVector2d& OutP, FVector2d& OutT)
	{
		const double F = (FMath::Clamp(W, -V.TLen, V.TLen) + V.TLen) / (2.0 * V.TLen);
		const double R = V.TLen / FMath::Tan(V.Theta / 2.0);
		const FVector2d Start = V.P - V.A * V.TLen;
		const FVector2d N(-V.A.Y * V.Turn, V.A.X * V.Turn);
		const FVector2d Centre = Start + N * R;
		const double Phi = F * V.Theta * V.Turn;
		const double C = FMath::Cos(Phi), Sn = FMath::Sin(Phi);
		const FVector2d Rv = Start - Centre;
		OutP = Centre + FVector2d(Rv.X * C - Rv.Y * Sn, Rv.X * Sn + Rv.Y * C);
		OutT = FVector2d(V.A.X * C - V.A.Y * Sn, V.A.X * Sn + V.A.Y * C);
	}

	/** Point and unit tangent of a filleted chain at station s (edge-authority chainPoint). */
	void ChainPoint(const TArray<FChainVertex>& V, double S, FVector2d& OutP, FVector2d& OutT)
	{
		int32 Lo = 0, Hi = V.Num() - 1;
		if (S <= V[0].S) Hi = 0;
		else if (S >= V[Hi].S) Lo = Hi;
		else
		{
			while (Hi - Lo > 1)
			{
				const int32 M = (Lo + Hi) >> 1;
				if (V[M].S <= S) Lo = M; else Hi = M;
			}
		}
		const FChainVertex& A = V[Lo];
		const FChainVertex& B = V[FMath::Min(Lo + 1, V.Num() - 1)];
		const double L = B.S - A.S;
		if (&A == &B || L < 1e-9)
		{
			const FChainVertex& Prev = V[FMath::Max(Lo - 1, 0)];
			const FChainVertex& Next = V[FMath::Min(Lo + 1, V.Num() - 1)];
			FVector2d D = (&A == &Prev) ? Next.P - A.P : A.P - Prev.P;
			OutP = A.P;
			OutT = D.GetSafeNormal();
			if (OutT.IsNearlyZero()) OutT = FVector2d(1.0, 0.0);
			return;
		}
		const double U = FMath::Clamp(S - A.S, 0.0, L);
		// The chord between vertices runs at constant speed in station; its real
		// length can differ from the station span at a hard joint, so use direction only.
		const FVector2d D = (B.P - A.P) / L;
		const FVector2d Dir = D.GetSafeNormal();
		if (A.TLen > 0.0 && U < A.TLen) { ArcPoint(A, U, OutP, OutT); return; }
		if (B.TLen > 0.0 && L - U < B.TLen) { ArcPoint(B, U - L, OutP, OutT); return; }
		OutP = A.P + D * U;
		OutT = Dir.IsNearlyZero() ? FVector2d(1.0, 0.0) : Dir;
	}

	bool OnBoundary(const FVector2d& P, double Side)
	{
		return P.X <= BoundaryEps || P.Y <= BoundaryEps || P.X >= Side - BoundaryEps || P.Y >= Side - BoundaryEps;
	}

	/** A point of a seam section moved onto the seam line its end lies on: the ground both tiles share. A
	 *  section crossing the seam at an angle reached into each tile's own side, so the two tiles pinned
	 *  the same end 10 cm apart (Kansas, built at the same time: a 0.06 1/m kink, a jolt in the game). */
	FVector2d OntoSeam(FVector2d P, const FVector2d& End, double Side)
	{
		if (End.X <= BoundaryEps) P.X = 0.0;
		else if (End.X >= Side - BoundaryEps) P.X = Side;
		else if (End.Y <= BoundaryEps) P.Y = 0.0;
		else if (End.Y >= Side - BoundaryEps) P.Y = Side;
		return P;
	}

	/**
	 * The ground L metres along the tile edge from an end on it, in the edge's own direction (+X or +Y). The tiles on both
	 * sides get the same heights from the same end and width, whichever way their roads run into the edge. Past the edge's
	 * end (a road that cuts a tile's corner) the ground goes on as it comes to the corner: the tile data stops there, and
	 * read as level it put one end of a 5.5 m stub on a 12 % hill 5 cm too low and the road too steep (OSDS.World.CornerStubGrade).
	 */
	double GroundAlongSeam(const FOsdsTileData& Tile, const FVector2d& End, double L, double Side)
	{
		const bool bAcrossX = End.X <= BoundaryEps || End.X >= Side - BoundaryEps;
		const double At = (bAcrossX ? End.Y : End.X) + L;
		auto Ground = [&](double Along)
		{
			return Tile.HeightAtUnit(OntoSeam(bAcrossX ? FVector2d(End.X, Along) : FVector2d(Along, End.Y), End, Side) / Side);
		};
		const double Corner = FMath::Clamp(At, 0.0, Side);
		return At == Corner ? Ground(At) : 2.0 * Ground(Corner) - Ground(2.0 * Corner - At);
	}

	void FillGaps(TArray<uint8>& Run, int32 Gap)
	{
		int32 Last = -1;
		for (int32 i = 0; i < Run.Num(); ++i)
		{
			if (Run[i] != 1) continue;
			if (Last >= 0 && i - Last - 1 <= Gap) for (int32 j = Last + 1; j < i; ++j) Run[j] = 1;
			Last = i;
		}
	}

	void DropShort(TArray<uint8>& Run, int32 Shortest)
	{
		int32 i = 0;
		while (i < Run.Num())
		{
			if (Run[i] != 1) { ++i; continue; }
			int32 j = i;
			while (j < Run.Num() && Run[j] == 1) ++j;
			if (j - i < Shortest) for (int32 k = i; k < j; ++k) Run[k] = 0;
			i = j;
		}
	}
}

int32 FOsdsRoadNetwork::ClassRank(const FString& Class)
{
	if (Class == TEXT("motorway")) return 7;
	if (Class == TEXT("trunk")) return 6;
	if (Class == TEXT("primary")) return 5;
	if (Class == TEXT("secondary")) return 4;
	if (Class == TEXT("tertiary")) return 3;
	if (Class == TEXT("minor") || Class == TEXT("residential") || Class == TEXT("unclassified")) return 2;
	return 1;
}

bool FOsdsRoadNetwork::IsDrivableClass(const FString& Class)
{
	return Class == TEXT("motorway") || Class == TEXT("trunk") || Class == TEXT("primary") || Class == TEXT("secondary")
		|| Class == TEXT("tertiary") || Class == TEXT("minor") || Class == TEXT("service") || Class == TEXT("busway")
		|| OsdsTracks::IsRacewayClass(Class);
}

bool FOsdsRoadNetwork::IsMajorClass(const FString& Class)
{
	return Class == TEXT("motorway") || Class == TEXT("trunk") || Class == TEXT("primary") || Class == TEXT("secondary") || Class == TEXT("tertiary");
}

namespace OsdsLanes
{
	double LaneWidthM(const FString& Class)
	{
		if (Class == TEXT("motorway") || Class == TEXT("trunk")) return 3.65;
		if (Class == TEXT("primary")) return 3.5;
		if (Class == TEXT("secondary")) return 3.35;
		return 3.2;
	}

	int32 OneWayLanes(double Travelled, int32 MapLanes)
	{
		const int32 Usual = Travelled >= 2.0 * NarrowLaneM + OneWaySpareM ? 2 : 1;
		return MapLanes > Usual && Travelled >= MapLanes * NarrowLaneM + OneWaySpareM ? MapLanes : Usual;
	}

	FParking Parking(const FOsdsRibbon& Ribbon, int32 I, double HalfW)
	{
		auto MayPark = [&](int32 Side)
		{
			const FOsdsRibbonSide& S = Ribbon.Sides[Side];
			return S.Edge.IsValidIndex(I) && S.Edge[I] != EOsdsRoadEdge::Rural && !(S.Divided.IsValidIndex(I) && S.Divided[I]);
		};
		return Parking(Ribbon.Class, HalfW, Ribbon.St[I].Travel, MayPark(0), MayPark(1), Ribbon.St[I].MapLanes);
	}

	FParking Parking(const FString& Class, double HalfW, int32 Travel, bool bKerbLeft, bool bKerbRight, int32 MapLanes)
	{
		FParking Out;
		Out.MapLanes = MapLanes;
		const bool bStreet = Class == TEXT("secondary") || Class == TEXT("tertiary") || Class == TEXT("residential") || Class == TEXT("unclassified");
		if (!bStreet)
		{
			return Out;
		}
		constexpr double ParkM = 2.4;
		const double Width = 2.0 * HalfW;
		if (Travel == 0)
		{
			if (bKerbLeft && bKerbRight && Width >= 2.0 * 3.0 + 2.0 * ParkM)
			{
				Out.Left = Out.Right = ParkM; // MapLanes is not asked: two-way paint and traffic take their lanes from the width
			}
			return Out;
		}
		// One-way streets park on either curb (on the right first).
		const bool bDriverRightIsR = Travel > 0;
		const bool bKerbDriverRight = bDriverRightIsR ? bKerbRight : bKerbLeft;
		const bool bKerbDriverLeft = bDriverRightIsR ? bKerbLeft : bKerbRight;
		if (bKerbLeft && bKerbRight && Width >= 3.0 + 2.0 * ParkM)
		{
			Out.Left = Out.Right = ParkM;
		}
		else if ((bKerbDriverRight || bKerbDriverLeft) && Width >= 3.0 + ParkM)
		{
			const bool bRightSide = bKerbDriverRight ? bDriverRightIsR : !bDriverRightIsR;
			(bRightSide ? Out.Right : Out.Left) = ParkM;
		}
		// The map's lanes come first: the cars on the driver's left go, then those on the right. Where even the bare
		// road is too narrow for that many, the count says nothing about parking.
		const double Needed = MapLanes * NarrowLaneM + OneWaySpareM;
		if (MapLanes > 0 && Width >= Needed)
		{
			double& DriverLeft = bDriverRightIsR ? Out.Left : Out.Right;
			double& DriverRight = bDriverRightIsR ? Out.Right : Out.Left;
			if (Width - Out.Left - Out.Right < Needed) DriverLeft = 0.0;
			if (Width - Out.Left - Out.Right < Needed) DriverRight = 0.0;
		}
		return Out;
	}

	void TravelLanes(const FString& Class, double HalfW, int32 Travel, const FParking& Park, int32& OutCount, double& OutWidthM)
	{
		const double Lane = LaneWidthM(Class);
		if (Travel == 0)
		{
			const double Half = HalfW - Park.Right;
			OutCount = FMath::Clamp(FMath::FloorToInt((Half - 0.6) / Lane), 1, 3);
			OutWidthM = FMath::Max(0.5, FMath::Min(Lane, (Half - 0.3) / OutCount));
			return;
		}
		const double LeftP = Travel > 0 ? Park.Left : Park.Right;
		const double RightP = Travel > 0 ? Park.Right : Park.Left;
		const double Travelled = 2.0 * HalfW - LeftP - RightP;
		OutCount = OneWayLanes(Travelled, Park.MapLanes);
		OutWidthM = FMath::Max(0.5, FMath::Min(Lane, (Travelled - 0.8) / OutCount));
	}

	double RightLaneCentreM(const FString& Class, double HalfW, int32 Travel, const FParking& Park)
	{
		const double Lane = LaneWidthM(Class);
		if (Travel == 0)
		{
			// Lanes run outward from the centre line on each half, inside any parking lane.
			const double Half = HalfW - Park.Right;
			const int32 PerDir = FMath::Clamp(FMath::FloorToInt((Half - 0.6) / Lane), 1, 3);
			const double Lw = FMath::Max(0.5, FMath::Min(Lane, (Half - 0.3) / PerDir));
			return (PerDir - 0.5) * Lw;
		}
		// Driver's frame: the parking on the driver's left and right.
		const double LeftP = Travel > 0 ? Park.Left : Park.Right;
		const double RightP = Travel > 0 ? Park.Right : Park.Left;
		const double Travelled = 2.0 * HalfW - LeftP - RightP;
		const int32 Lanes = OneWayLanes(Travelled, Park.MapLanes);
		const double Lw = FMath::Max(0.5, FMath::Min(Lane, (Travelled - 0.8) / Lanes));
		const double Centre = 0.5 * (LeftP - RightP);
		return Centre + 0.5 * Lanes * Lw - 0.5 * Lw;
	}
}

double FOsdsRibbon::CarriagewayHeight(int32 I, double L) const
{
	return St[I].Height(L);
}

bool FOsdsRoadNetwork::TakeOval(bool bThere, const FIntPoint& Tile)
{
	OvalFrame.Reset();
	OvalSurface.Reset();
	if (!bThere) return true;
	double Lon = 0.0, Lat = 0.0;
	OsdsGeo::TileToLonLat(FVector2d(Tile.X + 0.5, Tile.Y + 0.5), Lon, Lat);
	const FOsdsTrack* Track = OsdsTracks::Near(Lon, Lat); // as Build asks
	FOsdsTrackFrame Frame;
	if (!Track || !OsdsTracks::MakeFrame(*Track, Tile, TileSizeM, Frame)) return false;
	const TSharedPtr<const FOsdsTrackSurface> Surface = OsdsTracks::SurfaceFor(Frame);
	if (!Surface.IsValid()) return false;
	OvalFrame = MakeShared<FOsdsTrackFrame>(Frame);
	OvalSurface = Surface;
	return true;
}

void FOsdsRoadNetwork::Build(const FOsdsTileData& Tile, double InTileSizeM, const TArray<FOsdsSeamEnd>& NeighbourEnds)
{
	Ribbons.Reset();
	OvalFrame.Reset();
	OvalSurface.Reset();
	Pads.Reset();
	BridgeChanges.Reset();
	Crossings.Reset();
	CrossingsOf.Reset();
	Bins.Reset();
	NumContractedEnds = 0;
	NumVenueCuts = 0;
	// With the Seam Web a banked oval is one ground: the web cuts what yields at the lap's edge, so it lies at the oval's
	// own height, not under it, and the first version's lip has nothing to stand on.
	const bool bWeb = OsdsSeamWeb::Enabled();
	bOneGround = OsdsSeamWeb::TracksOn();
	bOvalRules = OsdsTracks::OvalRulesOn() || bOneGround;
	TileSizeM = InTileSizeM;
	const double Side = TileSizeM;

	// A curated race track near this tile (OsdsTracks): its raceway ribbons take the track's width
	// and, on an oval, its published banking by where each station lies on the oval's loop.
	const FOsdsTrack* Track = nullptr;
	FOsdsTrackFrame TrackFrame;
	bool bTrackFrame = false;
	for (const FOsdsRoadRow& Row : Tile.Roads)
	{
		if (!OsdsTracks::IsRacewayClass(Row.Class)) continue;
		double TileLon = 0.0, TileLat = 0.0;
		OsdsGeo::TileToLonLat(FVector2d(Tile.Id.X + 0.5, Tile.Id.Y + 0.5), TileLon, TileLat);
		Track = OsdsTracks::Near(TileLon, TileLat);
		bTrackFrame = Track && OsdsTracks::MakeFrame(*Track, Tile.Id, Side, TrackFrame);
		break;
	}
	// A tile with none of the oval's lines can still hold its apron or infield edge: the ground there takes
	// the surface too (OvalApronAt; Richmond: a tile's infield ground 2.6 m under the bottom edge beside it).
	if (!Track)
	{
		double TileLon = 0.0, TileLat = 0.0;
		OsdsGeo::TileToLonLat(FVector2d(Tile.Id.X + 0.5, Tile.Id.Y + 0.5), TileLon, TileLat);
		if (const FOsdsTrack* Near = OsdsTracks::Near(TileLon, TileLat); Near && Near->bBanked)
		{
			FOsdsTrackFrame GroundFrame;
			if (OsdsTracks::MakeFrame(*Near, Tile.Id, Side, GroundFrame))
			{
				if (const TSharedPtr<const FOsdsTrackSurface> Surface = OsdsTracks::SurfaceFor(GroundFrame))
				{
					OvalFrame = MakeShared<FOsdsTrackFrame>(GroundFrame);
					OvalSurface = Surface;
				}
			}
		}
	}
	// A road course's measured cross-slope (OsdsTracks: CourseRiseRightDeg): its course in tile metres,
	// with the distance along it, for the racing ribbons that lie on it.
	TArray<FVector2d> CourseM;
	TArray<double> CourseS;
	if (Track && !Track->CourseRiseRightDeg.IsEmpty() && Track->CourseLonLat.Num() >= 2)
	{
		for (const FVector2d& LL : Track->CourseLonLat)
		{
			CourseM.Add((OsdsGeo::LonLatToTile(LL.X, LL.Y) - FVector2d(Tile.Id.X, Tile.Id.Y)) * Side);
			CourseS.Add(CourseS.IsEmpty() ? 0.0 : CourseS.Last() + FVector2d::Distance(CourseM.Last(1), CourseM.Last()));
		}
		// A lap: the closing leg back to the first point, as the survey closed it.
		if (FVector2d::Distance(CourseM[0], CourseM.Last()) > 1.0)
		{
			const FVector2d First = CourseM[0];
			CourseM.Add(First);
			CourseS.Add(CourseS.Last() + FVector2d::Distance(CourseM.Last(1), First));
		}
		// Tile metres and the survey's local metres differ by the map scale: S runs over the surveyed length.
		const double Scale = Track->CourseProfileLengthM > 1.0 && CourseS.Last() > 1.0 ? Track->CourseProfileLengthM / CourseS.Last() : 1.0;
		for (double& CourseAt : CourseS) CourseAt *= Scale;
	}
	// The course's rise of the right side at P (slope) and its direction; false off the course.
	auto CourseRise = [&](const FVector2d& P, double& OutSlope, FVector2d& OutDir, double& OutWeight)
	{
		double Best = TNumericLimits<double>::Max();
		int32 Seg = INDEX_NONE;
		double SegT = 0.0;
		for (int32 i = 0; i + 1 < CourseM.Num(); ++i)
		{
			const FVector2d Q = FMath::ClosestPointOnSegment2D(P, CourseM[i], CourseM[i + 1]);
			const double D = FVector2d::DistSquared(Q, P);
			if (D < Best)
			{
				Best = D; Seg = i;
				const double L = FVector2d::Distance(CourseM[i], CourseM[i + 1]);
				SegT = L > 1e-6 ? FVector2d::Distance(CourseM[i], Q) / L : 0.0;
			}
		}
		// The curated course is coarse (a vertex every 40-80 m): its chords lie up to several metres off the
		// mapped line in a bend; full within 8 m, none past 20 m (estimates).
		const double CourseDist = FMath::Sqrt(Best);
		OutWeight = 1.0 - Smooth01((CourseDist - 8.0) / 12.0);
		if (Seg == INDEX_NONE || OutWeight <= 0.0) return false;
		const double At = FMath::Lerp(CourseS[Seg], CourseS[Seg + 1], SegT) / Track->CourseProfileStepM;
		const TArray<double>& Rise = Track->CourseRiseRightDeg;
		const int32 J = FMath::Clamp(FMath::FloorToInt(At), 0, Rise.Num() - 1);
		const double Deg = FMath::Lerp(Rise[J], Rise[(J + 1) % Rise.Num()], FMath::Clamp(At - J, 0.0, 1.0));
		OutSlope = FMath::Tan(FMath::DegreesToRadians(Deg));
		OutDir = (CourseM[Seg + 1] - CourseM[Seg]).GetSafeNormal();
		return true;
	};

	// 1. Pieces in tile metres. Ends on the tile edge are snapped exactly onto it, then
	// onto the matching road end of an already built neighbour (seam contract): the
	// bundled and streamed tiles come from different zoom-14 vector tiles, whose
	// simplified lines cross a shared edge 0.2-0.3 m apart.
	TArray<FPiece> Pieces;
	TArray<bool> ContractUsed;
	ContractUsed.Init(false, NeighbourEnds.Num());
	auto EdgeOf = [Side](const FVector2d& P)
	{
		if (P.X <= BoundaryEps) return 0;
		if (P.X >= Side - BoundaryEps) return 1;
		if (P.Y <= BoundaryEps) return 2;
		if (P.Y >= Side - BoundaryEps) return 3;
		return -1;
	};
	for (const FOsdsRoadRow& Row : Tile.Roads)
	{
		if (!IsDrivableClass(Row.Class)) continue;
		FPiece Piece;
		Piece.Class = Row.Class;
		Piece.Name = Row.Name;
		Piece.Ref = Row.Ref;
		Piece.WidthM = FMath::Clamp(Row.WidthM, 2.5, 40.0);
		if (OsdsTracks::IsRacewayClass(Row.Class) && Track && Track->WidthM > 0.0)
		{
			Piece.WidthM = OsdsTracks::IsPitName(Row.Name) ? FMath::Min(OsdsTracks::PitWidthM, Track->WidthM) : Track->WidthM;
		}
		Piece.OneWay = Row.OneWay;
		Piece.Lanes = Row.Lanes;
		Piece.Rank = ClassRank(Row.Class);
		Piece.bBridge = Row.bBridge;
		Piece.Level = Row.Level;
		Piece.bFreeway = Row.bFreeway;
		Piece.bUnpaved = Row.Surface == TEXT("unpaved");
		for (FVector2d U : Row.Points)
		{
			for (int32 Axis = 0; Axis < 2; ++Axis)
			{
				double& C = Axis == 0 ? U.X : U.Y;
				if (FMath::Abs(C) < 2e-5) C = 0.0;
				if (FMath::Abs(C - 1.0) < 2e-5) C = 1.0;
			}
			const FVector2d P = U * Side;
			if (Piece.P.Num() == 0 || FVector2d::Distance(Piece.P.Last(), P) >= 0.01) Piece.P.Add(P);
		}
		if (Piece.P.Num() < 2) continue;
		// A small closed ring is a turnaround: a paved pad, not a ribbon.
		if (Piece.P.Num() >= 4 && FVector2d::Distance(Piece.P[0], Piece.P.Last()) < 0.5)
		{
			FVector2d Centre = FVector2d::ZeroVector;
			for (int32 k = 0; k + 1 < Piece.P.Num(); ++k) Centre += Piece.P[k];
			Centre /= (Piece.P.Num() - 1);
			double MaxR = 0.0;
			for (const FVector2d& P : Piece.P) MaxR = FMath::Max(MaxR, FVector2d::Distance(P, Centre));
			// Narrowest width of the ring: a loop thinner than its own road is paved inside anyway.
			double MinWidth = TNumericLimits<double>::Max();
			for (int32 k = 0; k < PadSegments / 2; ++k)
			{
				const double A = UE_DOUBLE_PI * k / (PadSegments / 2);
				const FVector2d U(FMath::Cos(A), FMath::Sin(A));
				double Lo = TNumericLimits<double>::Max(), Hi = TNumericLimits<double>::Lowest();
				for (const FVector2d& P : Piece.P) { const double D = FVector2d::DotProduct(P, U); Lo = FMath::Min(Lo, D); Hi = FMath::Max(Hi, D); }
				MinWidth = FMath::Min(MinWidth, Hi - Lo);
			}
			if (MaxR <= PadMaxRadiusM || (MinWidth < 1.2 * Piece.WidthM && MaxR <= 2.0 * PadMaxRadiusM))
			{
				FOsdsRoadPad Pad;
				Pad.Centre = Centre;
				Pad.Rank = Piece.Rank;
				Pad.Name = Piece.Name;
				// Radial outline of the ring's convex hull, pushed out by the half width.
				const double Half = 0.5 * Piece.WidthM;
				Pad.Radii.SetNum(PadSegments);
				double HeightSum = 0.0;
				for (const FVector2d& P : Piece.P) HeightSum += Tile.HeightAtUnit(P / Side);
				Pad.Height = HeightSum / Piece.P.Num();
				for (int32 k = 0; k < PadSegments; ++k)
				{
					const double A = 2.0 * UE_DOUBLE_PI * k / PadSegments;
					const FVector2d U(FMath::Cos(A), FMath::Sin(A));
					double Support = 0.0;
					for (const FVector2d& P : Piece.P) Support = FMath::Max(Support, FVector2d::DotProduct(P - Centre, U));
					Pad.Radii[k] = Support + Half;
				}
				Pads.Add(MoveTemp(Pad));
				continue;
			}
		}
		for (int32 End = 0; End < 2; ++End)
		{
			FVector2d& P = End == 0 ? Piece.P[0] : Piece.P.Last();
			const FVector2d Inward = (End == 0 ? Piece.P[1] : Piece.P[Piece.P.Num() - 2]) - P;
			const int32 Edge = EdgeOf(P);
			if (Edge < 0) continue;
			// A road can cross at a shallow angle. Require the next point to move into
			// this tile, then match the neighbour by position and direction below.
			const FVector2d In = Inward.GetSafeNormal();
			const double InwardNormalM = (Edge < 2 ? Inward.X : Inward.Y) * (Edge % 2 == 0 ? 1.0 : -1.0);
			if (InwardNormalM <= BoundaryEps) continue;
			int32 Best = INDEX_NONE;
			double BestD = 1.5;
			for (int32 c = 0; c < NeighbourEnds.Num(); ++c)
			{
				if (ContractUsed[c] || EdgeOf(NeighbourEnds[c].P) != Edge) continue;
				const double D = FVector2d::Distance(NeighbourEnds[c].P, P);
				if (D < BestD && FMath::Abs(FVector2d::DotProduct(In, NeighbourEnds[c].T)) > 0.7)
				{
					BestD = D;
					Best = c;
				}
			}
			if (Best != INDEX_NONE)
			{
				ContractUsed[Best] = true;
				P = NeighbourEnds[Best].P;
				Piece.Contract[End] = Best;
				if (NeighbourEnds[Best].bBridge) Piece.bSeamBridge = true;
			}
		}
		Piece.S.Add(0.0);
		for (int32 k = 1; k < Piece.P.Num(); ++k) Piece.S.Add(Piece.S.Last() + FVector2d::Distance(Piece.P[k], Piece.P[k - 1]));
		Piece.Length = Piece.S.Last();
		if (Piece.Length < 0.5) continue;
		Pieces.Add(MoveTemp(Piece));
	}

	// Town cells (LaneMarkings.gd / RoadSurface.gd rule: buildings in the 250 m square).
	const int32 Cells = FMath::CeilToInt(Side / TownCellM);
	TMap<FIntPoint, int32> Homes;
	for (const FVector2d& U : Tile.BuildingCentres)
	{
		const FVector2d P = U * Side;
		Homes.FindOrAdd(FIntPoint(FMath::FloorToInt(P.X / TownCellM), FMath::FloorToInt(P.Y / TownCellM)))++;
	}
	TMap<FIntPoint, bool> TownCache;
	const FOsdsStreetFronts Fronts(Tile, Side);
	auto IsTown = [&](const FVector2d& P)
	{
		const FIntPoint Cell(FMath::FloorToInt(P.X / TownCellM), FMath::FloorToInt(P.Y / TownCellM));
		if (const bool* Known = TownCache.Find(Cell)) return *Known;
		int32 Count = 0, Inside = 0;
		for (int32 dx = -2; dx <= 2; ++dx)
		for (int32 dy = -2; dy <= 2; ++dy)
		{
			const FIntPoint K = Cell + FIntPoint(dx, dy);
			if (K.X < 0 || K.Y < 0 || K.X >= Cells || K.Y >= Cells) continue;
			++Inside;
			if (const int32* H = Homes.Find(K)) Count += *H;
		}
		const bool bTown = Count * 25.0 / FMath::Max(Inside, 1) >= TownBuildings;
		TownCache.Add(Cell, bTown);
		return bTown;
	};

	// Sidewalk segments (8 m bins).
	struct FWalk { FVector2d A; FVector2d B; double WidthM; };
	TMap<FIntPoint, TArray<FWalk>> Walks;
	constexpr double WalkBin = 8.0;
	for (const FOsdsPathRow& Path : Tile.Pedestrian)
	{
		if (Path.Kind != TEXT("sidewalk") && Path.Kind != TEXT("footway")) continue;
		for (int32 j = 1; j < Path.Points.Num(); ++j)
		{
			const FVector2d A = Path.Points[j - 1] * Side, B = Path.Points[j] * Side;
			if (FVector2d::DistSquared(A, B) < 0.01) continue;
			for (int32 x = FMath::FloorToInt(FMath::Min(A.X, B.X) / WalkBin); x <= FMath::FloorToInt(FMath::Max(A.X, B.X) / WalkBin); ++x)
			for (int32 y = FMath::FloorToInt(FMath::Min(A.Y, B.Y) / WalkBin); y <= FMath::FloorToInt(FMath::Max(A.Y, B.Y) / WalkBin); ++y)
			{
				Walks.FindOrAdd(FIntPoint(x, y)).Add({ A, B, Path.WidthM });
			}
		}
	}

	// 2. Chains, split where the line doubles back (a turnaround mapped as one way),
	// then one ribbon per span.
	const TArray<TArray<FPart>> Chains = ChainPieces(Pieces, Side);
	for (const TArray<FPart>& Parts : Chains)
	{
		double Total = 0.0;
		double MaxHalf = 0.0;
		for (const FPart& Part : Parts)
		{
			Total = FMath::Max(Total, Part.Offset + Pieces[Part.Piece].Length);
			MaxHalf = FMath::Max(MaxHalf, Pieces[Part.Piece].WidthM * 0.5);
		}
		if (Total < 1.0) continue;
		const double OuterHalf = MaxHalf + OsdsRoadSection::GutterM + OsdsRoadSection::CurbTopM + OsdsRoadSection::DefaultSidewalkM;
		TArray<FChainVertex> V = ChainVertices(Pieces, Parts, OuterHalf);
		if (V.Num() < 2) continue;
		// A bend sharper than CornerSplitDeg that the fillet cannot round with room for the
		// whole cross-section (legs too short: a parking aisle, a street corner mapped as
		// one way) is a corner: the ribbon ends there and the next begins, each running
		// on past the corner by its half width so the outside corner is paved square.
		TArray<double> Splits = { 0.0 };
		for (int32 i = 1; i + 1 < V.Num(); ++i)
		{
			const FVector2d A = V[i].P - V[i - 1].P, B = V[i + 1].P - V[i].P;
			if (A.SizeSquared() < 1e-6 || B.SizeSquared() < 1e-6) continue;
			const double Turn = FMath::Acos(FMath::Clamp(FVector2d::DotProduct(A.GetSafeNormal(), B.GetSafeNormal()), -1.0, 1.0));
			const double Radius = V[i].TLen > 0.0 ? V[i].TLen / FMath::Tan(0.5 * V[i].Theta) : 0.0;
			bool bCorner = Turn > FMath::DegreesToRadians(CornerSplitDeg) && Radius < 0.9 * OuterHalf;
			// A hard joint (two pieces whose ends are up to MergeM apart) is a corner when
			// the legs either side of it turn sharply: it has no fillet to round it.
			if (!bCorner && V[i].bHard && i + 2 < V.Num() && V[i + 1].bHard && FVector2d::Distance(V[i].P, V[i + 1].P) < MergeM + 0.5)
			{
				const FVector2d Out = V[i + 2].P - V[i + 1].P;
				if (Out.SizeSquared() > 1e-6)
				{
					const double JointTurn = FMath::Acos(FMath::Clamp(FVector2d::DotProduct(A.GetSafeNormal(), Out.GetSafeNormal()), -1.0, 1.0));
					bCorner = JointTurn > FMath::DegreesToRadians(CornerSplitDeg);
				}
			}
			if ((bCorner || Turn > FMath::DegreesToRadians(115.0)) && V[i].S - Splits.Last() > 1.0 && Total - V[i].S > 1.0)
			{
				Splits.Add(V[i].S);
				V[i].TLen = 0.0;
			}
		}
		Splits.Add(Total);
		// Inside a race venue the track surface owns the ground (the paved-join rule, docs/transitions.md):
		// a mapped street, service or access way that runs onto an oval's racing surface is cut where its
		// edge reaches the surface, never draped over it. Draped, a flat dark street lay across Las Vegas'
		// banking with a crease, its skirt smeared up the slope and its double yellow line painted on the
		// racing surface (the Owner's screenshot, 2026-12-21). A bridge over the track keeps its deck and its
		// approaches; a bridge somewhere else on the same street does not spare the part on the track.
		TArray<uint8> SpanOnTrack;
		const FOsdsTrackFrame* Venue = !bOvalRules ? nullptr : (bTrackFrame && Track && Track->bBanked ? &TrackFrame : OvalFrame.Get());
		if (Venue && Venue->Track && !OsdsTracks::IsRacewayClass(Pieces[Parts[0].Piece].Class))
		{
			const double VenueHalf = 0.5 * FMath::Max(Venue->Track->WidthM, 1.0);
			const double Clear = OsdsRoadSection::GutterM + OsdsTransitions::PavedJoins().VenueClearM;
			auto OnTrack = [&](double At)
			{
				for (const FPart& Part : Parts)
				{
					const FPiece& Piece = Pieces[Part.Piece];
					if (Piece.bBridge && At > Part.Offset - VenueBridgeM && At < Part.Offset + Piece.Length + VenueBridgeM) return false;
				}
				FVector2d P, Dir;
				ChainPoint(V, At, P, Dir);
				const double In = OsdsTracks::InFromBottomEdge(*Venue, P);
				// The ribbon ends square to its own line, not to the lap, so its corners decide where it ends.
				const FVector2d Across = FVector2d(-Dir.Y, Dir.X) * MaxHalf;
				const double InA = OsdsTracks::InFromBottomEdge(*Venue, P + Across), InB = OsdsTracks::InFromBottomEdge(*Venue, P - Across);
				const double Nearest = FMath::Min3(In, InA, InB), Farthest = FMath::Max3(In, InA, InB); // to the bottom edge, from the infield
				// Past the middle of the track: until the last corner is clear of the top edge.
				if (In < -VenueHalf) return Farthest > -2.0 * VenueHalf - Clear;
				// With the Seam Web a street that comes in at an angle runs on until its last corner is under the lap too (cut
				// by its centre line, a 7 m street 30 degrees off left 1.3 m of raw ground). Without it the first corner stops it.
				return bOneGround ? Farthest < -VenueUnderM : Nearest < Clear;
			};
			TArray<double> Cuts;
			bool bWas = OnTrack(0.0);
			for (double At = 1.0; At < Total; At += 1.0)
			{
				const bool bIs = OnTrack(At);
				if (bIs != bWas)
				{
					double Lo = At - 1.0, Hi = At;
					for (int32 It = 0; It < 7; ++It) { const double M = 0.5 * (Lo + Hi); (OnTrack(M) == bWas ? Lo : Hi) = M; }
					Cuts.Add(0.5 * (Lo + Hi));
				}
				bWas = bIs;
			}
			for (const double C : Cuts) Splits.Add(C);
			Splits.Sort();
			for (int32 Span = 0; Span + 1 < Splits.Num(); ++Span) SpanOnTrack.Add(OnTrack(0.5 * (Splits[Span] + Splits[Span + 1])) ? 1 : 0);
		}

		// Contracts at the chain's two ends (the piece end that is the chain end).
		int32 ChainContract[2] = { INDEX_NONE, INDEX_NONE };
		{
			const FPart& First = Parts[0];
			ChainContract[0] = Pieces[First.Piece].Contract[First.bReversed ? 1 : 0];
			const FPart& Last = Parts.Last();
			ChainContract[1] = Pieces[Last.Piece].Contract[Last.bReversed ? 0 : 1];
		}

		for (int32 Span = 0; Span + 1 < Splits.Num(); ++Span)
		{
			const double S0 = Splits[Span], S1 = Splits[Span + 1];
			const double SpanLength = S1 - S0;
			if (SpanLength < 1.0) continue;
			if (SpanOnTrack.IsValidIndex(Span) && SpanOnTrack[Span]) { ++NumVenueCuts; continue; }

			FOsdsRibbon Ribbon;
			int32 BestPiece = INDEX_NONE;
			for (const FPart& Part : Parts)
			{
				const FPiece& P = Pieces[Part.Piece];
				if (Part.Offset > S1 || Part.Offset + P.Length < S0) continue;
				if (BestPiece == INDEX_NONE || P.Rank > Pieces[BestPiece].Rank || (P.Rank == Pieces[BestPiece].Rank && P.Length > Pieces[BestPiece].Length)) BestPiece = Part.Piece;
			}
			if (BestPiece == INDEX_NONE) continue;
			Ribbon.Rank = Pieces[BestPiece].Rank;
			Ribbon.Class = Pieces[BestPiece].Class;
			Ribbon.Name = Pieces[BestPiece].Name;
			Ribbon.Ref = Pieces[BestPiece].Ref;
			Ribbon.bMajor = IsMajorClass(Ribbon.Class);
			Ribbon.bService = Ribbon.Class == TEXT("service");
			Ribbon.bTrack = OsdsTracks::IsRacewayClass(Ribbon.Class);
			Ribbon.bPit = Ribbon.bTrack && OsdsTracks::IsPitName(Ribbon.Name);
			Ribbon.bUnpaved = Pieces[BestPiece].bUnpaved;

			const int32 Count = FMath::Max(1, FMath::CeilToInt(SpanLength / OsdsRoadSection::StationStepM));
			Ribbon.St.SetNum(Count + 1);
			TArray<double> S, Zs, W, Ones, RawX, RawY, BridgeDeckZ;
			TArray<uint8> bHasBridgeDeckProfile;
			S.SetNum(Count + 1); Zs.SetNum(Count + 1); W.SetNum(Count + 1); Ones.Init(1.0, Count + 1); RawX.SetNum(Count + 1); RawY.SetNum(Count + 1);
			BridgeDeckZ.SetNumZeroed(Count + 1); bHasBridgeDeckProfile.Init(0, Count + 1);
			TArray<int32> BridgeDeckRow; BridgeDeckRow.Init(INDEX_NONE, Count + 1);
			TArray<double> GroundZ; GroundZ.SetNumZeroed(Count + 1);
			TArray<FVector2d> RawT;
			RawT.SetNum(Count + 1);
			for (int32 k = 0; k <= Count; ++k)
			{
				S[k] = S0 + SpanLength * k / Count;
				FVector2d P;
				// A span ending at a split joint ends on the first piece's last point.
				ChainPoint(V, k == Count && Span + 2 < Splits.Num() ? S[k] - 1e-6 : S[k], P, RawT[k]);
				RawX[k] = P.X;
				RawY[k] = P.Y;
			}
			// Plan smoothing: mapped vertices are quantised to ~0.6 m (zoom-14 tiles,
			// 4096 units), which leaves wiggles a filleted line still follows. A
			// local-linear fit (sigma 4 m) keeps straight lines exact and real curves
			// within a few centimetres; the ends keep their exact point and direction.
			for (int32 k = 0; k <= Count; ++k)
			{
				FOsdsRibbonStation& St = Ribbon.St[k];
				St.S = S[k];
				const double SX = GaussianLinear(S, RawX, Ones, S[k], PlanSigmaM);
				const double SY = GaussianLinear(S, RawY, Ones, S[k], PlanSigmaM);
				const double EndW = Smooth01(FMath::Min(S[k] - S0, S1 - S[k]) / PlanEndM);
				St.C = FVector2d(FMath::Lerp(RawX[k], SX, EndW), FMath::Lerp(RawY[k], SY, EndW));
			}
			for (int32 k = 0; k <= Count; ++k)
			{
				FOsdsRibbonStation& St = Ribbon.St[k];
				const FVector2d D = Ribbon.St[FMath::Min(k + 1, Count)].C - Ribbon.St[FMath::Max(k - 1, 0)].C;
				const double EndW = Smooth01(FMath::Min(S[k] - S0, S1 - S[k]) / PlanEndM);
				FVector2d T = FMath::Lerp(RawT[k], D.GetSafeNormal(), EndW).GetSafeNormal();
				St.T = T.IsNearlyZero() ? RawT[k] : T;
			}
			// At a tile's edge the road is as wide as its own row says: averaged over the taper, a change of width a few
			// metres in gave the edge another width from each side (#290).
			const bool bFromSeam = OnBoundary(FVector2d(RawX[0], RawY[0]), Side), bToSeam = OnBoundary(FVector2d(RawX[Count], RawY[Count]), Side);
			for (int32 k = 0; k <= Count; ++k)
			{
				FOsdsRibbonStation& St = Ribbon.St[k];
				St.R = FVector2d(-St.T.Y, St.T.X);
				Zs[k] = Tile.HeightAtUnit(St.C / Side);
				W[k] = 1.0;
				// The part this station lies on: width (tapered at joints) and one-way direction.
				double SumW = 0.0, SumL = 0.0, TaperM = WidthTaperM;
				if (bFromSeam) TaperM = FMath::Min(TaperM, S[k] - S0);
				if (bToSeam) TaperM = FMath::Min(TaperM, S1 - S[k]);
				const FPart* Own = &Parts[0];
				for (const FPart& Part : Parts)
				{
					const FPiece& P = Pieces[Part.Piece];
					const double Overlap = FMath::Min(St.S + TaperM, Part.Offset + P.Length) - FMath::Max(St.S - TaperM, Part.Offset);
					if (Overlap > 1e-6) { SumW += Overlap * P.WidthM; SumL += Overlap; }
					if (St.S >= Part.Offset - 1e-6 && St.S <= Part.Offset + P.Length + 1e-6) Own = &Part;
				}
				St.HalfW = 0.5 * (SumL > 0.0 ? SumW / SumL : Pieces[Own->Piece].WidthM);
				const int32 OneWay = Pieces[Own->Piece].OneWay;
				St.Travel = static_cast<int8>(OneWay == 0 ? 0 : (Own->bReversed ? -OneWay : OneWay));
				const FPiece& OwnPiece = Pieces[Own->Piece];
				St.MapLanes = static_cast<int8>(OwnPiece.Lanes);
				St.bBridge = OwnPiece.bBridge || OwnPiece.bSeamBridge;
				// A road row that lost its bridge flag but ends on a neighbour's deck is the same deck
				// wherever this tile still carries a deck of its class and name under the station.
				if (St.bBridge && BridgeDeckHeightAt(Tile, Side, St.C, OwnPiece.Class, OwnPiece.Name, BridgeDeckZ[k], &BridgeDeckRow[k]))
				{
					bHasBridgeDeckProfile[k] = 1;
				}
				else if (!OwnPiece.bBridge) St.bBridge = false;
				// The map's level: the road's own, else (an older helper) its deck's; a bridge is never on the ground.
				int32 Level = OwnPiece.Level;
				if (St.bBridge && Level <= 0) Level = Tile.Bridges.IsValidIndex(BridgeDeckRow[k]) ? FMath::Max(1, Tile.Bridges[BridgeDeckRow[k]].Layer) : 1;
				St.Level = static_cast<int8>(FMath::Clamp(Level, -5, 5));
				St.bFreeway = OwnPiece.bFreeway;
			}
			// A bridge spans the gap: its profile runs straight from abutment to abutment
			// (BridgeDeck.gd), not down to the river or the valley floor the elevation model
			// has under it. A span that reaches the end of the ribbon keeps the height of its
			// one abutment.
			for (int32 k = 0; k <= Count; ++k)
			{
				if (!Ribbon.St[k].bBridge) continue;
				int32 e = k;
				while (e + 1 <= Count && Ribbon.St[e + 1].bBridge) ++e;
				int32 FirstProfile = INDEX_NONE, LastProfile = INDEX_NONE;
				for (int32 j = k; j <= e; ++j)
				{
					if (bHasBridgeDeckProfile[j])
					{
						if (FirstProfile == INDEX_NONE) FirstProfile = j;
						LastProfile = j;
					}
				}
				if (FirstProfile != INDEX_NONE)
				{
					// One bridge per run: the deck row most of the run's stations found. A station near
					// another deck (a twin deck, a crossing deck of the same class) took that deck's
					// height and spiked the profile.
					TMap<int32, int32> RowVotes;
					for (int32 j = k; j <= e; ++j) if (bHasBridgeDeckProfile[j]) ++RowVotes.FindOrAdd(BridgeDeckRow[j]);
					int32 Row = INDEX_NONE, Votes = 0;
					for (const TPair<int32, int32>& Vote : RowVotes) if (Vote.Value > Votes) { Row = Vote.Key; Votes = Vote.Value; }
					FirstProfile = LastProfile = INDEX_NONE;
					for (int32 j = k; j <= e; ++j)
					{
						bHasBridgeDeckProfile[j] = Row != INDEX_NONE && BridgeDeckHeightAt(Tile, Side, Ribbon.St[j].C, Pieces[0].Class, FString(), BridgeDeckZ[j], nullptr, Row) ? 1 : 0;
						if (bHasBridgeDeckProfile[j]) { if (FirstProfile == INDEX_NONE) FirstProfile = j; LastProfile = j; }
					}
				}
				if (FirstProfile != INDEX_NONE)
				{
					// Fill any station gaps from the authored full-chain profile. The deck
					// profile is shared across tiles, so this remains stable at a tile edge.
					for (int32 j = k; j <= e; ++j)
					{
						if (!bHasBridgeDeckProfile[j])
						{
							int32 Before = INDEX_NONE, After = INDEX_NONE;
						for (int32 q = j - 1; q >= FirstProfile; --q) if (bHasBridgeDeckProfile[q]) { Before = q; break; }
						for (int32 q = j + 1; q <= LastProfile; ++q) if (bHasBridgeDeckProfile[q]) { After = q; break; }
							if (Before == INDEX_NONE) Before = After;
							if (After == INDEX_NONE) After = Before;
							if (Before != INDEX_NONE && After != INDEX_NONE)
							{
								const double T = S[After] > S[Before] ? (S[j] - S[Before]) / (S[After] - S[Before]) : 0.0;
								BridgeDeckZ[j] = FMath::Lerp(BridgeDeckZ[Before], BridgeDeckZ[After], FMath::Clamp(T, 0.0, 1.0));
								bHasBridgeDeckProfile[j] = 1;
							}
						}
						GroundZ[j] = Tile.HeightAtUnit(Ribbon.St[j].C / Side);
					}
					if (FirstProfile < LastProfile)
					{
						FitSmoothDeck(S, BridgeDeckZ, GroundZ, FirstProfile, LastProfile);
					}
					for (int32 j = FirstProfile; j <= LastProfile; ++j) if (bHasBridgeDeckProfile[j]) Zs[j] = BridgeDeckZ[j];
				}
				else
				{
					const int32 A = k - 1, B = e + 1;
					if (A >= 0 || B <= Count)
					{
						const double ZA = A >= 0 ? Zs[A] : Zs[B];
						const double ZB = B <= Count ? Zs[B] : Zs[A];
						const double SA = A >= 0 ? S[A] : S[k], SB = B <= Count ? S[B] : S[e];
						// Older tile data has no authored deck profile: a straight deck between the
						// approaches, lifted by one crest only where the ground stands clear of it (it
						// was lifted station by station to 0.5 m over the elevation model, copying its
						// bumps into the deck).
						const int32 First = A >= 0 ? A : k, Last = B <= Count ? B : e;
						TArray<double> Line; Line.SetNumZeroed(Count + 1);
						TArray<double> Ground; Ground.SetNumZeroed(Count + 1);
						for (int32 j = First; j <= Last; ++j)
						{
							const double T = SB > SA ? FMath::Clamp((S[j] - SA) / (SB - SA), 0.0, 1.0) : 0.0;
							Line[j] = FMath::Lerp(ZA, ZB, T);
							Ground[j] = Zs[j];
						}
						FitSmoothDeck(S, Line, Ground, First, Last);
						for (int32 j = k; j <= e; ++j) Zs[j] = Line[j];
					}
				}
				k = e;
			}

			// A deck well over (or under) the ground at its abutment: the approach climbs to it on an embankment
			// before the profile is fitted, adding 5 % of grade at most (estimate; a smoothstep's steepest slope is
			// 1.5 x rise / span), but no further than the road runs before its end or the next deck. Left to the
			// 20 m fade below, a 6 m step made a 34 % ramp. Steps up to 0.5 m are that fade's.
			{
				constexpr double ApproachGrade = 0.05, SmallStepM = 0.5;
				TArray<double> Climb, ClimbW;
				Climb.SetNumZeroed(Count + 1); ClimbW.SetNumZeroed(Count + 1);
				for (int32 k = 0; k <= Count; ++k)
				{
					if (!bHasBridgeDeckProfile[k]) continue;
					for (const int32 Dir : { -1, 1 })
					{
						const int32 Near = k + Dir;
						if (Near < 0 || Near > Count || bHasBridgeDeckProfile[Near]) continue;
						const double Step = BridgeDeckZ[k] - Zs[Near];
						if (FMath::Abs(Step) <= SmallStepM) continue;
						int32 Far = Near;
						while (Far + Dir >= 0 && Far + Dir <= Count && !bHasBridgeDeckProfile[Far + Dir]) Far += Dir;
						const double SpanM = FMath::Max(20.0, FMath::Min(1.5 * FMath::Abs(Step) / ApproachGrade, FMath::Abs(S[Far] - S[k])));
						for (int32 j = Near; Dir < 0 ? j >= Far : j <= Far; j += Dir)
						{
							const double D = FMath::Abs(S[j] - S[k]);
							if (D >= SpanM) break;
							const double Wt = 1.0 - FMath::SmoothStep(0.0, SpanM, D);
							if (Wt > ClimbW[j]) { ClimbW[j] = Wt; Climb[j] = Step * Wt; }
						}
					}
				}
				for (int32 k = 0; k <= Count; ++k) Zs[k] += Climb[k];
			}

			// 3. Profile: robust local-linear fit of the ground under the centreline.
			// A race track is laid smooth: its profile is fitted over a longer span than a road's, and
			// a lap in one ribbon is fitted round the join, so both sides of the line take one grade
			// (a V of 3 % at Bristol's start, a dip 250 m into Daytona's first drive).
			const double Sigma = Ribbon.bTrack ? TrackSigmaM : SigmaM;
			TArray<double> FitS = S, FitZ = Zs, FitW = W;
			if (Ribbon.bTrack && Count > 2 && FVector2d::Distance(Ribbon.St[0].C, Ribbon.St[Count].C) < 3.0)
			{
				const double LapM = S[Count] - S[0];
				const double Reach = 3.0 * Sigma;
				TArray<double> HeadS, HeadZ, HeadW;
				for (int32 k = 0; k < Count; ++k)
				{
					if (S[k] - LapM < S[0] - Reach) continue;
					HeadS.Add(S[k] - LapM); HeadZ.Add(Zs[k]); HeadW.Add(W[k]);
				}
				FitS.Insert(HeadS, 0); FitZ.Insert(HeadZ, 0); FitW.Insert(HeadW, 0);
				for (int32 k = 1; k <= Count && S[k] + LapM <= S[Count] + Reach; ++k)
				{
					FitS.Add(S[k] + LapM); FitZ.Add(Zs[k]); FitW.Add(W[k]);
				}
			}
			TArray<double> Robust; Robust.SetNum(FitS.Num());
			for (int32 k = 0; k < FitS.Num(); ++k)
			{
				const double First = GaussianLinear(FitS, FitZ, FitW, FitS[k], Sigma);
				const double R = FMath::IsFinite(First) ? (FitZ[k] - First) / TukeyScale : 0.0;
				Robust[k] = FMath::Abs(R) < 1.0 ? FMath::Square(1.0 - R * R) : 0.0;
			}
			for (int32 k = 0; k <= Count; ++k)
			{
				const double Z = GaussianLinear(FitS, FitZ, Robust, S[k], Sigma);
				Ribbon.St[k].Z = FMath::IsFinite(Z) ? Z : Zs[k];
			}
			// Smoothing makes approach grades gentle, but it must not flatten a measured bridge deck back
			// toward the bare-earth elevation model. Where an approach meets a deck, the smoothed road and
			// the deck differ by a little (the fit rounds the grade break): that step is faded out along the
			// approach over 20 m, so the wheels meet no lip at the abutment.
			{
				constexpr double ApproachFadeM = 20.0;
				TArray<double> Fade; Fade.Init(0.0, Count + 1);
				TArray<double> FadeWeight; FadeWeight.Init(0.0, Count + 1);
				for (int32 k = 0; k <= Count; ++k)
				{
					const bool bDeck = bHasBridgeDeckProfile[k] != 0;
					const bool bStart = bDeck && (k == 0 || !bHasBridgeDeckProfile[k - 1]);
					const bool bEnd = bDeck && (k == Count || !bHasBridgeDeckProfile[k + 1]);
					if (!bStart && !bEnd) continue;
					const double Step = BridgeDeckZ[k] - Ribbon.St[k].Z;
					for (int32 j = 0; j <= Count; ++j)
					{
						if (bHasBridgeDeckProfile[j]) continue;
						if ((bStart && j > k) || (bEnd && j < k)) continue;
						const double D = FMath::Abs(S[j] - S[k]);
						if (D >= ApproachFadeM) continue;
						const double Wt = 1.0 - FMath::SmoothStep(0.0, ApproachFadeM, D);
						if (Wt > FadeWeight[j]) { FadeWeight[j] = Wt; Fade[j] = Step * Wt; }
					}
				}
				for (int32 k = 0; k <= Count; ++k)
				{
					if (bHasBridgeDeckProfile[k]) Ribbon.St[k].Z = BridgeDeckZ[k];
					else Ribbon.St[k].Z += Fade[k];
				}
			}

			// 4. Boundary pins: an end on the tile edge takes the neighbour's contract or
			// the shared ground height there.
			Ribbon.bStartOnBoundary = OnBoundary(Ribbon.St[0].C, Side);
			Ribbon.bEndOnBoundary = OnBoundary(Ribbon.St.Last().C, Side);
			const FOsdsSeamEnd* Contract[2] = { nullptr, nullptr };
			if (Span == 0 && ChainContract[0] != INDEX_NONE && Ribbon.bStartOnBoundary) Contract[0] = &NeighbourEnds[ChainContract[0]];
			if (Span + 2 == Splits.Num() && ChainContract[1] != INDEX_NONE && Ribbon.bEndOnBoundary) Contract[1] = &NeighbourEnds[ChainContract[1]];
			// Without a neighbour's contract, each half of the seam section clears the shared
			// ground under it on its own: the side that is low lifts, the other stays (a tilt, not
			// a lift of the whole section). It is solved on the section as built: the curve's bank
			// EndE and the crown that bank leaves. Returns the lift each edge needs (left, right; >= 0).
			auto SeamEdgeLift = [&](const FOsdsRibbonStation& St, double EndE)
			{
				const double CrownE = OsdsRoadSection::Crown * (1.0 - FMath::Min(1.0, FMath::Abs(EndE) / OsdsRoadSection::Crown));
				const double EdgeL = St.Z + EndE * St.HalfW - CrownE * St.HalfW;
				const double EdgeR = St.Z - EndE * St.HalfW - CrownE * St.HalfW;
				const double Clear = OsdsRoadSection::RuralShoulderDropM + SeamClearM;
				double Lift[2] = { 0.0, 0.0 };
				for (double L = -St.HalfW; L <= St.HalfW + 1e-6; L += 0.5)
				{
					const double Ground = Tile.HeightAtUnit((St.C + St.R * L) / Side);
					const double F = FMath::Abs(L) / FMath::Max(St.HalfW, 0.01);
					const double Road = FMath::Lerp(St.Z, L < 0.0 ? EdgeL : EdgeR, F); // the section is linear centre to edge
					// A point at F of the half rises with its edge's lift (the centre half as much, which
					// the other half's lift covers where both sides need it).
					const double Need = Ground + Clear - Road;
					if (Need > 0.0) Lift[L < 0.0 ? 0 : 1] = FMath::Max(Lift[L < 0.0 ? 0 : 1], Need / FMath::Max(F, 0.5));
				}
				return FVector2d(Lift[0], Lift[1]);
			};
			// The pin fades over a span long enough that it changes the grade by 1 % at most (a
			// smoothstep's steepest slope is 1.5 x rise / span), no longer than half the ribbon so
			// the two ends do not overlap. The clearance always wins: on a short stub the fade is
			// steeper rather than the ground coming through the road at the tile edge.
			const double HalfRibbon = 0.5 * FMath::Max(S1 - S0, 1.0);
			const double MaxSpan = FMath::Max(HalfRibbon, 1.0);
			auto EndLift = [&](int32 End, const TArray<double>& Bank, double& OutDelta, double& OutTilt, double& OutSpan)
			{
				OutDelta = 0.0; OutTilt = 0.0; OutSpan = PinSpanM;
				const bool bOn = End == 0 ? Ribbon.bStartOnBoundary : Ribbon.bEndOnBoundary;
				if (!bOn) return;
				const FOsdsRibbonStation& St = End == 0 ? Ribbon.St[0] : Ribbon.St[Count];
				if (Contract[End])
				{
					// A contracted end meets the neighbour exactly, up or down.
					OutDelta = Contract[End]->HC - St.Z;
					OutSpan = FMath::Min(FMath::Max(PinSpanM, 150.0 * FMath::Abs(OutDelta)), FMath::Max(MaxSpan, PinSpanM * 0.5));
					return;
				}
				// A bridge deck has its own authored chain profile. Pinning this end to
				// bare earth below the span made it jump at seams and vary by build order.
				if (St.bBridge) return;
				// No contract: the neighbour may be building at the same time without one either, so
				// the seam section must come out the same from both sides. It is pinned to a height
				// that depends only on the shared ground under the seam (the centre that clears it
				// across the carriageway with a plain crown), with no bank there (the bank eases to 0
				// at this end). A lift relative to this tile's own profile, or a tilt solved on its own
				// bank, made each side different: a 9.9 cm step on CA-1 (v2.0.2 pre-flight).
				// A banked race track is the exception: its bank follows the map position, the same from
				// both sides, so the pin takes it in. Without it the low edge sat metres under the shared
				// ground and the section was lifted afterwards by up to 3.5 m over 30 m (hard jolts at
				// Daytona and Talladega).
				const double BankE = Ribbon.bTrack && !Ribbon.bPit && bTrackFrame ? Bank[End == 0 ? 0 : Count] : 0.0;
				const double CrownE = OsdsRoadSection::Crown * (1.0 - FMath::Min(1.0, FMath::Abs(BankE) / OsdsRoadSection::Crown));
				double Pin = TNumericLimits<double>::Lowest();
				for (double L = -St.HalfW; L <= St.HalfW + 1e-6; L += 0.5)
				{
					// Along the tile's edge, not along this tile's own section: at a bend on the edge the two tiles' sections
					// point different ways and read other ground (#290). A banked track keeps its section: its low side is a side of it.
					const double Ground = FMath::Abs(BankE) > 1e-6 ? Tile.HeightAtUnit(OntoSeam(St.C + St.R * L, St.C, Side) / Side) : GroundAlongSeam(Tile, St.C, L, Side);
					Pin = FMath::Max(Pin, Ground + BankE * L + CrownE * FMath::Abs(L));
				}
				Pin += OsdsRoadSection::RuralShoulderDropM + SeamClearM;
				OutDelta = Pin - St.Z;
				OutTilt = 0.0;
				OutSpan = FMath::Min(FMath::Max(PinSpanM, 150.0 * FMath::Abs(OutDelta)), MaxSpan);
			};

			// A contracted end takes the neighbour's direction and width, blended in over 10 m.
			for (int32 End = 0; End < 2; ++End)
			{
				if (!Contract[End]) continue;
				++NumContractedEnds;
				const FOsdsRibbonStation& EndSt = End == 0 ? Ribbon.St[0] : Ribbon.St[Count];
				const double Orient = FVector2d::DotProduct(EndSt.T, Contract[End]->T) >= 0.0 ? 1.0 : -1.0;
				const FVector2d Target = Contract[End]->T * Orient;
				// Never as far as the ribbon's other end: that one may lie on another tile's edge (a stub across a corner).
				const double BlendM = FMath::Min(ContractBlendM, S1 - S0);
				for (int32 k = 0; k <= Count; ++k)
				{
					const double D = End == 0 ? S[k] - S0 : S1 - S[k];
					const double Wc = Smooth01(1.0 - D / BlendM);
					if (Wc <= 0.0) continue;
					FOsdsRibbonStation& St = Ribbon.St[k];
					St.T = FMath::Lerp(St.T, Target, Wc).GetSafeNormal();
					St.R = FVector2d(-St.T.Y, St.T.X);
					St.HalfW = FMath::Lerp(St.HalfW, Contract[End]->HalfW, Wc);
				}
			}

			// Superelevation from the curvature (road-grade.mjs chainProfile).
			// County roads bank out of town only: in a town a tertiary or unclassified street keeps
			// its crown like any low-speed street.
			const bool bMinor = Ribbon.Class == TEXT("tertiary") || Ribbon.Class == TEXT("unclassified");
			const double Design = (bMinor && IsTown(Ribbon.St[Count / 2].C)) ? 0.0 : DesignSpeedKmh(Ribbon.Class);
			TArray<double> E; E.Init(0.0, Count + 1);
			// A banked oval: the published figure where the station lies on the loop (OsdsTracks::BankAt),
			// raised on the oval's outside, easing to flat where a road course or an access lane leaves
			// the loop. By position only, so the tiles on both sides of a seam agree without a contract.
			TArray<uint8> TrackBank; TrackBank.Init(0, Count + 1);
			if (Ribbon.bTrack && !Ribbon.bPit && bTrackFrame)
			{
				for (int32 k = 0; k <= Count; ++k)
				{
					double Slope = 0.0, Weight = 0.0, OutsideSign = 0.0;
					if (!OsdsTracks::BankAt(TrackFrame, Ribbon.St[k].C, Ribbon.St[k].R, Ribbon.St[k].HalfW, Slope, Weight, OutsideSign)) continue;
					E[k] = -OutsideSign * Slope * Weight;
					TrackBank[k] = 1;
				}
			}
			else if (Ribbon.bTrack && !Ribbon.bPit && !CourseM.IsEmpty())
			{
				// A road course: its measured camber where the station lies on the course (E is + with the
				// left, -R, side higher; the course's right is the station's right when they run the same way).
				// By position only, as an oval's banking, so both tiles of a seam agree.
				for (int32 k = 0; k <= Count; ++k)
				{
					double CourseSlope = 0.0, CourseWeight = 0.0;
					FVector2d CourseDir;
					if (!CourseRise(Ribbon.St[k].C, CourseSlope, CourseDir, CourseWeight)) continue;
					const double Same = FVector2d::DotProduct(Ribbon.St[k].T, CourseDir) >= 0.0 ? 1.0 : -1.0;
					E[k] = -Same * CourseSlope * CourseWeight;
					TrackBank[k] = 1;
				}
			}
			else if (Design > 0.0)
			{
				TArray<double> H; H.SetNum(Count + 1);
				for (int32 k = 0; k <= Count; ++k) H[k] = FMath::Atan2(Ribbon.St[k].T.Y, Ribbon.St[k].T.X);
				for (int32 k = 0; k <= Count; ++k)
				{
					const int32 J = FMath::Min(Count, k + 5), K = FMath::Max(0, k - 5);
					const double Ds = S[J] - S[K];
					if (Ds < 4.0) continue;
					double Turn = H[J] - H[K];
					Turn = FMath::Atan2(FMath::Sin(Turn), FMath::Cos(Turn));
					const double Curvature = Turn / Ds;
					const double Radius = 1.0 / FMath::Max(FMath::Abs(Curvature), 1e-6);
					E[k] = FMath::Sign(Curvature) * FMath::Min(0.06, 0.5 * Design * Design / (127.0 * Radius));
				}
				TArray<double> Smoothed; Smoothed.SetNum(Count + 1);
				for (int32 k = 0; k <= Count; ++k) Smoothed[k] = GaussianLinear(S, E, Ones, S[k], SigmaM);
				E = Smoothed;
			}

			// Real banking is built up from the inside edge, not tipped about the middle. Where the
			// elevation model has no bank (Daytona's is flat), the low edge lay in a trench and every
			// Seam pinned the road up out of it: a jolt at each one. The section rises until its
			// low edge meets the ground, by no more than its half rise (where the model has the bank,
			// nothing).
			if (Ribbon.bTrack && !Ribbon.bPit && bTrackFrame)
			{
				TArray<double> Rise; Rise.SetNumZeroed(Count + 1);
				TArray<uint8> Shared; Shared.Init(0, Count + 1);
				TArray<double> ClearsAt, ClearsW, Cap;
				ClearsAt.SetNumZeroed(Count + 1); ClearsW.SetNumZeroed(Count + 1); Cap.SetNumZeroed(Count + 1);
				const double Margin = OsdsRoadSection::RuralShoulderDropM + SeamClearM;
				for (int32 k = 0; k <= Count; ++k)
				{
					const FOsdsRibbonStation& St = Ribbon.St[k];
					const double Half = FMath::Abs(E[k]) * St.HalfW;
					if (!TrackBank[k] || Half <= 0.0 || St.bBridge) continue;
					// The centre height that clears the ground right across, with the margin a seam's pin
					// takes: with anything less, each pin was a step up of its own.
					double Clears = TNumericLimits<double>::Lowest();
					for (double L = -St.HalfW; L <= St.HalfW + 1e-6; L += 0.5)
					{
						Clears = FMath::Max(Clears, Tile.HeightAtUnit((St.C + St.R * L) / Side) + E[k] * L);
					}
					ClearsAt[k] = Clears; ClearsW[k] = 1.0; Cap[k] = Half + Margin;
					// Where another mapped road shares this carriageway (its centre line on it: a warm-up
					// lane under a road course, an oval under its infield course), the junction makes the
					// two one surface at that road's height: no rise there, eased back over 60 m. Raised,
					// the Indianapolis road course stood 0.56 m over the warm-up lane and dropped in one step.
					for (const FOsdsRoadRow& Other : Tile.Roads)
					{
						if (Shared[k] || (Other.Name == Ribbon.Name && Other.Class == Ribbon.Class)) continue;
						for (int32 q = 0; q + 1 < Other.Points.Num() && !Shared[k]; ++q)
						{
							const FVector2d A = Other.Points[q] * Side, B = Other.Points[q + 1] * Side;
							Shared[k] = FVector2d::Distance(St.C, FMath::ClosestPointOnSegment2D(St.C, A, B)) < St.HalfW ? 1 : 0;
						}
					}
				}
				// The clearing height follows the elevation model's own bumps (a dip of 0.6 m over a tunnel
				// in Texas's turn 3 made a 0.8 m dip in the track): it is smoothed as the profile is.
				for (int32 k = 0; k <= Count; ++k)
				{
					if (ClearsW[k] <= 0.0) continue;
					const double Smoothed = GaussianLinear(S, ClearsAt, ClearsW, S[k], RiseClearSigmaM);
					Rise[k] = FMath::Clamp((FMath::IsFinite(Smoothed) ? Smoothed : ClearsAt[k]) + Margin - Ribbon.St[k].Z, 0.0, Cap[k]);
				}
				for (int32 k = 0; k <= Count; ++k)
				{
					double Keep = 1.0;
					for (int32 j = 0; j <= Count; ++j)
					{
						if (Shared[j]) Keep = FMath::Min(Keep, Smooth01(FMath::Abs(S[k] - S[j]) / SharedFadeM));
					}
					Rise[k] *= Keep;
				}
				// Smoothed round a lap's join as the profile is.
				TArray<double> RiseS = S, RiseZ = Rise;
				if (Count > 2 && FVector2d::Distance(Ribbon.St[0].C, Ribbon.St[Count].C) < 3.0)
				{
					const double LapM = S[Count] - S[0];
					const double Reach = 3.0 * RiseSigmaM;
					TArray<double> HeadS, HeadZ;
					for (int32 k = 0; k < Count; ++k)
					{
						if (S[k] - LapM >= S[0] - Reach) { HeadS.Add(S[k] - LapM); HeadZ.Add(Rise[k]); }
					}
					RiseS.Insert(HeadS, 0); RiseZ.Insert(HeadZ, 0);
					for (int32 k = 1; k <= Count && S[k] + LapM <= S[Count] + Reach; ++k)
					{
						RiseS.Add(S[k] + LapM); RiseZ.Add(Rise[k]);
					}
				}
				TArray<double> RiseW; RiseW.Init(1.0, RiseS.Num());
				for (int32 k = 0; k <= Count; ++k)
				{
					const double Up = GaussianLinear(RiseS, RiseZ, RiseW, S[k], RiseSigmaM);
					if (FMath::IsFinite(Up)) Ribbon.St[k].Z += FMath::Max(Up, 0.0);
				}
			}

			// The seam lifts and tilts, solved on the built section (the bank E is known now).
			double Delta0, Tilt0, Span0, Delta1, Tilt1, Span1;
			EndLift(0, E, Delta0, Tilt0, Span0);
			EndLift(1, E, Delta1, Tilt1, Span1);
			// Two uncontracted ends have their spans capped at half the ribbon each, so their sum is never more than its
			// length: a road cutting a tile's corner (5.5 m in rural Maine) got two 2.7 m ramps, -4 % then 29 % on a
			// 12 % hill. A stub no longer than two pin spans always blends.
			const bool bFreeStub = !Contract[0] && !Contract[1] && (S1 - S0) <= 2.0 * PinSpanM;
			const bool bBlendEnds = Ribbon.bStartOnBoundary && Ribbon.bEndOnBoundary && (bFreeStub || (S1 - S0) < Span0 + Span1);
			// The grade a contracted end must bend by: the neighbour's grade toward the seam, turned to this
			// side (rising toward the seam there is falling away from it here), against this profile's own.
			double GradeFix[2] = { 0.0, 0.0 };
			for (int32 End = 0; End < 2; ++End)
			{
				if (!Contract[End] || !Contract[End]->bHasGrade || Count < 2) continue;
				const int32 Ke = End == 0 ? 0 : Count;
				int32 Ki = Ke;
				while (Ki >= 0 && Ki <= Count && FMath::Abs(S[Ki] - S[Ke]) < 6.0) Ki += End == 0 ? 1 : -1; // the grade over 6 m (estimate)
				Ki = FMath::Clamp(Ki, 0, Count);
				const double D = FMath::Abs(S[Ki] - S[Ke]);
				if (D < 0.5) continue;
				const double Own = (Ribbon.St[Ke].Z - Ribbon.St[Ki].Z) / D;   // rising toward the seam, here
				const double Want = -Contract[End]->Grade;
				// The term D (1 - D/Span)^2 has slope 1 at the end going inward, so the grade toward the seam
				// changes by -GradeFix.
				// At most 8 %: a larger correction is a bad contract, not a grade (estimate).
				GradeFix[End] = FMath::Clamp(Own - Want, -0.08, 0.08);
			}
			// A race track's whole lap in one ribbon meets itself: its two ends were fitted to the ground
			// apart, so the last stretch eases to the start's height (a 15 cm step at Bristol).
			const bool bOwnLap = Ribbon.bTrack && !Ribbon.bStartOnBoundary && !Ribbon.bEndOnBoundary && Count > 2
				&& FVector2d::Distance(Ribbon.St[0].C, Ribbon.St[Count].C) < 3.0;
			const double LapStepM = bOwnLap ? Ribbon.St[0].Z - Ribbon.St[Count].Z : 0.0;
			for (int32 k = 0; k <= Count; ++k)
			{
				FOsdsRibbonStation& St = Ribbon.St[k];
				const double FromStart = St.S - S0;
				const double FromEnd = S1 - St.S;
				double W0 = Ribbon.bStartOnBoundary ? Smooth01(1.0 - FromStart / Span0) : 0.0;
				double W1 = Ribbon.bEndOnBoundary ? Smooth01(1.0 - FromEnd / Span1) : 0.0;
				// A short ribbon pinned at both ends (a stub between two seams) blends one pin into
				// the other over its whole length, instead of two steep ramps that meet in the middle.
				if (bBlendEnds)
				{
					const double T = Smooth01(FromStart / FMath::Max(S1 - S0, 0.01));
					W0 = 1.0 - T;
					W1 = T;
				}
				St.Z += Delta0 * W0 + Delta1 * W1;
				St.Z += LapStepM * Smooth01(1.0 - FromEnd / LapBlendM);
				// A contracted end meets the neighbour's grade too: with the heights alone the grade broke at
				// the seam (3 % at COTA and Road Atlanta, kinks of 0.012-0.018 1/m felt at speed). A term
				// D (1 - D/Span)^2 bends the grade at the end by GradeFix and is gone by the pin span.
				if (!bBlendEnds)
				{
					for (int32 End = 0; End < 2; ++End)
					{
						const double PinSpan = End == 0 ? Span0 : Span1;
						const double D = End == 0 ? FromStart : FromEnd;
						if (GradeFix[End] != 0.0 && D < PinSpan) St.Z += GradeFix[End] * D * FMath::Square(1.0 - D / PinSpan);
					}
				}
				// Banking runs on across tile seams: an end with the neighbour's contract eases to the
				// neighbour's edge superelevation over the pin span; an end without one keeps its
				// own (the neighbour, built later, takes it as its contract). It used to run out
				// to flat over the last 30 m of every tile, so long bends lost their banking at
				// each seam.
				double Ek = FMath::IsFinite(E[k]) ? E[k] : 0.0;
				for (int32 End = 0; End < 2; ++End)
				{
					if (!Contract[End]) continue;
					const double Wb = Smooth01(1.0 - (End == 0 ? FromStart : FromEnd) / PinSpanM);
					if (Wb <= 0.0) continue;
					const FOsdsSeamEnd& Ce = *Contract[End];
					const FOsdsRibbonStation& EndSt = End == 0 ? Ribbon.St[0] : Ribbon.St[Count];
					const bool bSame = FVector2d::DotProduct(EndSt.T, Ce.T) >= 0.0;
					const double Their = Ce.HalfW > 0.1 ? (Ce.HL - Ce.HR) / (2.0 * Ce.HalfW) : 0.0;
					Ek = FMath::Lerp(Ek, bSame ? Their : -Their, Wb);
				}
				// An uncontracted end has no bank at the seam (both sides agree), eased like its pin.
				// A track's banking is the same on both sides by construction: it keeps it.
				if (Ribbon.bStartOnBoundary && !Contract[0] && !TrackBank[k]) Ek *= 1.0 - W0;
				if (Ribbon.bEndOnBoundary && !Contract[1] && !TrackBank[k]) Ek *= 1.0 - W1;
				Ek += Tilt0 * W0 + Tilt1 * W1;
				const double MaxE = Ribbon.bTrack ? OsdsTracks::MaxBankSlope : 0.08;
				St.E = FMath::Clamp(Ek, -MaxE, MaxE);
				const double Crown = OsdsRoadSection::Crown * (1.0 - FMath::Min(1.0, FMath::Abs(St.E) / OsdsRoadSection::Crown));
				St.HC = St.Z;
				St.HL = St.Z + St.E * St.HalfW - Crown * St.HalfW;
				St.HR = St.Z - St.E * St.HalfW - Crown * St.HalfW;
				St.HQL = 0.5 * (St.HL + St.HC);
				St.HQR = 0.5 * (St.HR + St.HC);
			}
			// The crown and the bank clamp change the edges after the solve: check the finished seam
			// section of an uncontracted end against the ground and lift what is still short, with
			// the same fade.
			for (int32 End = 0; End < 2; ++End)
			{
				if (Contract[End] || !(End == 0 ? Ribbon.bStartOnBoundary : Ribbon.bEndOnBoundary)) continue;
				const FOsdsRibbonStation& EndSt = End == 0 ? Ribbon.St[0] : Ribbon.St[Count];
				// A deck keeps its own height, as in EndLift: a slope beside it is not under it (Glenwood
				// Canyon: the canyon wall 8 m off I-70 lifted the deck 7 m at the seam).
				if (EndSt.bBridge) continue;
				double Short = 0.0;
				const double Clear = OsdsRoadSection::RuralShoulderDropM + SeamClearM;
				for (double L = -EndSt.HalfW; L <= EndSt.HalfW + 1e-6; L += 0.5)
				{
					// The points of EndLift's pin: others would lift one tile's end and not the other's.
					const double Ground = FMath::Abs(EndSt.E) > 1e-6 ? Tile.HeightAtUnit(OntoSeam(EndSt.C + EndSt.R * L, EndSt.C, Side) / Side) : GroundAlongSeam(Tile, EndSt.C, L, Side);
					Short = FMath::Max(Short, Ground + Clear - EndSt.Height(L));
				}
				if (Short <= 1e-4) continue;
				const double EndSpan = End == 0 ? Span0 : Span1;
				for (int32 k = 0; k <= Count; ++k)
				{
					FOsdsRibbonStation& St = Ribbon.St[k];
					const double From = End == 0 ? St.S - S0 : S1 - St.S;
					const double Wf = bBlendEnds ? (End == 0 ? 1.0 - Smooth01((St.S - S0) / FMath::Max(S1 - S0, 0.01)) : Smooth01((St.S - S0) / FMath::Max(S1 - S0, 0.01)))
						: Smooth01(1.0 - From / EndSpan);
					if (Wf <= 0.0) continue;
					const double Up = Short * Wf;
					St.Z += Up; St.HC += Up; St.HL += Up; St.HR += Up; St.HQL += Up; St.HQR += Up;
				}
			}
			// The seam section is the neighbour's, exactly.
			for (int32 End = 0; End < 2; ++End)
			{
				if (!Contract[End]) continue;
				FOsdsRibbonStation& St = End == 0 ? Ribbon.St[0] : Ribbon.St[Count];
				const bool bSame = FVector2d::DotProduct(St.T, Contract[End]->T) >= 0.0;
				St.C = Contract[End]->P;
				St.HalfW = Contract[End]->HalfW;
				St.HC = St.Z = Contract[End]->HC;
				St.HL = bSame ? Contract[End]->HL : Contract[End]->HR;
				St.HR = bSame ? Contract[End]->HR : Contract[End]->HL;
				St.HQL = 0.5 * (St.HL + St.HC);
				St.HQR = 0.5 * (St.HR + St.HC);
				// Its banking too, so the next build that contracts to this tile reads it back.
				St.E = St.HalfW > 0.1 ? (St.HL - St.HR) / (2.0 * St.HalfW) : 0.0;
			}

			// 6. Edge treatment from mapped evidence.
			for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
			{
				FOsdsRibbonSide& RS = Ribbon.Sides[SideIndex];
				RS.Edge.Init(EOsdsRoadEdge::Town, Count + 1);
				RS.SidewalkM.Init(static_cast<float>(OsdsRoadSection::DefaultSidewalkM), Count + 1);
				RS.Cut.Init(0, Count + 1);
			}
			TArray<uint8> Kerb[2];
			TArray<float> Beyond[2];
			for (int32 s = 0; s < 2; ++s) { Kerb[s].Init(0, Count + 1); Beyond[s].Init(0.f, Count + 1); }
			const int32 Reach = FMath::CeilToInt((KerbSidewalkMaxM + 12.0) / WalkBin);
			for (int32 k = 0; k <= Count; ++k)
			{
				const FOsdsRibbonStation& St = Ribbon.St[k];
				const bool bTown = IsTown(St.C);
				// A race track has grass, an apron or a wall at its edge, never a kerb and sidewalk.
				const EOsdsRoadEdge Base = (bTown && !Ribbon.bTrack) || Ribbon.bService ? EOsdsRoadEdge::Town : EOsdsRoadEdge::Rural;
				Ribbon.Sides[0].Edge[k] = Base;
				Ribbon.Sides[1].Edge[k] = Base;
				if (Ribbon.bService || Ribbon.bTrack || Walks.Num() == 0) continue;
				const FIntPoint Home(FMath::FloorToInt(St.C.X / WalkBin), FMath::FloorToInt(St.C.Y / WalkBin));
				for (int32 dx = -Reach; dx <= Reach; ++dx)
				for (int32 dy = -Reach; dy <= Reach; ++dy)
				{
					const TArray<FWalk>* Cell = Walks.Find(Home + FIntPoint(dx, dy));
					if (!Cell) continue;
					for (const FWalk& Walk : *Cell)
					{
						const FVector2d D = (Walk.B - Walk.A).GetSafeNormal();
						const double Denom = FVector2d::DotProduct(D, St.T);
						if (FMath::Abs(Denom) < KerbParallel) continue;
						const double Sw = FVector2d::DotProduct(St.C - Walk.A, St.T) / Denom;
						if (Sw < -0.5 || Sw > FVector2d::Distance(Walk.A, Walk.B) + 0.5) continue;
						const double Lat = FVector2d::DotProduct(Walk.A + D * Sw - St.C, St.R);
						const double Out = FMath::Abs(Lat) - St.HalfW;
						if (Out < KerbSidewalkMinM || Out > KerbSidewalkMaxM) continue;
						const int32 SideIndex = Lat > 0.0 ? 1 : 0;
						// The sidewalk reaches from behind the curb to the far side of the mapped walk.
						const double Width = Out + 0.5 * Walk.WidthM - OsdsRoadSection::GutterM - OsdsRoadSection::CurbTopM;
						if (Kerb[SideIndex][k] == 0 || Width < Beyond[SideIndex][k])
						{
							Beyond[SideIndex][k] = static_cast<float>(Width);
						}
						Kerb[SideIndex][k] = 1;
					}
				}
			}
			// A shop street has a kerb and a sidewalk whether or not the map draws one (4.2; Ocean Drive's west side was
			// a flush edge and a lawn): where most of a side has real buildings standing close to it.
			if (!Ribbon.bService && !Ribbon.bTrack && !Ribbon.bUnpaved && Ribbon.Class != TEXT("motorway") && Ribbon.Class != TEXT("trunk"))
			{
				for (int32 s = 0; s < 2; ++s)
				{
					TArray<double> Wall;
					for (int32 k = 0; k <= Count; ++k)
					{
						const FOsdsRibbonStation& St = Ribbon.St[k];
						Wall.Add(IsTown(St.C) && !St.bBridge ? Fronts.WallM(St.C + St.R * (s == 0 ? -St.HalfW : St.HalfW), St.R * (s == 0 ? -1.0 : 1.0)) : -1.0);
					}
					TArray<uint8> Front;
					TArray<double> At;
					for (int32 k = 0; k <= Count; ++k)
					{
						Front.Add(!Kerb[s][k] && FOsdsStreetFronts::IsFront(Ribbon.St, Wall, k) ? 1 : 0);
						At.Add(Ribbon.St[k].S);
					}
					FOsdsStreetFronts::CloseGaps(Front, Kerb[s], At);
					for (int32 k = 0; k <= Count; ++k)
					{
						if (!Front[k] || Ribbon.St[k].bBridge) continue;
						Kerb[s][k] = 1;
						if (Wall[k] > 0.0) Beyond[s][k] = static_cast<float>(FMath::Max(1.2, Wall[k] - OsdsRoadSection::GutterM - OsdsRoadSection::CurbTopM - 0.3));
					}
				}
			}
			for (int32 s = 0; s < 2; ++s)
			{
				FillGaps(Kerb[s], KerbFillStations);
				DropShort(Kerb[s], KerbMinStations);
				// One sidewalk width per run (median, 0.25 m steps), so the outer edge is a straight line.
				int32 i = 0;
				while (i <= Count)
				{
					if (Kerb[s][i] != 1) { ++i; continue; }
					int32 j = i;
					TArray<float> Widths;
					while (j <= Count && Kerb[s][j] == 1) { if (Beyond[s][j] > 0.f) Widths.Add(Beyond[s][j]); ++j; }
					Widths.Sort();
					double Median = Widths.Num() ? Widths[Widths.Num() / 2] : OsdsRoadSection::DefaultSidewalkM;
					// A run reaching a seam takes the standard width, which the neighbour also uses there.
					if ((i == 0 && Ribbon.bStartOnBoundary) || (j > Count && Ribbon.bEndOnBoundary)) Median = OsdsRoadSection::DefaultSidewalkM;
					const float Width = static_cast<float>(FMath::Clamp(FMath::RoundToDouble(Median * 4.0) / 4.0, 1.2, 4.0));
					for (int32 k = i; k < j; ++k)
					{
						Ribbon.Sides[s].Edge[k] = EOsdsRoadEdge::Kerb;
						Ribbon.Sides[s].SidewalkM[k] = Width;
					}
					i = j;
				}
			}
			// Corner ends run on past the corner by the half width (square outside corner).
			for (int32 End = 0; End < 2; ++End)
			{
				const bool bCornerEnd = End == 0 ? Span > 0 : Span + 2 < Splits.Num();
				if (!bCornerEnd) continue;
				// Not where it was cut at an oval: the cut is already where the last corner belongs. Run on, a 7 m street
				// lay 3.5 m farther under the lap (and, without the Seam Web, an angled one's corner 0.5 m on it).
				const int32 Beside = End == 0 ? Span - 1 : Span + 1;
				if (SpanOnTrack.IsValidIndex(Beside) && SpanOnTrack[Beside]) continue;
				FOsdsRibbonStation Ext = End == 0 ? Ribbon.St[0] : Ribbon.St.Last();
				const double Run = Ext.HalfW;
				Ext.C += Ext.T * (End == 0 ? -Run : Run);
				Ext.S += End == 0 ? -Run : Run;
				const int32 From = End == 0 ? 0 : Ribbon.St.Num() - 1;
				for (int32 s = 0; s < 2; ++s)
				{
					const EOsdsRoadEdge EdgeCopy = Ribbon.Sides[s].Edge[From];
					const float WalkCopy = Ribbon.Sides[s].SidewalkM[From];
					const int32 At = End == 0 ? 0 : Ribbon.Sides[s].Edge.Num();
					Ribbon.Sides[s].Edge.Insert(EdgeCopy, At);
					Ribbon.Sides[s].SidewalkM.Insert(WalkCopy, At);
					Ribbon.Sides[s].Cut.Insert(0, At);
				}
				Ribbon.St.Insert(Ext, End == 0 ? 0 : Ribbon.St.Num());
			}
			Ribbons.Add(MoveTemp(Ribbon));
		}
	}

	// 5. Junction joins: major roads first; a lower ribbon takes the height of the
	// carriageway it overlaps and fades back to its own profile over JoinFadeM.
	TArray<int32> Order;
	for (int32 r = 0; r < Ribbons.Num(); ++r) Order.Add(r);
	// A racing surface is laid before anything else of its rank, the oval's loop first (the share of its
	// stations on the loop), then the longest: what joins it (a road course, a pit lane) takes its shape.
	// Laid after the Kansas road course, the oval's inner quarter was capped 1.7 m down to it in turn 1.
	TArray<double> LoopShare;
	LoopShare.Init(0.0, Ribbons.Num());
	for (int32 r = 0; r < Ribbons.Num(); ++r)
	{
		const FOsdsRibbon& Rb = Ribbons[r];
		if (!bTrackFrame || !Rb.bTrack || Rb.bPit || Rb.St.Num() == 0) continue;
		double Sum = 0.0;
		for (const FOsdsRibbonStation& St : Rb.St)
		{
			double Slope = 0.0, Weight = 0.0, OutsideSign = 0.0;
			if (OsdsTracks::BankAt(TrackFrame, St.C, St.R, St.HalfW, Slope, Weight, OutsideSign)) Sum += Weight;
		}
		LoopShare[r] = FMath::RoundToDouble(10.0 * Sum / Rb.St.Num()) / 10.0;
	}
	// On a banked oval only the lap owns the racing surface: a raceway ribbon mostly off the loop, or whose
	// line strays from the mapped line, is a pit lane, a pit connector or a road course and yields to it.
	// Bristol's unnamed pit connectors (OSM w852971859, w852971860) ran inside the 15 m width beside the lap
	// at the start line, coplanar with it: a 7.5 cm step and 16 jolts in a visible race (2026-12-21).
	// Without a fitted surface there is nothing to yield to: every raceway ribbon then joins as before.
	if (bOvalRules && bTrackFrame && Track && Track->bBanked && OsdsTracks::SurfaceFor(TrackFrame).IsValid())
	{
		const double LapHalf = 0.5 * FMath::Max(Track->WidthM, 1.0);
		for (int32 r = 0; r < Ribbons.Num(); ++r)
		{
			FOsdsRibbon& Rb = Ribbons[r];
			if (!Rb.bTrack) continue;
			double Off = 0.0;
			for (const FOsdsRibbonStation& St : Rb.St) Off += FMath::Abs(-OsdsTracks::InFromBottomEdge(TrackFrame, St.C) - LapHalf);
			Off /= FMath::Max(1, Rb.St.Num());
			Rb.bYieldsToOval = Rb.bPit || LoopShare[r] < LapShareMin || Off > LapStrayM;
		}
	}
	Order.Sort([this, &LoopShare](int32 A, int32 B)
	{
		const FOsdsRibbon& RA = Ribbons[A];
		const FOsdsRibbon& RB = Ribbons[B];
		// The track owns its ground: a racing surface is laid before any street, whatever the street's class
		// (ClassRank gives a raceway 1, so a tertiary road used to be laid first and the track joined it).
		const bool bRacingA = RA.bTrack && !RA.bPit, bRacingB = RB.bTrack && !RB.bPit;
		if (bOvalRules && bRacingA != bRacingB) return bRacingA;
		if (RA.Rank != RB.Rank) return RA.Rank > RB.Rank;
		if (bRacingA != bRacingB) return bRacingA;
		// The lap before whatever yields to it: a ribbon joins only what was laid earlier, and the lap never joins
		// one that yields. Sorted by loop share alone, a pit connector beside the lap could be laid first, and then
		// neither met the other.
		if (RA.bYieldsToOval != RB.bYieldsToOval) return RB.bYieldsToOval;
		if (bRacingA && LoopShare[A] != LoopShare[B]) return LoopShare[A] > LoopShare[B];
		return RA.St.Num() > RB.St.Num();
	});
	TArray<FOsdsRibbon> Sorted;
	Sorted.Reserve(Ribbons.Num());
	for (int32 r : Order) Sorted.Add(MoveTemp(Ribbons[r]));
	Ribbons = MoveTemp(Sorted);
	// One surface on a banked oval (OsdsTracks::SurfaceFor): every racing ribbon takes it where a section
	// point lies on the oval, easing back to its own height over 45 m past the oval's edge. A road
	// course is a ribbon with its own section, turned against the oval by up to 30 deg; two tilted planes
	// that cross made a ridge, and two tiles that could not see each other's ribbons made a step (Kansas:
	// 0.3-0.7 m steps at a seam and a tile corner; road course waves of 0.6-0.9 m at Kansas, Texas and
	// Michigan). The same heights in every tile and every ribbon; the joins then find nothing to move.
	if (bTrackFrame && Track && Track->bBanked)
	{
		if (const TSharedPtr<const FOsdsTrackSurface> Surface = OsdsTracks::SurfaceFor(TrackFrame))
		{
			OvalFrame = MakeShared<FOsdsTrackFrame>(TrackFrame);
			OvalSurface = Surface;
			// The pit road too where it lies on the oval: Bristol maps its pit road as a loop right round the inside,
			// and a flat pit ribbon over the banking's foot showed in the turns as a grey band with dark pit boxes
			// hanging over the track (the Owner's "floating grey shape"; Daytona's too). Off the oval W is 0: unchanged.
			for (FOsdsRibbon& Ribbon : Ribbons)
			{
				if (!Ribbon.bTrack) continue;
				for (FOsdsRibbonStation& St : Ribbon.St)
				{
					if (St.bBridge) continue;
					bool bChanged = false;
					for (int32 c = 0; c < 5; ++c)
					{
						double Z = 0.0, W = 0.0;
						const FVector2d P = St.C + St.R * (FOsdsRibbonStation::ColumnOffset(c) * St.HalfW);
						if (bOvalRules)
						{
							if (!OvalTakeAt(Ribbon, P, Z, W)) continue;
							St.Column(c) = FMath::Lerp(St.Column(c), Z, W);
							Ribbon.bOnOval |= W >= 0.999;
							bChanged = true;
							continue;
						}
						if (!OsdsTracks::SurfaceAt(TrackFrame, *Surface, P, Z, W)) continue;
						St.Column(c) = FMath::Lerp(St.Column(c), Z, FMath::Min(W, 1.0));
						// Where it lies on the racing carriageway itself, a pit ribbon stays just under it: the two
						// surfaces in one plane fought for the pixels in ragged dark blocks.
						if (Ribbon.bPit && W >= 0.999) St.Column(c) -= 0.08;
						bChanged = true;
					}
					if (!bChanged) continue;
					St.Z = St.HC;
					if (St.HalfW > 0.01) St.E = (St.HL - St.HR) / (2.0 * St.HalfW);
				}
			}
		}
	}
	// A street, service or access way beside an oval (on its apron or infield edge) lies on the apron's
	// ground as the pit lane does, so the ground, the lane and the street are one surface there.
	if (bOvalRules && OvalFrame && OvalSurface)
	{
		for (FOsdsRibbon& Ribbon : Ribbons)
		{
			if (Ribbon.bTrack) continue;
			for (FOsdsRibbonStation& St : Ribbon.St)
			{
				if (St.bBridge) continue;
				bool bChanged = false;
				for (int32 c = 0; c < 5; ++c)
				{
					double Z = 0.0, W = 0.0;
					const FVector2d P = St.C + St.R * (FOsdsRibbonStation::ColumnOffset(c) * St.HalfW);
					if (!OvalTakeAt(Ribbon, P, Z, W)) continue;
					St.Column(c) = FMath::Lerp(St.Column(c), Z, FMath::Min(W, 1.0));
					Ribbon.bOnOval |= W >= 0.999;
					bChanged = true;
				}
				if (!bChanged) continue;
				St.Z = St.HC;
				if (St.HalfW > 0.01) St.E = (St.HL - St.HR) / (2.0 * St.HalfW);
			}
		}
	}
	// Before anything joins: which road goes over at each crossing. The joins below know roads by height alone, and
	// a mapped bridge often comes in under 3 m over the road it crosses (204 of 315 crossings in 101 cached Tiles, on the
	// coarse elevation model), so it was pulled down onto it.
	if (OsdsCrossings::Enabled()) ResolveCrossings();
	auto Apart = [this](int32 Ribbon, double S, const FOsdsRoadHit& Hit)
	{
		if (!Ribbons.IsValidIndex(Hit.Ribbon)) return false; // a pad
		const TArray<FOsdsRibbonStation>& St = Ribbons[Hit.Ribbon].St;
		if (!St.IsValidIndex(Hit.Station + 1)) return false;
		return SeparatedAt(Ribbon, S, Hit.Ribbon, FMath::Lerp(St[Hit.Station].S, St[Hit.Station + 1].S, Hit.T));
	};
	// A race track's end on a Seam goes on in the next tile: the joins see it reach on 8 m
	// (Kansas: the road course's end section leaned 4 m across the Seam over the oval; 8 m is twice that,
	// estimate).
	OpenEndReachM = 8.0;
	struct FJoinColumns { TArray<FVector2d> XY[5]; };
	TMap<int32, FJoinColumns> JoinColumns;
	auto JoinHeight = [&](const FVector2d& P, const FOsdsRoadHit& Hit, double EdgeReach = 0.0) -> TOptional<double>
	{
		if (Hit.Ribbon < 0) return Hit.Height;
		const FOsdsRibbon& Target = Ribbons[Hit.Ribbon];
		FJoinColumns& Columns = JoinColumns.FindOrAdd(Hit.Ribbon);
		if (Columns.XY[0].IsEmpty())
		{
			BuildRibbonColumns(Target, Columns.XY);
		}
		// Match the two planar triangles emitted for each strip quad. Interpolating the
		// profile along and then across the road can put the joining asphalt above the mesh.
		double Height = TNumericLimits<double>::Lowest();
		auto Sample = [&](const FVector& A, const FVector& B, const FVector& C)
		{
			const FVector2d AB(B.X - A.X, B.Y - A.Y), AC(C.X - A.X, C.Y - A.Y), AP(P.X - A.X, P.Y - A.Y);
			const double Det = FVector2d::CrossProduct(AB, AC);
			if (FMath::IsNearlyZero(Det, 1e-10)) return;
			const double WB = FVector2d::CrossProduct(AP, AC) / Det;
			const double WC = FVector2d::CrossProduct(AB, AP) / Det;
			if (WB < -1e-7 || WC < -1e-7 || WB + WC > 1.0 + 1e-7) return;
			Height = FMath::Max(Height, A.Z + (B.Z - A.Z) * WB + (C.Z - A.Z) * WC);
		};
		auto Vertex = [&](int32 Station, int32 Col)
		{
			const FVector2d XY = Columns.XY[Col][Station];
			return FVector(XY.X, XY.Y, Target.St[Station].Column(Col));
		};
		for (int32 Station = FMath::Max(0, Hit.Station - 1); Station <= FMath::Min(Hit.Station + 1, Target.St.Num() - 2); ++Station)
		{
			for (int32 Col = 0; Col < 4; ++Col)
			{
				const FVector A = Vertex(Station, Col), B = Vertex(Station + 1, Col);
				const FVector C = Vertex(Station + 1, Col + 1), D = Vertex(Station, Col + 1);
				Sample(A, B, C);
				Sample(A, C, D);
			}
		}
		if (Height != TNumericLimits<double>::Lowest()) return Height;
		if (EdgeReach <= 0.0) return {};
		// An outside cap follows the nearest point of the emitted edge. Projection
		// onto the centreline can return a different station on a splayed ribbon.
		double Nearest = FMath::Square(EdgeReach);
		TOptional<double> EdgeHeight;
		for (int32 Station = FMath::Max(0, Hit.Station - 1); Station <= FMath::Min(Hit.Station + 1, Target.St.Num() - 2); ++Station)
		{
			for (int32 Col : { 0, 4 })
			{
				const FVector2d A = Columns.XY[Col][Station];
				const FVector2d D = Columns.XY[Col][Station + 1] - A;
				const double LengthSq = D.SizeSquared();
				if (LengthSq <= UE_DOUBLE_SMALL_NUMBER) continue;
				const double T = FMath::Clamp(FVector2d::DotProduct(P - A, D) / LengthSq, 0.0, 1.0);
				const double DistSq = FVector2d::DistSquared(P, A + D * T);
				if (DistSq >= Nearest) continue;
				Nearest = DistSq;
				EdgeHeight = FMath::Lerp(Target.St[Station].Column(Col), Target.St[Station + 1].Column(Col), T);
			}
		}
		return EdgeHeight;
	};

	for (int32 r = 0; r < Ribbons.Num(); ++r)
	{
		if (r > 0)
		{
			FOsdsRibbon& Ribbon = Ribbons[r];
			// Where this ribbon overlaps one already built, its stations are refined to
			// JoinStepM so the two surfaces can be made one: coarse quads would bridge the
			// other road's crown and stand up to 0.1 m proud of it.
			{
				const int32 N0 = Ribbon.St.Num();
				TArray<bool> Near; Near.Init(false, N0);
				for (int32 i = 0; i < N0; ++i)
				{
					const FOsdsRibbonStation& St = Ribbon.St[i];
					for (int32 c = 0; c < 5 && !Near[i]; ++c)
					{
						FOsdsRoadHit Hit;
						Near[i] = FindCarriageway(St.C + St.R * (FOsdsRibbonStation::ColumnOffset(c) * St.HalfW), Hit, r, 1.5);
					}
				}
				TArray<FOsdsRibbonStation> Fine;
				FOsdsRibbonSide FineSides[2];
				for (int32 i = 0; i < N0; ++i)
				{
					auto Push = [&](const FOsdsRibbonStation& S, int32 From)
					{
						Fine.Add(S);
						for (int32 s = 0; s < 2; ++s)
						{
							FineSides[s].Edge.Add(Ribbon.Sides[s].Edge[From]);
							FineSides[s].SidewalkM.Add(Ribbon.Sides[s].SidewalkM[From]);
							FineSides[s].Cut.Add(0);
						}
					};
					Push(Ribbon.St[i], i);
					if (i + 1 >= N0 || !(Near[i] || Near[i + 1])) continue;
					const FOsdsRibbonStation& A = Ribbon.St[i];
					const FOsdsRibbonStation& B = Ribbon.St[i + 1];
					const int32 Steps = FMath::Clamp(FMath::CeilToInt((B.S - A.S) / JoinStepM), 1, 16);
					for (int32 p = 1; p < Steps; ++p)
					{
						const double T = static_cast<double>(p) / Steps;
						FOsdsRibbonStation M = A;
						// Cubic Hermite through both stations and their tangents: the refined
						// stations stay on the curve (chords would kink every offset line).
						const double Len = FVector2d::Distance(A.C, B.C);
						const FVector2d M0 = A.T * Len, M1 = B.T * Len;
						const double T2 = T * T, T3 = T2 * T;
						M.C = A.C * (2 * T3 - 3 * T2 + 1) + M0 * (T3 - 2 * T2 + T) + B.C * (-2 * T3 + 3 * T2) + M1 * (T3 - T2);
						const FVector2d D = A.C * (6 * T2 - 6 * T) + M0 * (3 * T2 - 4 * T + 1) + B.C * (-6 * T2 + 6 * T) + M1 * (3 * T2 - 2 * T);
						M.T = D.IsNearlyZero() ? FMath::Lerp(A.T, B.T, T).GetSafeNormal() : D.GetSafeNormal();
						M.R = FVector2d(-M.T.Y, M.T.X);
						M.S = FMath::Lerp(A.S, B.S, T);
						M.Z = FMath::Lerp(A.Z, B.Z, T);
						M.E = FMath::Lerp(A.E, B.E, T);
						M.HalfW = FMath::Lerp(A.HalfW, B.HalfW, T);
						for (int32 c = 0; c < 5; ++c) M.Column(c) = FMath::Lerp(A.Column(c), B.Column(c), T);
						Push(M, T < 0.5 ? i : i + 1);
					}
				}
				if (Fine.Num() != N0)
				{
					Ribbon.St = MoveTemp(Fine);
					for (int32 s = 0; s < 2; ++s) Ribbon.Sides[s] = MoveTemp(FineSides[s]);
				}
			}

			const int32 N = Ribbon.St.Num();
			TArray<double> Snap[5], Cap[5];
			TArray<bool> Snapped[5], Capped[5];
			TBitArray<> ParallelEdge[2] = { TBitArray<>(false, N), TBitArray<>(false, N) };
			for (int32 c = 0; c < 5; ++c) { Snap[c].Init(0.0, N); Snapped[c].Init(false, N); Cap[c].Init(0.0, N); Capped[c].Init(false, N); }
			TArray<FVector2d> JoiningColumns[5];
			BuildRibbonColumns(Ribbon, JoiningColumns);
			bool bAny = false;
			for (int32 i = 0; i < N; ++i)
			{
				const FOsdsRibbonStation& St = Ribbon.St[i];
				int32 SnapRibbon[5] = { INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE };
				int32 CapRibbon[2] = { INDEX_NONE, INDEX_NONE };
				const double DeckLimit = St.bBridge ? JoinLevelM : JoinDeckLevelM;
				auto IsParallel = [&](const FOsdsRoadHit& Candidate)
				{
					return Candidate.Ribbon >= 0 && FMath::Abs(FVector2d::DotProduct(St.T, Ribbons[Candidate.Ribbon].St[Candidate.Station].T)) >= 0.98;
				};
				for (int32 c = 0; c < 5; ++c)
				{
					const FVector2d P = JoiningColumns[c][i];
					FOsdsRoadHit Hit;
					// A projection without a face can still support the sides of a parallel
					// overlap. The centre needs an emitted face before it shifts the section.
					// A race track's racing surface is laid first and keeps its shape: what joins it (an
					// apron, a pit lane, an access road, a junction's pad) meets it, not it them. Pulled to
					// an access road's height, the banking's top edge at Las Vegas fell 3 m in 30 m.
					auto Yields = [&](const FOsdsRoadHit& Candidate)
					{
						if (!Ribbon.bTrack || Ribbon.bPit) return false;
						if (!Ribbons.IsValidIndex(Candidate.Ribbon)) return true;
						const FOsdsRibbon& Other = Ribbons[Candidate.Ribbon];
						return !Other.bTrack || Other.bPit || (Other.bYieldsToOval && !Ribbon.bYieldsToOval);
					};
					auto HeightAt = [&](const FOsdsRoadHit& Candidate)
					{
						if (Yields(Candidate) || Apart(r, St.S, Candidate)) return TOptional<double>();
						const TOptional<double> Height = JoinHeight(P, Candidate);
						if (!Height.IsSet() && c != 2 && IsParallel(Candidate)) return TOptional<double>(Candidate.Height);
						return Height;
					};
					if (FindCarriagewayAtHeight(P, Hit, r, 0.0, MIN_int32, St.Column(c), JoinLevelM, DeckLimit, HeightAt))
					{
						// A pit lane snapped onto the racing surface stays just under it (paved_joins yield_under_m): snapped level
						// with it, the two coplanar surfaces flickered again (Codex review, 2026-12-21).
						const bool bUnder = Ribbon.bYieldsToOval && Ribbons.IsValidIndex(Hit.Ribbon) && Ribbons[Hit.Ribbon].bTrack && !Ribbons[Hit.Ribbon].bYieldsToOval;
						Snap[c][i] = Hit.Height - (bUnder && !bOneGround ? OsdsTransitions::PavedJoins().YieldUnderM : 0.0); Snapped[c][i] = true;
						SnapRibbon[c] = Hit.Ribbon;
						bAny = true;
					}
					else if (FindCarriagewayAtHeight(P, Hit, r, JoinEdgeMarginM, MIN_int32, St.Column(c), JoinLevelM, DeckLimit,
						[&](const FOsdsRoadHit& Candidate) { return Yields(Candidate) || Apart(r, St.S, Candidate) ? TOptional<double>() : TOptional<double>(JoinHeight(P, Candidate, JoinEdgeMarginM).Get(Candidate.Height)); }))
					{
						// Just outside the other carriageway: never above its edge, so this
						// ribbon's quads cannot stand proud of the road it runs into.
						Cap[c][i] = Hit.Height; Capped[c][i] = true;
						bAny = true;
						if ((c == 0 || c == 4) && St.Column(c) >= Hit.Height && IsParallel(Hit)
							&& JoinHeight(P, Hit, JoinEdgeMarginM).IsSet())
						{
							CapRibbon[c / 4] = Hit.Ribbon;
						}
					}
				}
				for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
				{
					ParallelEdge[SideIndex][i] = CapRibbon[SideIndex] >= 0 && CapRibbon[SideIndex] == SnapRibbon[1 + 2 * SideIndex];
				}
			}
			if (bAny)
			{
				// Each column fades from its own snapped points. A shared offset made an angled
				// join jump 65 cm in one 0.5 m step at MacArthur Causeway (OSDS.World.RoadSteps).
				TArray<double> Own[5];
				TArray<double> Ss;
				Ss.SetNum(N);
				for (int32 i = 0; i < N; ++i) Ss[i] = Ribbon.St[i].S;
				for (int32 c = 0; c < 5; ++c) { Own[c].SetNum(N); for (int32 i = 0; i < N; ++i) Own[c][i] = Ribbon.St[i].Column(c); }
				// A race track eases into the surface it shares over longer: a road course meets its oval
				// a metre apart where the oval is banked, and over 15 m that rolled it (Kansas, Homestead).
				const double Fade = Ribbon.bTrack ? TrackJoinFadeM : JoinFadeM;
				// A race track's seam end that lies on another racing surface crossing the same seam (a road
				// course on its oval) takes that surface there too: both tiles see the two ribbons cross the
				// seam and make the same join. Kept to its own pin, the road course stood 0.7 m proud of the
				// banked oval at the Kansas seam, and the test car hit the step at 45 mph.
				auto SharedSeam = [&](bool bStart)
				{
					if (!Ribbon.bTrack || Ribbon.bPit || !(bStart ? Ribbon.bStartOnBoundary : Ribbon.bEndOnBoundary)) return false;
					const FOsdsRibbonStation& E = bStart ? Ribbon.St[0] : Ribbon.St.Last();
					for (int32 o = 0; o < r; ++o)
					{
						const FOsdsRibbon& O = Ribbons[o];
						if (!O.bTrack || O.bPit || O.St.Num() < 2) continue;
						for (int32 End = 0; End < 2; ++End)
						{
							if (!(End == 0 ? O.bStartOnBoundary : O.bEndOnBoundary)) continue;
							const FOsdsRibbonStation& OE = End == 0 ? O.St[0] : O.St.Last();
							if (FVector2d::Distance(OE.C, E.C) <= OE.HalfW + E.HalfW) return true;
						}
					}
					return false;
				};
				const bool bSharedStart = SharedSeam(true), bSharedEnd = SharedSeam(false);
				// How far each column was held down to the other road's edge (Cap), for the release below.
				TArray<double> Drop[5], Free;
				for (int32 c = 0; c < 5; ++c) Drop[c].Init(0.0, N);
				Free.Init(1.0, N);
				int32 Lo = 0;
				for (int32 i = 0; i < N; ++i)
				{
					FOsdsRibbonStation& St = Ribbon.St[i];
					// The stations within the fade (stations run in S order).
					while (Lo < N && Ss[Lo] < St.S - Fade) ++Lo;
					// The nearest snapped stations (the strongest weight) give the offsets: means over
					// every station in reach mixed two junctions' offsets and made more steps
					// (OSDS.World.RoadSteps: 362 steps over 2 cm against 236).
					double ColBest[5] = { 0, 0, 0, 0, 0 }, ColWeight[5] = { 0, 0, 0, 0, 0 };
					for (int32 j = Lo; j < N && Ss[j] <= St.S + Fade; ++j)
					{
						const double Wj = Smooth01(1.0 - FMath::Abs(St.S - Ss[j]) / Fade);
						if (Wj <= 0.0) continue;
						for (int32 c = 0; c < 5; ++c)
						{
							if (Snapped[c][j] && Wj > ColWeight[c]) { ColWeight[c] = Wj; ColBest[c] = Snap[c][j] - Own[c][j]; }
						}
					}
					// Never move a pinned seam end: the neighbour tile cannot see this junction.
					double Protect = 1.0;
					if (Ribbon.bStartOnBoundary && !bSharedStart) Protect = FMath::Min(Protect, Smooth01((St.S - Ribbon.St[0].S) / JoinProtectM));
					if (Ribbon.bEndOnBoundary && !bSharedEnd) Protect = FMath::Min(Protect, Smooth01((Ribbon.St.Last().S - St.S) / JoinProtectM));
					Free[i] = Protect;
					// A column out of reach uses the other columns' tapered offsets. Using the
					// nearest station's mean abruptly changed which columns contributed at Hazard.
					double WeightedShift = 0.0, TotalWeight = 0.0, MaxWeight = 0.0;
					for (int32 c = 0; c < 5; ++c)
					{
						WeightedShift += ColBest[c] * ColWeight[c];
						TotalWeight += ColWeight[c];
						MaxWeight = FMath::Max(MaxWeight, ColWeight[c]);
					}
					const double Shift = TotalWeight > 0.0 ? WeightedShift / TotalWeight * MaxWeight * Protect : 0.0;
					for (int32 c = 0; c < 5; ++c)
					{
						// With the Seam Web the two run into each other. A column that came within its own fade dropped from
						// the others' whole shift to almost none in one 0.5 m station: 11 cm on the outer wheel line of a
						// ramp's merge, 15 m before that column met the motorway, felt as the merge's 2.3 cm in 10 cm.
						if (bWeb) St.Column(c) += ColBest[c] * ColWeight[c] * Protect + (MaxWeight > 0.0 ? Shift * (1.0 - ColWeight[c] / MaxWeight) : 0.0);
						else St.Column(c) += ColWeight[c] > 0.0 ? ColBest[c] * ColWeight[c] * Protect : Shift;
					}
					St.Z += St.HC - Own[2][i]; // Z is the centre column's height
					if (Protect >= 0.999)
					{
						// Inside the other carriageway this one is that surface.
						for (int32 c = 0; c < 5; ++c)
						{
							if (Snapped[c][i]) St.Column(c) = Snap[c][i];
							else if (Capped[c][i])
							{
								// Keep the two adjacent columns anchored to the same parallel road.
								// The station fade can otherwise dip below the shared upper edge.
								const bool bParallelEdge = (c == 0 || c == 4) && ParallelEdge[c / 4][i];
								if (!bParallelEdge) Drop[c][i] = FMath::Max(St.Column(c) - Cap[c][i], 0.0);
								St.Column(c) = bParallelEdge ? Cap[c][i] : FMath::Min(St.Column(c), Cap[c][i]);
							}
						}
						St.Z = St.HC;
					}
				}
				// The hold ends JoinEdgeMarginM past the other road's edge. Let go at once, a road leaving a
				// junction uphill rose its 1 m of grade in one 0.5 m station (11 cm, 33 % on a 10 % hill in
				// rural Maine): what was held down is given back over JoinReleaseM instead.
				for (int32 i = 0; i < N && !Ribbon.bTrack; ++i)
				{
					FOsdsRibbonStation& St = Ribbon.St[i];
					for (int32 c = 0; c < 5; ++c)
					{
						if (Snapped[c][i] || Capped[c][i]) continue;
						double Held = 0.0;
						for (int32 j = i - 1; j >= 0 && Ss[i] - Ss[j] < JoinReleaseM; --j) Held = FMath::Max(Held, Drop[c][j] * Smooth01(1.0 - (Ss[i] - Ss[j]) / JoinReleaseM));
						for (int32 j = i + 1; j < N && Ss[j] - Ss[i] < JoinReleaseM; ++j) Held = FMath::Max(Held, Drop[c][j] * Smooth01(1.0 - (Ss[j] - Ss[i]) / JoinReleaseM));
						St.Column(c) -= Held * Free[i];
						if (c == 2) St.Z -= Held * Free[i];
					}
				}
			}
		}
		TakeOvalAgain(Ribbons[r]);
		AddToBins(r);
	}

	OpenEndReachM = 0.0;

	// Sides that run into another carriageway are cut (junction corners, driveways).
	for (int32 r = 0; r < Ribbons.Num(); ++r)
	{
		FOsdsRibbon& Ribbon = Ribbons[r];
		// Twice for a side whose kerb was run on to its corner below: a kerb's cut is wider than a flush edge's.
		for (int32 Pass = 0; Pass < 4; ++Pass)
		{
			const int32 s = Pass / 2;
			if (Pass % 2 == 1 && !KerbToCorners(Ribbon.St, Ribbon.Sides[s], Ribbon.bService || Ribbon.bTrack || Ribbon.bUnpaved)) continue;
			const double Sign = s == 0 ? -1.0 : 1.0;
			for (int32 i = 0; i < Ribbon.St.Num(); ++i)
			{
				const FOsdsRibbonStation& St = Ribbon.St[i];
				double Outer = 0.0, H = 0.0;
				OuterEdge(r, i, s, Outer, H);
				const bool bKerb = Ribbon.Sides[s].Edge[i] == EOsdsRoadEdge::Kerb;
				const double Margin = bKerb ? OsdsRoadSection::GutterM : 0.1;
				bool bCut = false;
				for (const double L : { St.HalfW + 0.2, 0.5 * (St.HalfW + Outer), Outer })
				{
					FOsdsRoadHit Hit;
					if (FindCarriagewayAtHeight(St.C + St.R * (Sign * L), Hit, r, Margin, MIN_int32, H, JoinLevelM, TNumericLimits<double>::Max(),
						[&](const FOsdsRoadHit& Candidate) { return Apart(r, St.S, Candidate) ? TOptional<double>() : TOptional<double>(Candidate.Height); })) { bCut = true; break; }
				}
				Ribbon.Sides[s].Cut[i] = bCut ? 1 : 0;
			}
		}
	}

	if (CVarDividedParking.GetValueOnAnyThread() != 0) MarkDivided();

	// One line per bridge span whose parapets or slab were left out over a road at its level.
	for (int32 r = 0; r < Ribbons.Num() && BridgeRuleOn(); ++r)
	{
		const FOsdsRibbon& Rb = Ribbons[r];
		const int32 N = Rb.St.Num();
		for (int32 k = 0; k < N; ++k)
		{
			if (!Rb.St[k].bBridge) continue;
			int32 e = k;
			while (e + 1 < N && Rb.St[e + 1].bBridge) ++e;
			double Clipped = 0.0;
			FVector2d At = Rb.St[(k + e) / 2].C;
			for (int32 j = FMath::Max(k - 1, 0); j < FMath::Min(e + 1, N - 1); ++j)
			{
				const bool bOut = !ParapetAt(r, j, -1) || !ParapetAt(r, j, 1) || !DeckUndersideAt(r, j);
				if (!bOut) continue;
				if (Clipped == 0.0) At = Rb.St[j].C;
				Clipped += Rb.St[j + 1].S - Rb.St[j].S;
			}
			if (Clipped > 0.0)
			{
				double Lon = 0.0, Lat = 0.0;
				OsdsGeo::TileToLonLat(FVector2d(Tile.Id.X, Tile.Id.Y) + At / FMath::Max(Side, 1.0), Lon, Lat);
				const FString Span = FString::Printf(TEXT("Bridge span %d_%d/r%d at %.6f, %.6f: faces removed over %.0f m (parapet or deck inside another carriageway at its level), %s %s"),
					Tile.Id.X, Tile.Id.Y, r, Lat, Lon, Clipped, *Rb.Class, Rb.Name.IsEmpty() ? TEXT("(unnamed)") : *Rb.Name);
				BridgeChanges.Add(Span);
				UE_LOG(LogTemp, Display, TEXT("%s"), *Span);
			}
			k = e;
		}
	}
}

void FOsdsRoadNetwork::MarkDivided()
{
	constexpr double AlongM = 2.0;     // looked at this often along the road
	constexpr double AcrossM = 2.5;    // ... and across it: no carriageway is narrower (FPiece::WidthM, 2.5 m)
	constexpr double Opposed = -0.94;  // the two halves run against each other within 20 degrees (estimate)
	constexpr double BridgeM = 30.0;   // a crossing street or a turn bay between two marked stretches is still that road (estimate)
	for (int32 r = 0; r < Ribbons.Num(); ++r)
	{
		FOsdsRibbon& Rb = Ribbons[r];
		const int32 N = Rb.St.Num();
		if (Rb.bService || Rb.bTrack || N < 2) continue;
		for (int32 s = 0; s < 2; ++s)
		{
			TArray<uint8> Marks;
			Marks.Init(0, N);
			bool bAny = false;
			double LookedS = -1e9;
			for (int32 i = 0; i < N; ++i)
			{
				const FOsdsRibbonStation& St = Rb.St[i];
				if (St.Travel == 0) { LookedS = -1e9; continue; }
				if (St.S - LookedS < AlongM) { Marks[i] = Marks[i - 1]; continue; }
				LookedS = St.S;
				const double Sign = s == 0 ? -1.0 : 1.0;
				const double Edge = St.Height(Sign * St.HalfW);
				// Past what lies between (a turn lane, a garage's ramp): every carriageway on the way is asked.
				for (double Off = 0.0; Off <= OsdsLanes::DividedGapM && !Marks[i]; Off += AcrossM)
				{
					FOsdsRoadHit Hit;
					if (!FindCarriageway(St.C + St.R * (Sign * (St.HalfW + Off)), Hit, r, 0.0, MIN_int32, Edge, JoinLevelM) || !Ribbons.IsValidIndex(Hit.Ribbon)) continue;
					const FOsdsRibbon& Other = Ribbons[Hit.Ribbon];
					const FOsdsRibbonStation& Facing = Other.St[Hit.Station];
					if (Other.bService || Other.bTrack || Facing.Travel == 0) continue;
					if (FVector2d::DotProduct(St.T, Facing.T) * St.Travel * Facing.Travel < Opposed) Marks[i] = 1;
				}
				bAny |= Marks[i] != 0;
			}
			if (!bAny) continue;
			int32 Last = INDEX_NONE;
			for (int32 i = 0; i < N; ++i)
			{
				if (!Marks[i]) continue;
				if (Last != INDEX_NONE && Rb.St[i].S - Rb.St[Last].S <= BridgeM) for (int32 k = Last + 1; k < i; ++k) Marks[k] = 1;
				Last = i;
			}
			Rb.Sides[s].Divided = MoveTemp(Marks);
		}
	}
}

void FOsdsRoadNetwork::AddToBins(int32 RibbonIndex)
{
	const FOsdsRibbon& Ribbon = Ribbons[RibbonIndex];
	for (int32 i = 0; i + 1 < Ribbon.St.Num(); ++i)
	{
		const FOsdsRibbonStation& A = Ribbon.St[i];
		const FOsdsRibbonStation& B = Ribbon.St[i + 1];
		const double Pad = FMath::Max(A.HalfW, B.HalfW) + 8.0;
		const FVector2d Lo(FMath::Min(A.C.X, B.C.X) - Pad, FMath::Min(A.C.Y, B.C.Y) - Pad);
		const FVector2d Hi(FMath::Max(A.C.X, B.C.X) + Pad, FMath::Max(A.C.Y, B.C.Y) + Pad);
		for (int32 x = FMath::FloorToInt(Lo.X / BinM); x <= FMath::FloorToInt(Hi.X / BinM); ++x)
		for (int32 y = FMath::FloorToInt(Lo.Y / BinM); y <= FMath::FloorToInt(Hi.Y / BinM); ++y)
		{
			Bins.FindOrAdd(FIntPoint(x, y)).Add(TPair<int32, int32>(RibbonIndex, i));
		}
	}
}

void FOsdsRoadNetwork::BuildRibbonColumns(const FOsdsRibbon& Ribbon, TArray<FVector2d> (&Columns)[5])
{
	TArray<FVector2d> Tangents;
	Tangents.Reserve(Ribbon.St.Num());
	for (const FOsdsRibbonStation& St : Ribbon.St) Tangents.Add(St.T);
	for (int32 Col = 0; Col < 5; ++Col)
	{
		Columns[Col].Reset(Ribbon.St.Num());
		for (const FOsdsRibbonStation& St : Ribbon.St)
		{
			Columns[Col].Add(St.C + St.R * (FOsdsRibbonStation::ColumnOffset(Col) * St.HalfW));
		}
		if (Col != 2) OsdsTileBuilder::UnfoldLine(Columns[Col], Tangents);
	}
}

FOsdsRoadHit FOsdsRoadNetwork::Project(int32 RibbonIndex, int32 I, const FVector2d& P) const
{
	const FOsdsRibbon& Ribbon = Ribbons[RibbonIndex];
	const FOsdsRibbonStation& A = Ribbon.St[I];
	const FOsdsRibbonStation& B = Ribbon.St[I + 1];
	FOsdsRoadHit Hit;
	Hit.Ribbon = RibbonIndex;
	Hit.Station = I;
	const FVector2d D = B.C - A.C;
	const double L2 = D.SizeSquared();
	const double Raw = L2 > 1e-12 ? FVector2d::DotProduct(P - A.C, D) / L2 : 0.0;
	Hit.T = FMath::Clamp(Raw, 0.0, 1.0);
	const FVector2d Q = A.C + D * Hit.T;
	FVector2d R = FMath::Lerp(A.R, B.R, Hit.T).GetSafeNormal();
	if (R.IsNearlyZero()) R = A.R;
	const FVector2d T(R.Y, -R.X);
	Hit.Lateral = FVector2d::DotProduct(P - Q, R);
	Hit.Along = FVector2d::DotProduct(P - Q, T);
	Hit.HalfW = FMath::Lerp(A.HalfW, B.HalfW, Hit.T);
	const double U = FMath::Clamp(Hit.Lateral / FMath::Max(Hit.HalfW, 0.01), -1.0, 1.0);
	const double HA = A.Height(U * A.HalfW);
	const double HB = B.Height(U * B.HalfW);
	Hit.Height = FMath::Lerp(HA, HB, Hit.T);
	return Hit;
}

void FOsdsRoadNetwork::GatherSegments(const FVector2d& P, double Reach, TArray<TPair<int32, int32>>& Out) const
{
	Out.Reset();
	TSet<TPair<int32, int32>, DefaultKeyFuncs<TPair<int32, int32>>, TInlineSetAllocator<256>> Seen;
	const int32 X0 = FMath::FloorToInt((P.X - Reach) / BinM), X1 = FMath::FloorToInt((P.X + Reach) / BinM);
	const int32 Y0 = FMath::FloorToInt((P.Y - Reach) / BinM), Y1 = FMath::FloorToInt((P.Y + Reach) / BinM);
	for (int32 x = X0; x <= X1; ++x)
	for (int32 y = Y0; y <= Y1; ++y)
	{
		if (const TArray<TPair<int32, int32>>* Cell = Bins.Find(FIntPoint(x, y)))
		{
			for (const TPair<int32, int32>& Seg : *Cell) { bool bSeen = false; Seen.Add(Seg, &bSeen); if (!bSeen) Out.Add(Seg); } // the order AddUnique gave, without its n squared
		}
	}
}

double FOsdsRoadPad::RadiusAt(const FVector2d& P) const
{
	const int32 N = Radii.Num();
	if (N == 0) return 0.0;
	double A = FMath::Atan2(P.Y - Centre.Y, P.X - Centre.X);
	if (A < 0.0) A += 2.0 * UE_DOUBLE_PI;
	const double F = A / (2.0 * UE_DOUBLE_PI) * N;
	const int32 K = FMath::FloorToInt(F) % N;
	return FMath::Lerp(Radii[K], Radii[(K + 1) % N], F - FMath::FloorToDouble(F));
}

FVector2d FOsdsRoadPad::OutlinePoint(int32 K) const
{
	const double A = 2.0 * UE_DOUBLE_PI * K / Radii.Num();
	return Centre + FVector2d(FMath::Cos(A), FMath::Sin(A)) * Radii[K % Radii.Num()];
}

bool FOsdsRoadNetwork::StandRuleOn()
{
	static const bool bOn = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_NO_STAND_RULE")) != TEXT("1");
	return bOn;
}

bool FOsdsRoadNetwork::CanStandAt(const FVector2d& P, double MarginM, bool bOffTileEdge) const
{
	if (!StandRuleOn()) return true;
	constexpr double EdgeM = 1.2;
	if (bOffTileEdge && TileSizeM > 0.0 && (P.X < EdgeM || P.Y < EdgeM || P.X > TileSizeM - EdgeM || P.Y > TileSizeM - EdgeM)) return false;
	FOsdsRoadHit Hit;
	return !FindCarriageway(P, Hit, INDEX_NONE, MarginM) && !OnRacingNextDoor(P, MarginM);
}

double FOsdsRacingStrip::EdgeM(const FVector2d& P) const
{
	return FVector2d::Distance(P, FMath::ClosestPointOnSegment2D(P, A, B)) - HalfW;
}

bool FOsdsRoadNetwork::OnRacingNextDoor(const FVector2d& P, double MarginM) const
{
	// The mapped line's chords lie up to about 0.5 m off the ribbon that rounds them (estimate): a mapped wall close beside the track stays.
	constexpr double ChordM = 0.5;
	return RacingNextDoor.ContainsByPredicate([&](const FOsdsRacingStrip& S) { return S.EdgeM(P) <= MarginM - ChordM; });
}

bool FOsdsRoadNetwork::OnRacingSurface(const FVector2d& P, double MarginM, double NearZ, double MaxDz) const
{
	TArray<TPair<int32, int32>> Segments;
	GatherSegments(P, FMath::Max(MarginM, 0.0), Segments);
	for (const TPair<int32, int32>& Seg : Segments)
	{
		const FOsdsRibbon& Ribbon = Ribbons[Seg.Key];
		if (!Ribbon.bTrack) continue;
		const FOsdsRoadHit Hit = Project(Seg.Key, Seg.Value, P);
		// Square at the ribbon's own ends, as FindCarriageway.
		const bool bEnd = (Seg.Value == 0 && Hit.T <= 0.0) || (Seg.Value + 2 == Ribbon.St.Num() && Hit.T >= 1.0);
		if (FMath::Abs(Hit.Along) > (bEnd ? 0.01 : 1.2) || FMath::Abs(Hit.Lateral) > Hit.HalfW + MarginM) continue;
		if (FMath::Abs(Hit.Height - NearZ) <= MaxDz) return true;
	}
	return MaxDz == TNumericLimits<double>::Max() && OnRacingNextDoor(P, MarginM); // a mapped line has no height
}

bool FOsdsRoadNetwork::BridgeRuleOn()
{
	static const bool bOn = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_NO_BRIDGE_RULE")) != TEXT("1");
	return bOn;
}

bool FOsdsRoadNetwork::DeckFaceClear(int32 RibbonIndex, int32 I, double Frac, double OutM) const
{
	if (!BridgeRuleOn() || !Ribbons.IsValidIndex(RibbonIndex) || !Ribbons[RibbonIndex].St.IsValidIndex(I + 1)) return true;
	const FOsdsRibbon& Rb = Ribbons[RibbonIndex];
	const FOsdsRibbonStation& A = Rb.St[I];
	const FOsdsRibbonStation& B = Rb.St[I + 1];
	for (const double T : { 0.0, 0.5, 1.0 })
	{
		const FVector2d C = FMath::Lerp(A.C, B.C, T);
		const FVector2d R = FMath::Lerp(A.R, B.R, T).GetSafeNormal();
		const double HalfW = FMath::Lerp(A.HalfW, B.HalfW, T);
		const double L = Frac * HalfW;
		const FVector2d P = C + R * (L + FMath::Sign(Frac) * OutM);
		const double Deck = FMath::Lerp(A.Height(L), B.Height(L), T);
		TArray<TPair<int32, int32>> Segs;
		GatherSegments(P, 1.0, Segs);
		for (const TPair<int32, int32>& Sg : Segs)
		{
			if (Sg.Key == RibbonIndex) continue;
			const FOsdsRoadHit Hit = Project(Sg.Key, Sg.Value, P);
			if (FMath::Abs(Hit.Along) > 0.01 || FMath::Abs(Hit.Lateral) > Hit.HalfW) continue;
			if (Deck > Hit.Height - 0.7 && Deck < Hit.Height + DeckFaceWindowM) return false;
		}
	}
	return true;
}

bool FOsdsRoadNetwork::ParapetAt(int32 RibbonIndex, int32 I, int32 Edge) const
{
	return DeckFaceClear(RibbonIndex, I, Edge, 0.2);
}

bool FOsdsRoadNetwork::DeckUndersideAt(int32 RibbonIndex, int32 I) const
{
	return DeckFaceClear(RibbonIndex, I, -1.0, 0.0) && DeckFaceClear(RibbonIndex, I, 0.0, 0.0) && DeckFaceClear(RibbonIndex, I, 1.0, 0.0);
}

bool FOsdsRoadNetwork::FindCarriageway(const FVector2d& P, FOsdsRoadHit& OutHit, int32 ExcludeRibbon, double Margin, int32 MinRank,
	double NearZ, double MaxDz, double MaxDzToDeck) const
{
	return FindCarriagewayAtHeight(P, OutHit, ExcludeRibbon, Margin, MinRank, NearZ, MaxDz, MaxDzToDeck,
		[](const FOsdsRoadHit& Hit) { return TOptional<double>(Hit.Height); });
}

bool FOsdsRoadNetwork::FindCarriagewayAtHeight(const FVector2d& P, FOsdsRoadHit& OutHit, int32 ExcludeRibbon, double Margin, int32 MinRank,
	double NearZ, double MaxDz, double MaxDzToDeck, TFunctionRef<TOptional<double>(const FOsdsRoadHit&)> HeightAt) const
{
	bool bFound = false;
	const bool bLevel = FMath::IsFinite(NearZ) && FMath::IsFinite(MaxDz);
	for (int32 i = 0; i < Pads.Num(); ++i)
	{
		const FOsdsRoadPad& Pad = Pads[i];
		if (Pad.Rank < MinRank || !Pad.Contains(P, Margin)) continue;
		if (bLevel && FMath::Abs(Pad.Height - NearZ) > MaxDz) continue;
		if (!bFound || Pad.Height > OutHit.Height)
		{
			OutHit = FOsdsRoadHit();
			OutHit.Ribbon = -2 - i; // a pad, not a ribbon
			OutHit.Height = Pad.Height;
			OutHit.HalfW = Pad.RadiusAt(P);
			OutHit.Lateral = FVector2d::Distance(P, Pad.Centre);
			bFound = true;
		}
	}
	const TArray<TPair<int32, int32>>* Cell = Bins.Find(FIntPoint(FMath::FloorToInt(P.X / BinM), FMath::FloorToInt(P.Y / BinM)));
	if (!Cell) return bFound;
	for (const TPair<int32, int32>& Seg : *Cell)
	{
		if (Seg.Key == ExcludeRibbon) continue;
		const FOsdsRibbon& Ribbon = Ribbons[Seg.Key];
		if (Ribbon.Rank < MinRank) continue;
		FOsdsRoadHit Hit = Project(Seg.Key, Seg.Value, P);
		const bool bFirst = Seg.Value == 0;
		const bool bLast = Seg.Value + 2 == Ribbon.St.Num();
		// Clamped projections beyond an interior station are covered by the neighbouring segment;
		// at the chain's own ends the ribbon stops square.
		const bool bOpenEnd = Ribbon.bTrack && OpenEndReachM > 0.0 && ((bFirst && Hit.T <= 0.0 && Ribbon.bStartOnBoundary) || (bLast && Hit.T >= 1.0 && Ribbon.bEndOnBoundary));
		const double AlongTolerance = bOpenEnd ? OpenEndReachM : ((bFirst && Hit.T <= 0.0) || (bLast && Hit.T >= 1.0)) ? 0.01 : 1.2;
		if (FMath::Abs(Hit.Along) > AlongTolerance) continue;
		if (FMath::Abs(Hit.Lateral) > Hit.HalfW + Margin) continue;
		const TOptional<double> Height = HeightAt(Hit);
		if (!Height.IsSet()) continue;
		Hit.Height = Height.GetValue();
		if (bLevel && FMath::Abs(Hit.Height - NearZ) > (Ribbon.St.IsValidIndex(Hit.Station) && Ribbon.St[Hit.Station].bBridge ? FMath::Min(MaxDz, MaxDzToDeck) : MaxDz)) continue;
		if (!bFound || Hit.Height > OutHit.Height)
		{
			OutHit = Hit;
			bFound = true;
		}
	}
	return bFound;
}

bool FOsdsRoadNetwork::FindNearest(const FVector2d& P, double Reach, FOsdsRoadHit& OutHit, int32 ExcludeRibbon) const
{
	TArray<TPair<int32, int32>> Segments;
	GatherSegments(P, Reach, Segments);
	bool bFound = false;
	double Best = Reach;
	for (const TPair<int32, int32>& Seg : Segments)
	{
		if (Seg.Key == ExcludeRibbon) continue;
		const FOsdsRoadHit Hit = Project(Seg.Key, Seg.Value, P);
		const double D = FMath::Sqrt(FMath::Square(Hit.Lateral) + FMath::Square(Hit.Along));
		if (D < Best) { Best = D; OutHit = Hit; bFound = true; }
	}
	return bFound;
}

void FOsdsRoadNetwork::OuterEdge(int32 RibbonIndex, int32 I, int32 Side, double& OutLateral, double& OutHeight) const
{
	using namespace OsdsRoadSection;
	const FOsdsRibbon& Ribbon = Ribbons[RibbonIndex];
	const FOsdsRibbonStation& St = Ribbon.St[I];
	const double EdgeH = Side == 0 ? St.HL : St.HR;
	switch (Ribbon.Sides[Side].Edge[I])
	{
	case EOsdsRoadEdge::Kerb:
	{
		const double Sw = Ribbon.Sides[Side].SidewalkM[I];
		OutLateral = St.HalfW + GutterM + CurbBatterM + CurbTopM + Sw;
		OutHeight = EdgeH - GutterDropM + CurbFaceM + 0.005 + SidewalkSlope * Sw;
		break;
	}
	case EOsdsRoadEdge::Rural:
		OutLateral = St.HalfW + RuralShoulderM;
		OutHeight = EdgeH - RuralShoulderDropM;
		break;
	default:
		OutLateral = St.HalfW + TownEdgeM;
		OutHeight = EdgeH - TownEdgeDropM;
		break;
	}
}

bool FOsdsRoadNetwork::OvalApronAt(const FVector2d& P, double& OutZ, double& OutWeight) const
{
	OutZ = 0.0; OutWeight = 0.0;
	return OvalFrame && OvalSurface && OsdsTracks::ApronAt(*OvalFrame, *OvalSurface, P, OutZ, OutWeight);
}

bool FOsdsRoadNetwork::OvalShelfAt(const FVector2d& P, double& OutZ, double& OutWeight) const
{
	OutZ = 0.0; OutWeight = 0.0;
	return OvalFrame && OvalSurface && OsdsTracks::OvalShelfOn() && OsdsTracks::ShelfAt(*OvalFrame, *OvalSurface, P, OutZ, OutWeight);
}

bool FOsdsRoadNetwork::OvalTopEdgeAt(const FVector2d& P, double& OutZ, double& OutPastM, double& OutHalfM) const
{
	OutZ = 0.0; OutPastM = 0.0; OutHalfM = 0.0;
	if (!OvalFrame || !OvalSurface || !OsdsTracks::TopEdgeAt(*OvalFrame, *OvalSurface, P, OutZ, OutPastM)) return false;
	OutHalfM = 0.5 * FMath::Max(OvalFrame->Track->WidthM, 1.0);
	return true;
}

int32 FOsdsRoadNetwork::OvalGround(const FVector2d& P) const
{
	double Z = 0.0, W = 0.0;
	if (!bOvalRules || !OvalApronAt(P, Z, W)) return -1;
	return OsdsTracks::InFromBottomEdge(*OvalFrame, P) < 0.0 ? 0 : 1;
}

bool FOsdsRoadNetwork::OvalTakeAt(const FOsdsRibbon& Ribbon, const FVector2d& P, double& OutZ, double& OutWeight) const
{
	OutZ = 0.0; OutWeight = 0.0;
	if (!OvalFrame || !OvalSurface) return false;
	if (Ribbon.bTrack)
	{
		// A racing ribbon takes the one surface, easing back to its own height past the oval's edge. One that
		// yields (a pit lane or connector, a road course) lies yield_under_m under it on the racing surface:
		// the same plane twice flickered, and its quads showed through the lap's edge as a jagged grey slab.
		if (!OsdsTracks::SurfaceAt(*OvalFrame, *OvalSurface, P, OutZ, OutWeight)) return false;
		// With the Seam Web it is cut at the lap's edge instead and meets it level.
		if (Ribbon.bYieldsToOval && !bOneGround && OsdsTracks::InFromBottomEdge(*OvalFrame, P) < 0.0) OutZ -= OsdsTransitions::PavedJoins().YieldUnderM;
		OutWeight = FMath::Min(OutWeight, 1.0);
		return true;
	}
	// A street, service or access way beside the oval lies on the apron's ground, as the pit lane does.
	return OsdsTracks::ApronAt(*OvalFrame, *OvalSurface, P, OutZ, OutWeight) && OutWeight > 0.0;
}

void FOsdsRoadNetwork::TakeOvalAgain(FOsdsRibbon& Ribbon) const
{
	if (!bOneGround || !Ribbon.bOnOval) return;
	// The joins fit a ribbon to another's triangles and to its edge, and ease that along the ribbon: a pit road on the
	// oval's surface left it by the chords' few centimetres and more. Where the oval owns the height it has the last word.
	for (FOsdsRibbonStation& St : Ribbon.St)
	{
		if (St.bBridge) continue;
		bool bChanged = false;
		for (int32 c = 0; c < 5; ++c)
		{
			double Z = 0.0, W = 0.0;
			if (!OvalTakeAt(Ribbon, St.C + St.R * (FOsdsRibbonStation::ColumnOffset(c) * St.HalfW), Z, W) || W <= 0.9) continue;
			St.Column(c) = FMath::Lerp(St.Column(c), Z, Smooth01((W - 0.9) / 0.1));
			bChanged = true;
		}
		if (!bChanged) continue;
		St.Z = St.HC;
		if (St.HalfW > 0.01) St.E = (St.HL - St.HR) / (2.0 * St.HalfW);
	}
}

double FOsdsRoadNetwork::LowestSurface(int32 RibbonIndex, int32 I) const
{
	const FOsdsRibbonStation& St = Ribbons[RibbonIndex].St[I];
	double Lowest = FMath::Min3(St.HL, St.HC, St.HR);
	for (int32 s = 0; s < 2; ++s)
	{
		const double EdgeH = s == 0 ? St.HL : St.HR;
		switch (Ribbons[RibbonIndex].Sides[s].Edge[I])
		{
		case EOsdsRoadEdge::Kerb: Lowest = FMath::Min(Lowest, EdgeH - OsdsRoadSection::GutterDropM); break;
		case EOsdsRoadEdge::Rural: Lowest = FMath::Min(Lowest, EdgeH - OsdsRoadSection::RuralShoulderDropM); break;
		default: Lowest = FMath::Min(Lowest, EdgeH - OsdsRoadSection::TownEdgeDropM); break;
		}
	}
	return Lowest;
}

void FOsdsRoadNetwork::CollectSeamEnds(TArray<FOsdsSeamEnd>& Out) const
{
	Out.Reset();
	for (const FOsdsRibbon& Ribbon : Ribbons)
	{
		for (int32 End = 0; End < 2; ++End)
		{
			if (!(End == 0 ? Ribbon.bStartOnBoundary : Ribbon.bEndOnBoundary)) continue;
			const FOsdsRibbonStation& St = End == 0 ? Ribbon.St[0] : Ribbon.St.Last();
			FOsdsSeamEnd Seam;
			Seam.P = St.C;
			Seam.T = St.T;
			Seam.HalfW = St.HalfW;
			Seam.HL = St.HL;
			Seam.HC = St.HC;
			Seam.HR = St.HR;
			Seam.bBridge = St.bBridge;
			Seam.bTrack = Ribbon.bTrack;
			// The grade over the last 6 m toward the Seam (estimate); the next tile meets it, so no grade break there.
			const int32 N = Ribbon.St.Num();
			for (int32 k = 1; k < N; ++k)
			{
				const FOsdsRibbonStation& In = End == 0 ? Ribbon.St[k] : Ribbon.St[N - 1 - k];
				const double D = FMath::Abs(St.S - In.S);
				if (D < 6.0 && k + 1 < N) continue;
				// OSDS_SEAM_GRADE=0: heights only, as before (for A/B drives).
				static const bool bGrade = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_SEAM_GRADE")) != TEXT("0");
				if (D > 0.5 && bGrade) { Seam.Grade = (St.Z - In.Z) / D; Seam.bHasGrade = true; }
				break;
			}
			Out.Add(Seam);
		}
	}
}

FOsdsSeamCheck FOsdsRoadNetwork::CheckSeams(const TArray<FOsdsSeamEnd>& Own, const TArray<FOsdsSeamEnd>& Neighbour)
{
	FOsdsSeamCheck Out;
	TBitArray<> Used(false, Own.Num());
	for (const FOsdsSeamEnd& N : Neighbour)
	{
		// The contract's own rule for the same road: within 1.5 m and roughly one direction.
		int32 Best = INDEX_NONE;
		double BestM = 1.5;
		for (int32 k = 0; k < Own.Num(); ++k)
		{
			const double D = FVector2d::Distance(Own[k].P, N.P);
			if (!Used[k] && D < BestM && FMath::Abs(FVector2d::DotProduct(Own[k].T, N.T)) > 0.7) { Best = k; BestM = D; }
		}
		if (Best == INDEX_NONE) { Out.AloneNeighbour.Add(N); continue; }
		Used[Best] = true;
		++Out.Met;
		const FOsdsSeamEnd& O = Own[Best];
		const bool bSame = FVector2d::DotProduct(O.T, N.T) >= 0.0;
		const double Step = FMath::Max3(FMath::Abs(O.HC - N.HC), FMath::Abs(O.HL - (bSame ? N.HL : N.HR)), FMath::Abs(O.HR - (bSame ? N.HR : N.HL)));
		Out.WorstWidthM = FMath::Max(Out.WorstWidthM, 2.0 * FMath::Abs(O.HalfW - N.HalfW));
		if (Step > Out.WorstStepM) { Out.WorstStepM = Step; Out.WorstP = O.P; }
	}
	for (int32 k = 0; k < Own.Num(); ++k) if (!Used[k]) Out.AloneOwn.Add(Own[k]);
	return Out;
}

int32 FOsdsRoadNetwork::NumStations() const
{
	int32 N = 0;
	for (const FOsdsRibbon& R : Ribbons) N += R.St.Num();
	return N;
}

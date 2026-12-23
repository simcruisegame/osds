// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsPaveRegion.h"

#include "ConstrainedDelaunay2.h"
#include "Curve/GeneralPolygon2.h"
#include "Curve/PolygonIntersectionUtils.h"
#include "Curve/PolygonOffsetUtils.h"
#include "Polygon2.h"

namespace OsdsPaveRegion
{
namespace
{
	using namespace UE::Geometry;
	using FPoint = FVector2d;

	double Cross(FPoint A, FPoint B) { return A.X * B.Y - A.Y * B.X; }

	// Snapping and on-edge tests (cm). Far below what a tyre or an eye resolves, far above Clipper2's rounding.
	constexpr double SnapCm = 0.5;
	constexpr double OnEdgeCm = 0.3;
	// The lattice of extra vertices inside a region, so the height solve has room to bend (estimate).
	constexpr double LatticeCm = 100.0;
	// A yielding road's fixed row may lie this far off the main road's surface where that covers it (estimate).
	constexpr double MaxRowOffCm = 50.0;
	// The work of one input of the union or the triangulation, and of one lattice point (FIn::LimitWork's units; estimates.
	// The bundled Miami Tiles, 2026-12-23: the largest region takes 66 million, at 20 to 75 ns a unit on a busy PC).
	constexpr int64 LibraryWork = 1000, LatticeWork = 20;

	/** A uniform bin grid over points or boxes. */
	struct FBins
	{
		double Size;
		TMap<FIntPoint, TArray<int32>> Cells;
		explicit FBins(double InSize) : Size(InSize) {}
		FIntPoint Key(FPoint P) const { return FIntPoint(FMath::FloorToInt(P.X / Size), FMath::FloorToInt(P.Y / Size)); }
		void Add(int32 Id, const FBox2d& Box)
		{
			const FIntPoint A = Key(Box.Min), B = Key(Box.Max);
			for (int32 Y = A.Y; Y <= B.Y; ++Y)
			for (int32 X = A.X; X <= B.X; ++X) Cells.FindOrAdd(FIntPoint(X, Y)).Add(Id);
		}
		template<class F> void Visit(const FBox2d& Box, F Fn) const
		{
			const FIntPoint A = Key(Box.Min), B = Key(Box.Max);
			for (int32 Y = A.Y; Y <= B.Y; ++Y)
			for (int32 X = A.X; X <= B.X; ++X)
			{
				if (const TArray<int32>* List = Cells.Find(FIntPoint(X, Y)))
				{
					for (int32 Id : *List) Fn(Id);
				}
			}
		}
	};

	double SegmentDistance(FPoint P, FPoint A, FPoint B, double* OutT = nullptr)
	{
		const FPoint D = B - A;
		const double T = FMath::Clamp(FPoint::DotProduct(P - A, D) / FMath::Max(D.SizeSquared(), 1.e-12), 0.0, 1.0);
		if (OutT) *OutT = T;
		return FPoint::Distance(P, A + D * T);
	}

	/** Barycentric weights of P in the triangle's plan (any winding). */
	FVector Weights(const FTri& T, FPoint P)
	{
		const FPoint A(T.P[0]), B(T.P[1]), C(T.P[2]);
		const double D = Cross(B - A, C - A);
		if (FMath::Abs(D) < 1.e-9) return FVector(1.0, 0.0, 0.0);
		const double U = Cross(P - A, C - A) / D, V = Cross(B - A, P - A) / D;
		return FVector(1.0 - U - V, U, V);
	}

	double TriDistance(const FTri& T, FPoint P)
	{
		const FVector W = Weights(T, P);
		if (W.GetMin() >= 0.0) return 0.0;
		double Best = TNumericLimits<double>::Max();
		for (int32 K = 0; K < 3; ++K) Best = FMath::Min(Best, SegmentDistance(P, FPoint(T.P[K]), FPoint(T.P[(K + 1) % 3])));
		return Best;
	}

	double Height(const FTri& T, FPoint P)
	{
		const FVector W = Weights(T, P);
		return T.P[0].Z * W.X + T.P[1].Z * W.Y + T.P[2].Z * W.Z;
	}

	double PlanArea(const FTri& T) { return 0.5 * FMath::Abs(Cross(FPoint(T.P[1]) - FPoint(T.P[0]), FPoint(T.P[2]) - FPoint(T.P[0]))); }

	/** The outline's edges, binned: near an edge, and inside (even-odd), without testing every edge for every point. */
	struct FOutline
	{
		struct FEdge { FPoint A, B; };
		TArray<FEdge> Edges;
		FBins Near{ 200.0 };
		TMap<int32, TArray<int32>> Strips; // by Y
		static constexpr double StripCm = 100.0;
		explicit FOutline(const TArray<TArray<FPoint>>& Rings)
		{
			for (const TArray<FPoint>& Ring : Rings)
			{
				for (int32 I = 0, N = Ring.Num(); I < N; ++I)
				{
					const FEdge E{ Ring[I], Ring[(I + 1) % N] };
					const int32 Id = Edges.Add(E);
					FBox2d Box(ForceInit);
					Box += E.A; Box += E.B;
					Near.Add(Id, Box);
					for (int32 S = FMath::FloorToInt(Box.Min.Y / StripCm); S <= FMath::FloorToInt(Box.Max.Y / StripCm); ++S) Strips.FindOrAdd(S).Add(Id);
				}
			}
		}
		bool Within(FPoint P, double Dist) const
		{
			bool bNear = false;
			Near.Visit(FBox2d(P, P).ExpandBy(Dist), [&](int32 Id) { bNear = bNear || SegmentDistance(P, Edges[Id].A, Edges[Id].B) < Dist; });
			return bNear;
		}
		bool Inside(FPoint P) const
		{
			bool bIn = false;
			if (const TArray<int32>* List = Strips.Find(FMath::FloorToInt(P.Y / StripCm)))
			{
				for (int32 Id : *List)
				{
					const FPoint A = Edges[Id].A, B = Edges[Id].B;
					if ((A.Y > P.Y) != (B.Y > P.Y) && P.X < A.X + (P.Y - A.Y) * (B.X - A.X) / (B.Y - A.Y)) bIn = !bIn;
				}
			}
			return bIn;
		}
	};
}

bool Build(const FIn& In, FOut& Out)
{
	Out = FOut();
	// Work is counted, not timed: the same region gives the same answer on every PC, busy or quiet. One unit is one face or
	// edge looked at or one term of the height solve; the two library calls (union, triangulation) count by their input.
	int64& Work = Out.Work;
	auto Late = [&]() { return In.LimitWork > 0 && Work > In.LimitWork; };
	auto Fail = [&](const TCHAR* Why) { Out.Fail = Why; return false; };
	if (In.Tris.IsEmpty()) return Fail(TEXT("no faces"));

	// 1. The union of the members' footprints, every triangle wound the same way (NonZero fill).
	TArray<FGeneralPolygon2d> Pieces;
	Pieces.Reserve(In.Tris.Num());
	FBins TriBins(200.0);
	// Each member face's plan box and area, asked for many times below.
	TArray<FBox2d> TriBox;
	TArray<double> TriArea;
	TriBox.Init(FBox2d(ForceInit), In.Tris.Num());
	TriArea.SetNumZeroed(In.Tris.Num());
	for (int32 I = 0; I < In.Tris.Num(); ++I)
	{
		const FTri& T = In.Tris[I];
		for (int32 K = 0; K < 3; ++K) TriBox[I] += FPoint(T.P[K]);
		TriArea[I] = PlanArea(T);
		FPolygon2d Poly;
		for (int32 K = 0; K < 3; ++K) Poly.AppendVertex(FPoint(T.P[K]));
		if (FMath::Abs(Poly.SignedArea()) < 1.0) continue; // under 1 cm^2: a sliver adds nothing
		if (Poly.IsClockwise()) Poly.Reverse();
		Pieces.Add(FGeneralPolygon2d(Poly));
		TriBins.Add(I, TriBox[I]);
	}
	Work += LibraryWork * Pieces.Num();
	if (Late()) return Fail(TEXT("over the work limit"));
	TArray<FGeneralPolygon2d> Union, Closed;
	if (Pieces.IsEmpty() || !PolygonsUnion(Pieces, Union, false) || Union.IsEmpty()) return Fail(TEXT("the union of the pieces failed"));
	// 2. Close the gaps narrower than GapCm (out, then back in; mitred so square corners stay square).
	if (In.GapCm <= 0.0 || !PolygonsOffsets(0.5 * In.GapCm, -0.5 * In.GapCm, Union, Closed, false, 4.0, EPolygonOffsetJoinType::Miter) || Closed.IsEmpty())
	{
		Closed = Union;
	}
	double AreaUnion = 0.0, AreaClosed = 0.0;
	for (const FGeneralPolygon2d& G : Union) AreaUnion += FMath::Abs(G.SignedArea());
	for (const FGeneralPolygon2d& G : Closed) AreaClosed += FMath::Abs(G.SignedArea());
	Out.ClosedCm2 = FMath::Max(0.0, AreaClosed - AreaUnion);

	// 3. Back onto the original vertices: snap each ring vertex to a point within SnapCm, and put
	// every original point that lies on a ring's edge into it, so a strip's row and a curb's line
	// meet the region vertex for vertex.
	FBins PointBins(50.0);
	for (int32 I = 0; I < In.Points.Num(); ++I) PointBins.Add(I, FBox2d(FPoint(In.Points[I]), FPoint(In.Points[I])));
	auto Nearest = [&](FPoint P, double Within) -> int32
	{
		int32 Best = INDEX_NONE;
		double BestD = Within;
		PointBins.Visit(FBox2d(P, P).ExpandBy(Within), [&](int32 Id)
		{
			const double D = FPoint::Distance(P, FPoint(In.Points[Id]));
			if (D <= BestD) { BestD = D; Best = Id; }
		});
		return Best;
	};
	struct FRingVertex { FPoint P; int32 Point; };
	TArray<TArray<FRingVertex>> Rings;
	TArray<bool> IsHole;
	auto AddRing = [&](const FPolygon2d& Poly, bool bHole)
	{
		TArray<FRingVertex> Snapped;
		for (const FPoint& V : Poly.GetVertices())
		{
			const int32 Id = Nearest(V, SnapCm);
			Snapped.Add({ Id == INDEX_NONE ? V : FPoint(In.Points[Id]), Id });
		}
		TArray<FRingVertex> Ring;
		for (int32 I = 0, N = Snapped.Num(); I < N; ++I)
		{
			const FRingVertex A = Snapped[I], B = Snapped[(I + 1) % N];
			Ring.Add(A);
			struct FOn { double T; int32 Id; };
			TArray<FOn> On;
			FBox2d Box(ForceInit);
			Box += A.P; Box += B.P;
			PointBins.Visit(Box.ExpandBy(OnEdgeCm), [&](int32 Id)
			{
				++Work;
				if (Id == A.Point || Id == B.Point) return;
				double T;
				const FPoint P(In.Points[Id]);
				if (SegmentDistance(P, A.P, B.P, &T) > OnEdgeCm || T <= 1.e-4 || T >= 1.0 - 1.e-4) return;
				if (!On.ContainsByPredicate([&](const FOn& O) { return O.Id == Id; })) On.Add({ T, Id });
			});
			On.Sort([](const FOn& L, const FOn& R) { return L.T < R.T; });
			for (const FOn& O : On) Ring.Add({ FPoint(In.Points[O.Id]), O.Id });
		}
		// Drop repeats (two points closer than the on-edge tolerance).
		TArray<FRingVertex> Clean;
		for (const FRingVertex& V : Ring)
		{
			if (Clean.Num() && FPoint::Distance(Clean.Last().P, V.P) < OnEdgeCm) continue;
			Clean.Add(V);
		}
		while (Clean.Num() > 1 && FPoint::Distance(Clean[0].P, Clean.Last().P) < OnEdgeCm) Clean.Pop();
		if (Clean.Num() < 3) return;
		Rings.Add(MoveTemp(Clean));
		IsHole.Add(bHole);
	};
	for (const FGeneralPolygon2d& G : Closed)
	{
		AddRing(G.GetOuter(), false);
		for (const FPolygon2d& H : G.GetHoles()) AddRing(H, true);
	}
	if (Rings.IsEmpty()) return Fail(TEXT("no outline"));
	if (Late()) return Fail(TEXT("over the work limit"));
	TArray<TArray<FPoint>> Plain;
	for (const TArray<FRingVertex>& Ring : Rings)
	{
		TArray<FPoint>& P = Plain.AddDefaulted_GetRef();
		for (const FRingVertex& V : Ring) P.Add(V.P);
	}
	FBox2d Bounds(ForceInit);
	for (const TArray<FPoint>& Ring : Plain) for (FPoint P : Ring) Bounds += P;
	const FOutline Outline(Plain);

	// 4. The vertices: the rings, then the original points inside (a crown line, a grade break),
	// then a lattice where there are none (the closed gaps, a wide junction's middle).
	FConstrainedDelaunay2d Cdt;
	Cdt.bOrientedEdges = false;
	Cdt.FillRule = FConstrainedDelaunay2d::EFillRule::Odd;
	TArray<int32> VertPoint;
	for (int32 R = 0; R < Rings.Num(); ++R)
	{
		const int32 Start = Cdt.Vertices.Num();
		const int32 N = Rings[R].Num();
		for (const FRingVertex& V : Rings[R]) { Cdt.Vertices.Add(V.P); VertPoint.Add(V.Point); }
		TArray<FIndex2i>& Edges = IsHole[R] ? Cdt.HoleEdges : Cdt.Edges;
		for (int32 I = 0; I < N; ++I) Edges.Add(FIndex2i(Start + I, Start + (I + 1) % N));
	}
	FBins Steiner(60.0);
	auto Crowded = [&](FPoint P, double Within)
	{
		bool bNear = false;
		Steiner.Visit(FBox2d(P, P).ExpandBy(Within), [&](int32 Id) { bNear |= FPoint::Distance(P, Cdt.Vertices[Id]) < Within; });
		return bNear;
	};
	TSet<int32> OnRing;
	for (int32 Id : VertPoint) if (Id != INDEX_NONE) OnRing.Add(Id);
	for (int32 I = 0; I < In.Points.Num(); ++I)
	{
		const FPoint P(In.Points[I]);
		if (OnRing.Contains(I) || !Outline.Inside(P) || Outline.Within(P, 3.0) || Crowded(P, 5.0)) continue;
		Steiner.Add(Cdt.Vertices.Num(), FBox2d(P, P));
		Cdt.Vertices.Add(P);
		VertPoint.Add(I);
	}
	for (double Y = FMath::FloorToDouble(Bounds.Min.Y / LatticeCm) * LatticeCm; Y <= Bounds.Max.Y; Y += LatticeCm)
	{
	if (Late()) return Fail(TEXT("over the work limit"));
	Work += FMath::CeilToInt64((Bounds.Max.X - Bounds.Min.X) / LatticeCm) * LatticeWork;
	for (double X = FMath::FloorToDouble(Bounds.Min.X / LatticeCm) * LatticeCm; X <= Bounds.Max.X; X += LatticeCm)
	{
		const FPoint P(X, Y);
		if (!Outline.Inside(P) || Outline.Within(P, 0.3 * LatticeCm) || Crowded(P, 0.45 * LatticeCm)) continue;
		Steiner.Add(Cdt.Vertices.Num(), FBox2d(P, P));
		Cdt.Vertices.Add(P);
		VertPoint.Add(INDEX_NONE);
	}
	}
	Work += LibraryWork * Cdt.Vertices.Num();
	if (Late()) return Fail(TEXT("over the work limit"));
	if (!Cdt.Triangulate() || Cdt.Triangles.IsEmpty()) return Fail(TEXT("the triangulation failed"));
	const int32 NV = Cdt.Vertices.Num();
	while (VertPoint.Num() < NV) VertPoint.Add(INDEX_NONE); // a split bowtie adds vertices at the end

	// 5. One owner everywhere: the pieces in order of priority (0 owns the join).
	struct FPiece { int32 Id; int32 Score; bool bRoad; double Area; };
	TArray<FPiece> Order;
	{
		TMap<int32, int32> Slot;
		for (int32 I = 0; I < In.Tris.Num(); ++I)
		{
			const FTri& T = In.Tris[I];
			int32& At = Slot.FindOrAdd(T.Piece, INDEX_NONE);
			if (At == INDEX_NONE) At = Order.Add({ T.Piece, T.Score, T.Owner != INDEX_NONE, 0.0 });
			Order[At].Area += TriArea[I];
		}
		// Areas to the square metre: the through road before the one that ends here, not a rounding error.
		Order.Sort([](const FPiece& L, const FPiece& R)
		{
			if (L.Score != R.Score) return L.Score > R.Score;
			if (L.bRoad != R.bRoad) return L.bRoad;
			const double La = FMath::RoundToDouble(L.Area * 1.e-4), Ra = FMath::RoundToDouble(R.Area * 1.e-4);
			return La != Ra ? La > Ra : L.Id < R.Id;
		});
	}
	TMap<int32, int32> RankOf;
	for (int32 I = 0; I < Order.Num(); ++I) RankOf.Add(Order[I].Id, I);
	TArray<int32> TriRank;
	for (const FTri& T : In.Tris) TriRank.Add(RankOf[T.Piece]);
	// The member face at a point: of the first piece that covers it, else the nearest.
	auto Under = [&](FPoint P, bool& bCovered) -> int32
	{
		int32 Best = INDEX_NONE;
		double BestD = 1.e9;
		bCovered = false;
		TriBins.Visit(FBox2d(P, P).ExpandBy(In.GapCm + 1.0), [&](int32 Id)
		{
			++Work;
			// A box farther off than what was found cannot be nearer.
			if (TriBox[Id].ComputeSquaredDistanceToPoint(P) > FMath::Square(bCovered ? 0.05 : FMath::Max(BestD, 0.05))) return;
			const double D = TriDistance(In.Tris[Id], P);
			if (D <= 0.05)
			{
				if (!bCovered || TriRank[Id] < TriRank[Best] || (TriRank[Id] == TriRank[Best] && Id < Best)) Best = Id;
				bCovered = true;
			}
			else if (!bCovered && D < BestD) { Best = Id; BestD = D; }
		});
		return Best;
	};
	// One piece's own surface at a point, its nearest face's plane run on where the piece does not reach.
	auto OwnHeight = [&](int32 Rank, FPoint P, double& OutZ)
	{
		int32 Best = INDEX_NONE;
		double BestD = In.GapCm + 1.0;
		TriBins.Visit(FBox2d(P, P).ExpandBy(BestD), [&](int32 Id)
		{
			++Work;
			if (TriRank[Id] != Rank || TriArea[Id] < 100.0) return; // a sliver has no plane to run on
			if (TriBox[Id].ComputeSquaredDistanceToPoint(P) > FMath::Square(BestD)) return;
			const double D = TriDistance(In.Tris[Id], P);
			if (D < BestD || (D == BestD && Best != INDEX_NONE && Id < Best)) { Best = Id; BestD = D; }
		});
		if (Best == INDEX_NONE) return false;
		OutZ = Height(In.Tris[Best], P);
		return true;
	};
	TArray<double> Target, H;
	TArray<int32> Of; // the rank of the piece that owns each vertex
	TArray<bool> Fixed, Covered;
	Target.Init(0.0, NV); H.Init(0.0, NV); Of.Init(INDEX_NONE, NV); Fixed.Init(false, NV); Covered.Init(false, NV);
	Out.From.Init(INDEX_NONE, NV);
	for (int32 I = 0; I < NV; ++I)
	{
		if ((I & 255) == 0 && Late()) return Fail(TEXT("over the work limit"));
		const FPoint P = Cdt.Vertices[I];
		bool bCovered;
		const int32 Tri = Under(P, bCovered);
		Out.From[I] = Tri;
		if (Tri == INDEX_NONE) return Fail(TEXT("a vertex far from every piece"));
		Covered[I] = bCovered;
		if (bCovered)
		{
			Of[I] = TriRank[Tri];
			Target[I] = Height(In.Tris[Tri], P);
			// The owner keeps its own surface exactly: no change of grade on the main road.
			Fixed[I] = Of[I] == 0;
		}
		else
		{
			const FVector W = Weights(In.Tris[Tri], P).ComponentMax(FVector::ZeroVector); // near its edge, not its plane run on
			Target[I] = (In.Tris[Tri].P[0].Z * W.X + In.Tris[Tri].P[1].Z * W.Y + In.Tris[Tri].P[2].Z * W.Z) / FMath::Max(W.X + W.Y + W.Z, 1.e-9);
		}
		const int32 Pt = VertPoint[I];
		const bool bOnSeam = In.SideCm > 0.0 && (FMath::Min(P.X, P.Y) < 0.1 || FMath::Max(P.X, P.Y) > In.SideCm - 0.1);
		if (Pt != INDEX_NONE && (In.Hard[Pt] || bOnSeam))
		{
			// Another road's fixed row under or over the main road (two roads that meet at the Tile's edge): the main road's surface
			// stays and the other's row bends to it. Taking the row's height would put a bump in it, and giving the whole region up
			// left every step in it (Miami Beach, 2026-12-23: 17 of 28). It does not mend the edge itself: where the main road runs
			// along the edge and only this Tile has it, the next Tile's end of the side road stays at the row's height, as before.
			const double Off = Fixed[I] ? FMath::Abs(In.Points[Pt].Z - Target[I]) : 0.0;
			if (Off > MaxRowOffCm) return Fail(TEXT("a fixed row stands off the main road"));
			if (Off <= 2.0) Target[I] = In.Points[Pt].Z;
			Fixed[I] = true;
		}
		else if (bOnSeam && bCovered)
		{
			Fixed[I] = true;
		}
		H[I] = Target[I];
	}

	// 6. The heights, piece by piece in order of priority. A yielding piece keeps its own shape (its crown and
	// grade) and takes one smooth correction: at its owner's edge the whole difference, easing out over BlendCm.
	// A vertex is only ever pulled by vertices of its own piece or of one that owns it, never by one that yields to it.
	struct FLink { int32 To; double Weight; double Rest; bool bOwn; };
	TArray<TArray<int32>> Next;
	Next.SetNum(NV);
	for (const FIndex3i& T : Cdt.Triangles)
	{
		const int32 V[] = { T.A, T.B, T.C };
		for (int32 K = 0; K < 3; ++K) { Next[V[K]].AddUnique(V[(K + 1) % 3]); Next[V[(K + 1) % 3]].AddUnique(V[K]); }
	}
	// A closed gap goes with the lowest piece beside it: that is the one that bends to meet the other.
	for (int32 Pass = 0; Pass < 64; ++Pass)
	{
		TArray<TPair<int32, int32>> Found;
		bool bAll = true;
		for (int32 I = 0; I < NV; ++I)
		{
			if (Of[I] != INDEX_NONE) continue;
			int32 Low = INDEX_NONE;
			for (int32 J : Next[I]) Low = FMath::Max(Low, Of[J]);
			if (Low == INDEX_NONE) bAll = false;
			else Found.Emplace(I, Low);
		}
		for (const TPair<int32, int32>& F : Found) Of[F.Key] = F.Value;
		if (bAll || Found.IsEmpty()) break;
	}
	TArray<TArray<int32>> ByRank;
	ByRank.SetNum(Order.Num());
	for (int32 I = 0; I < NV; ++I)
	{
		if (Of[I] == INDEX_NONE) Of[I] = Order.Num() - 1;
		if (!Fixed[I]) ByRank[Of[I]].Add(I);
	}
	TArray<TArray<FLink>> Links;
	Links.SetNum(NV);
	// A vertex is asked for its height on one piece by each neighbour: found once per piece.
	TArray<int32> KnownRank;
	TArray<double> KnownZ;
	TBitArray<> KnownOk(false, NV);
	KnownRank.Init(INDEX_NONE, NV);
	KnownZ.SetNumZeroed(NV);
	auto OwnAt = [&](int32 Rank, int32 V, double& OutZ)
	{
		if (KnownRank[V] != Rank)
		{
			KnownRank[V] = Rank;
			KnownOk[V] = OwnHeight(Rank, Cdt.Vertices[V], KnownZ[V]);
		}
		if (KnownOk[V]) OutZ = KnownZ[V];
		return bool(KnownOk[V]);
	};
	for (int32 Rank = 0; Rank < ByRank.Num(); ++Rank)
	{
		for (int32 I : ByRank[Rank])
		{
			double Zi = Target[I];
			const bool bOwnI = Covered[I] || OwnAt(Rank, I, Zi);
			for (int32 J : Next[I])
			{
				if (Of[J] > Rank) continue;
				double Zj = Target[J];
				const bool bOwn = bOwnI && ((Covered[J] && Of[J] == Rank) || OwnAt(Rank, J, Zj));
				const double Weight = FMath::Square(In.BlendCm) / FMath::Max(FPoint::DistSquared(Cdt.Vertices[I], Cdt.Vertices[J]), 400.0);
				Links[I].Add({ J, Weight, bOwn ? Zi - Zj : 0.0, bOwn });
			}
		}
		if (Late()) return Fail(TEXT("over the work limit"));
	}
	constexpr double Omega = 1.6;
	constexpr int32 MaxIterations = 3000;
	for (const TArray<int32>& Block : ByRank)
	{
		if (Block.IsEmpty()) continue;
		// The block's equations in one run of memory: what does not change from pass to pass is added up once.
		struct FEquation { int32 Vertex, End; double Const, InvDen; };
		struct FTerm { int32 To; double Weight; };
		TArray<FEquation> Equations;
		TArray<FTerm> Terms;
		Equations.Reserve(Block.Num());
		Terms.Reserve(Block.Num() * 7);
		for (int32 I : Block)
		{
			// Its own surface holds a vertex; a closed gap has none and only follows its neighbours.
			double Const = Covered[I] ? Target[I] : 0.0, Den = Covered[I] ? 1.0 : 0.0;
			for (const FLink& L : Links[I]) { Const += L.Weight * L.Rest; Den += L.Weight; Terms.Add({ L.To, L.Weight }); }
			if (Den > 0.0) Equations.Add({ I, Terms.Num(), Const, 1.0 / Den });
		}
		int32 Pass = 0;
		double Change = 0.0;
		for (; Pass < MaxIterations; ++Pass)
		{
			Change = 0.0;
			int32 Term = 0;
			for (const FEquation& E : Equations)
			{
				double Num = E.Const;
				for (; Term < E.End; ++Term) Num += Terms[Term].Weight * H[Terms[Term].To];
				const double Move = Omega * (Num * E.InvDen - H[E.Vertex]);
				Change = FMath::Max(Change, FMath::Abs(Move));
				H[E.Vertex] += Move;
			}
			Work += Terms.Num();
			if (Change < 0.005) break;
			if (Late()) return Fail(TEXT("over the work limit"));
		}
		Out.Iterations = FMath::Max(Out.Iterations, Pass);
		if (Change > 0.1) return Fail(TEXT("the heights did not settle"));
		for (int32 I : Block)
		{
			if (!Covered[I]) continue;
			for (const FLink& L : Links[I])
			{
				if (!L.bOwn) continue; // no surface of its own there to compare with
				// Under half a metre apart the measure is the pieces' own millimetres, not a slope (estimate).
				const double Dist = FMath::Max(FPoint::Distance(Cdt.Vertices[I], Cdt.Vertices[L.To]), 50.0);
				Out.WorstBend = FMath::Max(Out.WorstBend, FMath::Abs(H[I] - H[L.To] - L.Rest) / Dist);
			}
		}
	}
	if (In.MaxBend > 0.0 && Out.WorstBend > In.MaxBend) return Fail(TEXT("the join would be too steep"));

	// 7. The result.
	Out.Verts.SetNum(NV);
	Out.Point = VertPoint;
	for (int32 I = 0; I < NV; ++I)
	{
		Out.Verts[I] = FVector(Cdt.Vertices[I], H[I]);
		if (VertPoint[I] != INDEX_NONE) Out.MaxMoveCm = FMath::Max(Out.MaxMoveCm, FMath::Abs(H[I] - In.Points[VertPoint[I]].Z));
	}
	for (const FIndex3i& T : Cdt.Triangles)
	{
		FIntVector F(T.A, T.B, T.C);
		const double A2 = Cross(Cdt.Vertices[F.Y] - Cdt.Vertices[F.X], Cdt.Vertices[F.Z] - Cdt.Vertices[F.X]);
		if (FMath::Abs(A2) < 0.01) continue;
		if (A2 > 0.0) Swap(F.Y, F.Z);
		Out.Faces.Add(F);
		bool bCovered;
		const int32 Tri = Under((Cdt.Vertices[F.X] + Cdt.Vertices[F.Y] + Cdt.Vertices[F.Z]) / 3.0, bCovered);
		if (Tri == INDEX_NONE) return Fail(TEXT("a face far from every piece"));
		Out.FaceOwner.Add(In.Tris[Tri].Owner);
		Out.FaceFrom.Add(Tri);
	}
	Out.Rings = MoveTemp(Plain);
	if (Out.Faces.IsEmpty()) return Fail(TEXT("no faces came out"));
	return true;
}
}

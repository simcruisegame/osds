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

	double RingDistance(const TArray<TArray<FPoint>>& Rings, FPoint P)
	{
		double Best = TNumericLimits<double>::Max();
		for (const TArray<FPoint>& Ring : Rings)
		{
			for (int32 I = 0, N = Ring.Num(); I < N; ++I) Best = FMath::Min(Best, SegmentDistance(P, Ring[I], Ring[(I + 1) % N]));
		}
		return Best;
	}
}

bool Build(const FIn& In, FOut& Out)
{
	Out = FOut();
	if (In.Tris.IsEmpty()) return false;

	// 1. The union of the members' footprints, every triangle wound the same way (NonZero fill).
	TArray<FGeneralPolygon2d> Pieces;
	Pieces.Reserve(In.Tris.Num());
	FBins TriBins(200.0);
	for (int32 I = 0; I < In.Tris.Num(); ++I)
	{
		const FTri& T = In.Tris[I];
		FPolygon2d Poly;
		for (int32 K = 0; K < 3; ++K) Poly.AppendVertex(FPoint(T.P[K]));
		if (FMath::Abs(Poly.SignedArea()) < 1.0) continue; // under 1 cm^2: a sliver adds nothing
		if (Poly.IsClockwise()) Poly.Reverse();
		Pieces.Add(FGeneralPolygon2d(Poly));
		FBox2d Box(ForceInit);
		for (int32 K = 0; K < 3; ++K) Box += FPoint(T.P[K]);
		TriBins.Add(I, Box);
	}
	TArray<FGeneralPolygon2d> Union, Closed;
	if (Pieces.IsEmpty() || !PolygonsUnion(Pieces, Union, false) || Union.IsEmpty()) return false;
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
	if (Rings.IsEmpty()) return false;
	TArray<TArray<FPoint>> Plain;
	for (const TArray<FRingVertex>& Ring : Rings)
	{
		TArray<FPoint>& P = Plain.AddDefaulted_GetRef();
		for (const FRingVertex& V : Ring) P.Add(V.P);
	}
	FBox2d Bounds(ForceInit);
	for (const TArray<FPoint>& Ring : Plain) for (FPoint P : Ring) Bounds += P;
	auto Inside = [&](FPoint P)
	{
		bool bIn = false;
		for (const TArray<FPoint>& Ring : Plain)
		{
			for (int32 I = 0, J = Ring.Num() - 1; I < Ring.Num(); J = I++)
			{
				if ((Ring[I].Y > P.Y) != (Ring[J].Y > P.Y) && P.X < Ring[I].X + (P.Y - Ring[I].Y) * (Ring[J].X - Ring[I].X) / (Ring[J].Y - Ring[I].Y))
					bIn = !bIn;
			}
		}
		return bIn;
	};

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
		if (OnRing.Contains(I) || !Inside(P) || RingDistance(Plain, P) < 3.0 || Crowded(P, 5.0)) continue;
		Steiner.Add(Cdt.Vertices.Num(), FBox2d(P, P));
		Cdt.Vertices.Add(P);
		VertPoint.Add(I);
	}
	for (double Y = FMath::FloorToDouble(Bounds.Min.Y / LatticeCm) * LatticeCm; Y <= Bounds.Max.Y; Y += LatticeCm)
	for (double X = FMath::FloorToDouble(Bounds.Min.X / LatticeCm) * LatticeCm; X <= Bounds.Max.X; X += LatticeCm)
	{
		const FPoint P(X, Y);
		if (!Inside(P) || RingDistance(Plain, P) < 0.3 * LatticeCm || Crowded(P, 0.45 * LatticeCm)) continue;
		Steiner.Add(Cdt.Vertices.Num(), FBox2d(P, P));
		Cdt.Vertices.Add(P);
		VertPoint.Add(INDEX_NONE);
	}
	if (!Cdt.Triangulate() || Cdt.Triangles.IsEmpty()) return false;
	const int32 NV = Cdt.Vertices.Num();
	while (VertPoint.Num() < NV) VertPoint.Add(INDEX_NONE); // a split bowtie adds vertices at the end

	// 5. What each vertex stands on: the highest-priority member face under it (the first, among equals).
	TArray<double> Target, H;
	TArray<double> Weight;
	TArray<bool> Fixed;
	Target.Init(0.0, NV); H.Init(0.0, NV); Weight.Init(0.0, NV); Fixed.Init(false, NV);
	Out.From.Init(INDEX_NONE, NV);
	TArray<int32> Scores;
	for (const FTri& T : In.Tris) Scores.AddUnique(T.Score);
	Scores.Sort([](int32 A, int32 B) { return A > B; });
	auto Under = [&](FPoint P, bool& bCovered) -> int32
	{
		int32 Best = INDEX_NONE;
		double BestD = TNumericLimits<double>::Max();
		bCovered = false;
		TriBins.Visit(FBox2d(P, P).ExpandBy(In.GapCm + 1.0), [&](int32 Id)
		{
			const double D = TriDistance(In.Tris[Id], P);
			const bool bIn = D <= 0.05;
			if (bIn && (!bCovered || In.Tris[Id].Score > In.Tris[Best].Score || (In.Tris[Id].Score == In.Tris[Best].Score && Id < Best)))
			{
				Best = Id; bCovered = true; BestD = 0.0;
			}
			else if (!bCovered && D < BestD) { Best = Id; BestD = D; }
		});
		return Best;
	};
	for (int32 I = 0; I < NV; ++I)
	{
		const FPoint P = Cdt.Vertices[I];
		bool bCovered;
		const int32 Tri = Under(P, bCovered);
		Out.From[I] = Tri;
		if (Tri == INDEX_NONE) return false;
		const int32 Tier = Scores.IndexOfByKey(In.Tris[Tri].Score);
		if (bCovered)
		{
			Target[I] = Height(In.Tris[Tri], P);
			// The top priority holds its own surface, the next bends a little, the rest bend to meet them.
			Weight[I] = Tier == 0 ? 100.0 : (Tier == 1 ? 10.0 : 1.0);
		}
		const int32 Pt = VertPoint[I];
		const bool bOnSeam = In.SideCm > 0.0 && (FMath::Min(P.X, P.Y) < 0.1 || FMath::Max(P.X, P.Y) > In.SideCm - 0.1);
		if (Pt != INDEX_NONE && (In.Hard[Pt] || bOnSeam))
		{
			Fixed[I] = true;
			Target[I] = In.Points[Pt].Z;
		}
		else if (bOnSeam && bCovered)
		{
			Fixed[I] = true;
		}
		H[I] = Target[I];
	}

	// 6. One height field: each vertex holds its surface's height by its weight and pulls toward its
	// neighbours by BlendCm^2 / length^2 (a membrane), solved by over-relaxed Gauss-Seidel.
	TArray<TArray<TPair<int32, double>>> Links;
	Links.SetNum(NV);
	auto Link = [&](int32 A, int32 B)
	{
		for (const TPair<int32, double>& L : Links[A]) if (L.Key == B) return;
		const double C = FMath::Square(In.BlendCm) / FMath::Max(FPoint::DistSquared(Cdt.Vertices[A], Cdt.Vertices[B]), 400.0);
		Links[A].Add({ B, C });
		Links[B].Add({ A, C });
	};
	for (const FIndex3i& T : Cdt.Triangles) { Link(T.A, T.B); Link(T.B, T.C); Link(T.C, T.A); }
	// Uncovered vertices (a closed gap) start from their covered neighbours.
	TBitArray<> Known(false, NV);
	for (int32 I = 0; I < NV; ++I) Known[I] = Weight[I] > 0.0 || Fixed[I];
	for (int32 Pass = 0; Pass < 64; ++Pass)
	{
		bool bAll = true;
		for (int32 I = 0; I < NV; ++I)
		{
			if (Known[I]) continue;
			double Sum = 0.0; int32 Count = 0;
			for (const TPair<int32, double>& L : Links[I]) if (Known[L.Key]) { Sum += H[L.Key]; ++Count; }
			if (Count) { H[I] = Sum / Count; Known[I] = true; }
			else bAll = false;
		}
		if (bAll) break;
	}
	constexpr double Omega = 1.6;
	for (Out.Iterations = 0; Out.Iterations < 3000; ++Out.Iterations)
	{
		double Change = 0.0;
		for (int32 I = 0; I < NV; ++I)
		{
			if (Fixed[I]) continue;
			double Num = Weight[I] * Target[I], Den = Weight[I];
			for (const TPair<int32, double>& L : Links[I]) { Num += L.Value * H[L.Key]; Den += L.Value; }
			if (Den <= 0.0) continue;
			const double Next = H[I] + Omega * (Num / Den - H[I]);
			Change = FMath::Max(Change, FMath::Abs(Next - H[I]));
			H[I] = Next;
		}
		if (Change < 0.005) break;
	}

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
		Out.FaceOwner.Add(Tri == INDEX_NONE ? INDEX_NONE : In.Tris[Tri].Owner);
	}
	Out.Rings = MoveTemp(Plain);
	return !Out.Faces.IsEmpty();
}
}

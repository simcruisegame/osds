// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsSeamWeb.h"

#include "Dom/JsonObject.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsGeo.h"
#include "World/OsdsTracks.h"
#include "World/OsdsTransitions.h"

#include <atomic>

namespace OsdsSeamWeb
{
namespace
{
	TAutoConsoleVariable<int32> CVarWeb(TEXT("osds.World.SeamWeb"), 0,
		TEXT("Resolve pavement, markings and ground on newly built Tiles. 0 keeps the original meshes."));
	// Each part can be switched off alone (read once per Tile; only with osds.World.SeamWeb 1).
	TAutoConsoleVariable<int32> CVarPave(TEXT("osds.World.SeamWeb.Pave"), 1,
		TEXT("Seam Web: one paved surface owns the ground; lower ones are clipped to its edge and stitched."));
	TAutoConsoleVariable<int32> CVarGround(TEXT("osds.World.SeamWeb.Ground"), 0, // off until seen in game (4.3)
		TEXT("Seam Web: terrain is cut under pavement and joined to its edges; the old skirts go."));
	TAutoConsoleVariable<int32> CVarPaint(TEXT("osds.World.SeamWeb.Paint"), 1,
		TEXT("Seam Web: markings only on their own surviving road; no street markings in a race venue."));
	TAutoConsoleVariable<int32> CVarFair(TEXT("osds.World.SeamWeb.Fair"), 0, // off until seen in game (4.3)
		TEXT("Seam Web: smooth sawtooth road edges and the material boundaries that share them."));
	TAutoConsoleVariable<int32> CVarMask(TEXT("osds.World.SeamWeb.Mask"), 0, // off until seen in game (4.3)
		TEXT("Seam Web: parking and plaza areas in the ground's paving channel, its edges smoothed."));

	struct FParts
	{
		bool bPave = true, bGround = true, bPaint = true, bFair = true, bMask = true;
		static FParts Read()
		{
			FParts P;
			P.bPave = CVarPave.GetValueOnAnyThread() != 0;
			P.bGround = CVarGround.GetValueOnAnyThread() != 0;
			P.bPaint = CVarPaint.GetValueOnAnyThread() != 0;
			P.bFair = CVarFair.GetValueOnAnyThread() != 0;
			P.bMask = CVarMask.GetValueOnAnyThread() != 0;
			return P;
		}
	};

	struct FRules
	{
		int32 Track = 60, Pit = 50, Road = 30, Junction = 30, Side = 24, Drive = 22, Parking = 20, Path = 10;

		static FRules Read()
		{
			FRules R;
			FString Text;
			TSharedPtr<FJsonObject> Root;
			const TSharedPtr<FJsonObject>* Scores = nullptr;
			if (FFileHelper::LoadFileToString(Text, *FPaths::Combine(FPaths::ProjectDir(), TEXT("data/knowledge/seam-web.json")))
				&& FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) && Root.IsValid()
				&& Root->TryGetObjectField(TEXT("priority"), Scores)
				&& (*Scores)->TryGetNumberField(TEXT("track"), R.Track) && (*Scores)->TryGetNumberField(TEXT("pit_apron"), R.Pit)
				&& (*Scores)->TryGetNumberField(TEXT("road"), R.Road) && (*Scores)->TryGetNumberField(TEXT("junction"), R.Junction)
				&& (*Scores)->TryGetNumberField(TEXT("walk_shoulder"), R.Side) && (*Scores)->TryGetNumberField(TEXT("driveway"), R.Drive)
				&& (*Scores)->TryGetNumberField(TEXT("parking_plaza"), R.Parking) && (*Scores)->TryGetNumberField(TEXT("path"), R.Path))
			{
				return R;
			}
			UE_LOG(LogTemp, Warning, TEXT("SeamWeb: missing or invalid seam-web.json, using default priorities"));
			return FRules();
		}

		int32 Score(const FSpan& S, const FOsdsRoadNetwork& Roads) const
		{
			switch (S.Kind)
			{
			case EKind::Ribbon:
			{
				const FOsdsRibbon& R = Roads.Ribbons[S.Ribbon];
				if (R.bPit || (R.bTrack && R.Name.Contains(TEXT("apron")))) return Pit;
				return R.bTrack ? Track : Road + R.Rank;
			}
			case EKind::Junction: return Junction + S.Rank;
			case EKind::Side: return Side;
			case EKind::Grade: return Side - 1;
			case EKind::Driveway: return Drive;
			case EKind::Parking: return Parking;
			case EKind::Path: return Path;
			case EKind::Terrain: return MIN_int32 + 1;
			default: return MIN_int32;
			}
		}
	};

	// All geometry below is Tile-local cm. Keep numerical tolerances well below a render float's ULP.
	constexpr double Eps = 1.e-5;
	using FPoint = FVector2d;
	using FPoly = TArray<FPoint, TInlineAllocator<8>>;
	using FPieces = TArray<FPoly, TInlineAllocator<4>>;
	double Cross(FPoint A, FPoint B) { return A.X * B.Y - A.Y * B.X; }

	// The graded shoulder's outer edge: a bank can be much higher than the old, deliberately
	// recessed terrain. Let the fill take up the remainder instead of tipping the last strip on end.
	void Grade(FOsdsMeshData& M, const FSpan& S)
	{
		if (S.Kind != EKind::Grade || S.Columns != 2) return;
		const double Run = OsdsTransitions::Get(EOsdsTransition::RuralShoulderDitch).FillSlopeRun;
		for (int32 I = 0; I < S.Rows && I < S.GradedRows.Num(); ++I)
		{
			if (!S.GradedRows[I]) continue;
			const FVector A = M.Positions[S.FirstVertex + I * 2];
			FVector& Outer = M.Positions[S.FirstVertex + I * 2 + 1];
			const double Rise = FVector::Dist2D(A, Outer) / FMath::Max(1.0, Run);
			Outer.Z = FMath::Clamp(Outer.Z, A.Z - Rise, A.Z + Rise);
		}
	}

	FIntVector Key(const FVector& P) { return FIntVector(FMath::RoundToInt(P.X * 10.0), FMath::RoundToInt(P.Y * 10.0), FMath::RoundToInt(P.Z * 10.0)); }

	// Remove alternating lateral errors along each carriageway's columns (its edges are the
	// material boundaries). A steady turn, an end section and the crossfall are left alone.
	// The move is keyed by the vertex's position, so every copy of a boundary (the shoulder,
	// the curb, a corner fill) moves with it and the boundary stays closed.
	void Fair(FOsdsTileBuild& B, const FInputs& Inputs)
	{
		TMap<FIntVector, FVector> Moves;
		for (const FSpan& S : Inputs.Spans)
		{
			if (S.Kind != EKind::Ribbon || S.Rows < 4 || S.Columns <= 0) continue;
			const FOsdsMeshData& M = B.Layer(S.Layer);
			if (S.FirstVertex + S.Rows * S.Columns > M.Positions.Num()) continue;
			TArray<FVector> Row;
			Row.SetNumUninitialized(S.Rows);
			for (int32 C = 0; C < S.Columns; ++C)
			{
				for (int32 I = 0; I < S.Rows; ++I) Row[I] = M.Positions[S.FirstVertex + S.Columns * I + C];
				auto Turn = [&](int32 I) { return Cross(FPoint(Row[I] - Row[I-1]), FPoint(Row[I+1] - Row[I])); };
				for (int32 I = 1; I + 1 < S.Rows; ++I)
				{
					const double Bend = Turn(I);
					if (!(I > 1 && Bend * Turn(I-1) < 0.0) && !(I + 2 < S.Rows && Bend * Turn(I+1) < 0.0)) continue;
					const FPoint D(Row[I+1] - Row[I-1]);
					const double T = FPoint::DotProduct(FPoint(Row[I] - Row[I-1]), D) / FMath::Max(D.SizeSquared(), Eps);
					if (T <= 0.0 || T >= 1.0) continue;
					const FVector Offset = FMath::Lerp(Row[I-1], Row[I+1], T) - Row[I];
					// 25 cm maximum correction (estimate); half a discrete Laplacian cancels a sawtooth.
					Moves.Add(Key(Row[I]), (0.5 * Offset).GetClampedToMaxSize(25.0));
				}
			}
		}
		if (Moves.IsEmpty()) return;
		for (EOsdsTileLayer L : { EOsdsTileLayer::Asphalt, EOsdsTileLayer::Concrete, EOsdsTileLayer::Props })
		{
			for (FVector& P : B.Layer(L).Positions)
			{
				if (const FVector* Move = Moves.Find(Key(P))) P += *Move;
			}
		}
	}

	struct FFace
	{
		FVector P[3];
		FBox2d Box = FBox2d(ForceInit);
		const FSpan* Span;
		bool bDeck;
		int32 Offset;
		int32 Seen = 0;

		FFace(const FOsdsMeshData& M, const int32* V, const FSpan& S, bool bBridge)
			: P{ M.Positions[V[0]], M.Positions[V[1]], M.Positions[V[2]] }, Span(&S), bDeck(bBridge), Offset(M.Indices.Num())
		{
			for (const FVector& Q : P) Box += FPoint(Q);
		}

		FPoint XY(int32 I) const { return FPoint(P[I % 3]); }
		double Area2() const { return Cross(XY(1) - XY(0), XY(2) - XY(0)); }
		FVector Weights(FPoint Q) const
		{
			const double D = Area2();
			const double B = Cross(Q - XY(0), XY(2) - XY(0)) / D;
			const double C = Cross(XY(1) - XY(0), Q - XY(0)) / D;
			return FVector(1.0 - B - C, B, C);
		}
		double Height(FPoint Q) const
		{
			const FVector W = Weights(Q);
			return P[0].Z * W.X + P[1].Z * W.Y + P[2].Z * W.Z;
		}
	};

	// A local broad phase. A face spanning several bins is visited once per query.
	struct FGrid
	{
		TArray<FFace> Faces;
		TMap<FIntPoint, TArray<int32>> Bins;
		int32 Query = 0;
		static constexpr double BinCm = 400.0;
		static FIntPoint Bin(FPoint P) { return FIntPoint(FMath::FloorToInt(P.X / BinCm), FMath::FloorToInt(P.Y / BinCm)); }
		void Add(const FFace& F)
		{
			const int32 Id = Faces.Add(F);
			const FIntPoint A = Bin(F.Box.Min), B = Bin(F.Box.Max);
			for (int32 Y = A.Y; Y <= B.Y; ++Y)
			for (int32 X = A.X; X <= B.X; ++X) Bins.FindOrAdd(FIntPoint(X, Y)).Add(Id);
		}

		template<class Func> void Visit(const FBox2d& Box, Func Fn)
		{
			++Query;
			const FIntPoint A = Bin(Box.Min), B = Bin(Box.Max);
			for (int32 Y = A.Y; Y <= B.Y; ++Y)
			for (int32 X = A.X; X <= B.X; ++X)
			{
				const TArray<int32>* List = Bins.Find(FIntPoint(X, Y));
				if (!List) continue;
				for (int32 Id : *List)
				{
					FFace& F = Faces[Id];
					if (F.Seen == Query) continue;
					F.Seen = Query;
					if (Box.Intersect(F.Box)) Fn(F);
				}
			}
		}
	};

	// Partition a convex polygon by a directed line. All faces are clockwise in XY.
	void Split(const FPoly& In, FPoint A, FPoint B, FPoly& Inside, FPoly& Outside)
	{
		const FPoint Edge = B - A;
		const double Tol = Eps * Edge.Size();
		FPoint Prev = In.Last();
		double D0 = Cross(Edge, Prev - A);
		for (FPoint Q : In)
		{
			const double D1 = Cross(Edge, Q - A);
			if ((D0 < -Tol && D1 > Tol) || (D1 < -Tol && D0 > Tol))
			{
				const FPoint Hit = FMath::Lerp(Prev, Q, D0 / (D0 - D1));
				Inside.Add(Hit);
				Outside.Add(Hit);
			}
			if (D1 <= Tol) Inside.Add(Q);
			if (D1 >= -Tol) Outside.Add(Q);
			Prev = Q;
			D0 = D1;
		}
	}

	// Separating axes first. In particular, never extend the cutting planes of a merely
	// adjacent triangle through the subject. That creates needle fans along every station.
	bool Overlaps(const FPoly& Poly, const FFace& F)
	{
		for (int32 I = 0; I < 3; ++I)
		{
			const FPoint A = F.XY(I), D = F.XY(I+1) - A;
			const double Limit = -Eps * D.Size();
			bool bOutside = true;
			for (FPoint Q : Poly) if (Cross(D, Q - A) < Limit) { bOutside = false; break; }
			if (bOutside) return false;
		}
		FPoint A = Poly.Last();
		for (FPoint Q : Poly)
		{
			const FPoint D = Q - A;
			if (FMath::Min3(Cross(D, F.XY(0) - A), Cross(D, F.XY(1) - A), Cross(D, F.XY(2) - A)) >= -Eps * D.Size()) return false;
			A = Q;
		}
		return true;
	}

	// Keep the outside of each successive half-plane, carrying only the inside to the next cut.
	// Paint uses the complementary operation, retaining only its own ribbon's surviving triangles.
	void Cut(FPoly Poly, const FFace& F, FPieces& Out, bool bPaint)
	{
		for (int32 I = 0; I < 3 && Poly.Num() >= 3; ++I)
		{
			FPoly Inside, Outside;
			Split(Poly, F.XY(I), F.XY(I+1), Inside, Outside);
			if (!bPaint && Outside.Num() >= 3) Out.Add(MoveTemp(Outside));
			Poly = MoveTemp(Inside);
		}
		if (bPaint && Poly.Num() >= 3) Out.Add(MoveTemp(Poly));
	}

	/** Vertex channels follow their own original triangle, even at another material's height. */
	int32 Vertex(FOsdsMeshData& M, const FFace& Source, const int32* V, FVector P)
	{
		for (int32 K = 0; K < 3; ++K) if (P.Equals(Source.P[K], Eps)) return V[K];
		const FVector W = Source.Weights(FPoint(P));
		auto UV = [&](TArray<FVector2D>& Channel)
		{
			if (Channel.IsEmpty()) return;
			const FVector2D Value = Channel[V[0]] * W.X + Channel[V[1]] * W.Y + Channel[V[2]] * W.Z;
			Channel.Add(Value);
		};
		UV(M.UV0); UV(M.UV1); UV(M.UV2);
		const FVector N = M.Normals[V[0]] * W.X + M.Normals[V[1]] * W.Y + M.Normals[V[2]] * W.Z;
		const FLinearColor Color = M.Colors[V[0]] * float(W.X) + M.Colors[V[1]] * float(W.Y) + M.Colors[V[2]] * float(W.Z);
		return M.Add(P, N.GetSafeNormal(), Color);
	}

	// Course polygons cover infield Tiles too. For an open mapped fragment use the run-off
	// beyond each station. Test the entire marking's bounding disc, including long stop bars.
	struct FVenue
	{
		struct FLine { TArray<FPoint> Points; double Radius; bool bClosed; FBox2d Bounds = FBox2d(ForceInit); };
		TArray<FLine> Lines;

		explicit FVenue(const FOsdsTileBuild& B)
		{
			if (B.Layer(EOsdsTileLayer::Paint).IsEmpty()) return;
			const double Runoff = OsdsTransitions::Get(EOsdsTransition::TrackRunoff).ReachM;
			for (const FOsdsRibbon& R : B.Roads.Ribbons)
			{
				if (!R.bTrack || R.St.Num() < 2) continue;
				FLine& L = Lines.AddDefaulted_GetRef();
				L.Radius = 0.0;
				for (const FOsdsRibbonStation& St : R.St)
				{
					L.Points.Add(St.C * 100.0);
					L.Radius = FMath::Max(L.Radius, (St.HalfW + Runoff) * 100.0);
				}
				L.bClosed = L.Points[0].Equals(L.Points.Last(), OsdsRoadSection::StationStepM * 100.0);
			}
			const FPoint Origin(B.Tile.X, B.Tile.Y);
			OsdsTracks::ForEachRaceTrack([&](const FOsdsTrack& T)
			{
				if (!T.IsRaceway() || T.CourseLonLat.Num() < 3) return;
				const FPoint Centre = OsdsGeo::LonLatToTile(T.CentreLon, T.CentreLat) - Origin;
				if ((Centre - FPoint(0.5, 0.5)).Size() * B.TileSizeM > OsdsTracks::TrackReachM) return;
				FLine& L = Lines.AddDefaulted_GetRef();
				L.Radius = (T.WidthM * 0.5 + Runoff) * 100.0;
				for (FPoint LL : T.CourseLonLat) L.Points.Add((OsdsGeo::LonLatToTile(LL.X, LL.Y) - Origin) * (100.0 * B.TileSizeM));
				// Only a course that comes back to its start has an inside (a drag strip or a
				// mapped fragment does not: its band alone is the venue). 50 m (estimate).
				L.bClosed = FPoint::Distance(L.Points[0], L.Points.Last()) < 5000.0;
			});
			for (FLine& L : Lines) for (FPoint P : L.Points) L.Bounds += P;
		}

		bool Covers(const FBox2d& Box) const
		{
			const FPoint P = Box.GetCenter();
			for (const FLine& L : Lines)
			{
				const double Radius = L.Radius + Box.GetExtent().Size();
				if (!L.Bounds.ExpandBy(Radius).IsInsideOrOn(P)) continue;
				bool bInside = false;
				FPoint A = L.bClosed ? L.Points.Last() : L.Points[0];
				for (FPoint B : L.Points)
				{
					const FPoint D = B - A;
					const double T = FMath::Clamp(FPoint::DotProduct(P - A, D) / FMath::Max(D.SizeSquared(), Eps), 0.0, 1.0);
					if ((A + D * T - P).SizeSquared() <= Radius * Radius) return true;
					if ((A.Y > P.Y) != (B.Y > P.Y) && P.X < A.X + (P.Y - A.Y) * D.X / D.Y) bInside = !bInside;
					A = B;
				}
				if (L.bClosed && bInside) return true;
			}
			return false;
		}
	};

	// The terrain at an exposed edge takes its exact height. Ease the surrounding fill back to
	// the conditioned DEM within two grid cells, keeping the existing shared Seam samples.
	double JoinHeight(FGrid& Grid, const FFace& Source, FPoint P, double Cell, double Side)
	{
		const double Z = Source.Height(P);
		const bool bGround = Source.Span->Kind == EKind::Terrain;
		const bool bRoad = Source.Span->Kind == EKind::Ribbon || Source.Span->Kind == EKind::Junction;
		const bool bSeam = FMath::Min(FMath::Min(P.X, P.Y), FMath::Min(Side - P.X, Side - P.Y)) < Eps;
		const double Reach = bGround && !bSeam ? 2.0 * Cell : (bRoad && !bSeam ? 200.0 : Eps); // approach length (estimate)
		double Best = Reach * Reach, Target = Z;
		const FSpan* Owner = nullptr;
		Grid.Visit(FBox2d(P, P).ExpandBy(Reach), [&](const FFace& F)
		{
			if (bGround && F.bDeck) return;
			if ((F.bDeck || Source.bDeck) && FMath::Abs(F.P[0].Z - Z) > 300.0) return; // RoadNetwork JoinLevelM
			for (int32 I = 0; I < 3; ++I)
			{
				const FPoint A = F.XY(I), D = F.XY(I+1) - A;
				const double T = FMath::Clamp(FPoint::DotProduct(P - A, D) / FMath::Max(D.SizeSquared(), Eps * Eps), 0.0, 1.0);
				const double Dist = (P - (A + D * T)).SizeSquared();
				if (Dist >= Best || (F.Span == Source.Span && Dist > Eps * Eps)) continue;
				Target = FMath::Lerp(F.P[I].Z, F.P[(I+1)%3].Z, T);
				Owner = F.Span;
				Best = Dist;
			}
		});
		if (!Owner) return Z;
		if (Best <= Eps * Eps) return Target;
		const double D = FMath::Sqrt(Best);
		const double U = D / Reach;
		// Allow the existing shoulder's drainage and crown. Limit the residual correction on
		// the first row, fading to the existing profile with zero derivative at the far end.
		const double Rise = D * (bGround ? 0.25 : 0.08); // (estimate) 1:4 fill, 8% approach
		return FMath::Lerp(FMath::Clamp(Z, Target - Rise, Target + Rise), Z, U * U * (3.0 - 2.0 * U));
	}

	// A cutter can end halfway along a surviving edge. Insert its samples in order so
	// a crown or bank break between the two ends cannot leave a vertical crack.
	void Stitch(FOsdsTileBuild& B, FGrid& Grid, const FFace& F)
	{
		struct FKnot { double Along; FVector P; };
		TArray<FKnot, TInlineAllocator<4>> Knots;
		Grid.Visit(F.Box.ExpandBy(Eps), [&](const FFace& Other)
		{
			if (&Other == &F || ((Other.bDeck || F.bDeck) && (Other.Span->Kind == EKind::Terrain
				|| F.Span->Kind == EKind::Terrain || FMath::Abs(F.P[0].Z - Other.P[0].Z) > 300.0))) return;
			for (const FVector& P : Other.P)
			{
				if (!F.Box.ExpandBy(Eps).IsInsideOrOn(FPoint(P))) continue;
				for (int32 K = 0; K < 3; ++K)
				{
					const FPoint D = F.XY(K+1) - F.XY(K), Delta = FPoint(P) - F.XY(K);
					const double L2 = D.SizeSquared();
					if (L2 <= Eps || FMath::Square(Cross(D, Delta)) > Eps * Eps * L2) continue;
					const double T = FPoint::DotProduct(Delta, D) / L2;
					if (T <= 1.e-7 || T >= 1.0 - 1.e-7) continue;
					const double H = FMath::Lerp(F.P[K].Z, F.P[(K+1)%3].Z, T);
					if (FMath::Abs(P.Z - H) < 0.001 || (F.bDeck && FMath::Abs(P.Z - H) > 300.0)) continue;
					if (!Knots.ContainsByPredicate([&](const FKnot& Q) { return FPoint(Q.P).Equals(FPoint(P), Eps); }))
						Knots.Add({ K + T, P });
				}
			}
		});
		if (Knots.IsEmpty()) return;
		Knots.Sort([](const FKnot& A, const FKnot& C) { return A.Along < C.Along; });
		FOsdsMeshData& M = B.Layer(F.Span->Layer);
		const int32 V[] = { M.Indices[F.Offset], M.Indices[F.Offset+1], M.Indices[F.Offset+2] };
		TArray<int32, TInlineAllocator<8>> Ring;
		int32 Next = 0;
		for (int32 K = 0; K < 3; ++K)
		{
			Ring.Add(V[K]);
			while (Next < Knots.Num() && Knots[Next].Along < K+1) Ring.Add(Vertex(M, F, V, Knots[Next++].P));
		}
		const int32 Mid = Vertex(M, F, V, (F.P[0] + F.P[1] + F.P[2]) / 3.0);
		M.Indices[F.Offset] = Mid;
		M.Indices[F.Offset+1] = Ring.Last();
		M.Indices[F.Offset+2] = Ring[0];
		for (int32 K = 1; K < Ring.Num(); ++K) M.Indices.Append({ Mid, Ring[K-1], Ring[K] });
	}

	struct FWeb
	{
		FOsdsTileBuild& B;
		FVenue Venue;
		FGrid Grid;
		TArray<FFace> GroundCuts;
		TArray<int32> GroundVertices;
		TArray<int32> Original[static_cast<int32>(EOsdsTileLayer::Count)];
		FParts Parts;
		int32 Cuts = 0;
		explicit FWeb(FOsdsTileBuild& Build, const FParts& InParts) : B(Build), Venue(B), Parts(InParts) {}

		// The regular terrain has two triangles per cell. Skip whole runs outside the
		// two-cell fill band instead of making a spatial query for every DEM triangle.
		void Ground(TArray<int32>& Tris, const FSpan& S)
		{
			const int32 N = B.TerrainN;
			const bool bRegular = N > 0 && Tris.Num() == 6 * N * N;
			TBitArray<> Near(false, bRegular ? N * N : 0);
			if (bRegular)
			{
				const double Scale = FGrid::BinCm * N / (B.TileSizeM * 100.0);
				for (const auto& Pair : Grid.Bins)
				{
					const FIntPoint K = Pair.Key;
					const int32 X0 = FMath::Max(0, FMath::FloorToInt(K.X * Scale) - 2);
					const int32 X1 = FMath::Min(N - 1, FMath::FloorToInt((K.X + 1) * Scale) + 2);
					const int32 Y0 = FMath::Max(0, FMath::FloorToInt(K.Y * Scale) - 2);
					const int32 Y1 = FMath::Min(N - 1, FMath::FloorToInt((K.Y + 1) * Scale) + 2);
					for (int32 Y = Y0; Y <= Y1; ++Y)
					for (int32 X = X0; X <= X1; ++X) Near[Y*N + X] = true;
				}
			}
			FOsdsMeshData& M = B.Layer(S.Layer);
			for (int32 I = 0; I < Tris.Num(); )
			{
				if (bRegular && !Near[I/6])
				{
					const int32 Start = I;
					do { I += 6; } while (I < Tris.Num() && !Near[I/6]);
					M.Indices.Append(&Tris[Start], I - Start);
					continue;
				}
				Resolve(S, &Tris[I]);
				I += 3;
			}
		}

		void Resolve(const FSpan& S, const int32* Indices)
		{
			FOsdsMeshData& M = B.Layer(S.Layer);
			int32 V[] = { Indices[0], Indices[1], Indices[2] };
			auto Deck = [&](int32 I) { return S.DeckRows.Num() && S.DeckRows[(I - S.FirstVertex) / S.Columns]; };
			const bool bDeck = Deck(V[0]) && Deck(V[1]) && Deck(V[2]);
			auto Graded = [&](int32 I) { return S.GradedRows[(I - S.FirstVertex) / S.Columns]; };
			if (S.Kind == EKind::Paint && !Parts.bPaint)
			{
				M.Indices.Append(V, 3);
				return;
			}
			if (S.Kind == EKind::Skirt || (S.Kind == EKind::Grade && !(Graded(V[0]) && Graded(V[1]) && Graded(V[2]))))
			{
				// The skirts only hide the gap to a terrain that is no longer joined to the edge.
				if (!Parts.bGround)
				{
					M.Indices.Append(V, 3);
					return;
				}
				// Keep the vertical fascia on a genuinely open end, never across a join.
				bool bOpenEnd = S.Columns == 0 && S.Layer == EOsdsTileLayer::Asphalt;
				if (bOpenEnd)
				{
					const FFace End(M, V, S, false);
					const FPoint Mid = End.Box.GetCenter();
					int32 Incident = 0;
					Grid.Visit(End.Box.ExpandBy(Eps), [&](const FFace& F)
					{
						if (F.bDeck || F.Weights(Mid).GetMin() < -1.e-7) return;
						Incident += F.Span->Ribbon == S.Ribbon && (F.Span->Kind == EKind::Junction || F.Span->Kind == EKind::Ribbon) ? 1 : 2;
					});
					bOpenEnd = Incident == 1;
				}
				if (bDeck || bOpenEnd) M.Indices.Append(V, 3);
				return;
			}

			const FFace Source(M, V, S, bDeck);
			// Only faces that look up own ground. A curb's face, a fascia or a deck's underside
			// (in plan a line, or wound the other way) stays as it was built.
			if (Source.Area2() >= -Eps)
			{
				M.Indices.Append(V, 3);
				return;
			}
			const bool bGround = S.Kind == EKind::Terrain, bPaint = S.Kind == EKind::Paint;
			if (!bGround && !bPaint && !Parts.bPave)
			{
				M.Indices.Append(V, 3);
				Grid.Add(Source);
				return;
			}
			if (bPaint && !B.Roads.Ribbons[S.Ribbon].bTrack && Venue.Covers(Source.Box)) return;

			const FPoly Triangle{ Source.XY(0), Source.XY(1), Source.XY(2) };
			FPieces Pieces;
			TArray<const FFace*, TInlineAllocator<4>> Painted;
			if (!bPaint) Pieces.Add(Triangle);
			bool bNear = bGround; // Ground already culled the distant cells
			const double Cell = B.TileSizeM * 100.0 / FMath::Max(1, B.TerrainN);
			const double Margin = S.Kind == EKind::Ribbon || S.Kind == EKind::Junction ? 200.0 : Eps;
			bool bTouch = false;
			Grid.Visit(Source.Box.ExpandBy(Margin), [&](const FFace& F)
			{
				if (bGround && F.bDeck) return;
				if (bPaint)
				{
					if (F.Span->Kind != EKind::Ribbon || F.Span->Ribbon != S.Ribbon || !F.Box.Intersect(Source.Box) || !Overlaps(Triangle, F)) return;
					const int32 Before = Pieces.Num();
					Cut(Triangle, F, Pieces, true);
					if (Pieces.Num() != Before) Painted.Add(&F);
					return;
				}
				if (Pieces.IsEmpty()) return;
				if ((bDeck || F.bDeck) && FMath::Abs(Source.P[0].Z - F.P[0].Z) > 300.0) return;
				bNear |= F.Span != &S;
				if (!F.Box.Intersect(Source.Box)) return;
				bTouch = true;
				for (int32 I = Pieces.Num() - 1; I >= 0; --I)
				{
					if (!Overlaps(Pieces[I], F)) continue;
					FPoly Piece = MoveTemp(Pieces[I]);
					Pieces.RemoveAtSwap(I, 1, EAllowShrinking::No);
					Cut(MoveTemp(Piece), F, Pieces, false);
					bNear = true;
					++Cuts;
				}
			});
			if (Pieces.IsEmpty()) return;
			if (!bNear && !bPaint)
			{
				M.Indices.Append(V, 3);
				if (!bGround) Grid.Add(Source);
				return;
			}

			int32 PieceIndex = 0;
			for (const FPoly& Poly : Pieces)
			{
				TArray<int32, TInlineAllocator<8>> Ring;
				for (FPoint Q : Poly)
				{
					int32 OriginalId = INDEX_NONE;
					if (bGround)
					{
						for (int32 K = 0; K < 3; ++K) if (Q == Source.XY(K)) OriginalId = V[K];
						if (OriginalId != INDEX_NONE && GroundVertices[OriginalId] != INDEX_NONE)
						{
							Ring.Add(GroundVertices[OriginalId]);
							continue;
						}
					}
					const double Z = bPaint ? Painted[PieceIndex]->Height(Q) + S.LiftCm
						: JoinHeight(Grid, Source, Q, Cell, B.TileSizeM * 100.0);
					const int32 Id = Vertex(M, Source, V, FVector(Q, Z));
					if (OriginalId != INDEX_NONE) GroundVertices[OriginalId] = Id;
					Ring.Add(Id);
				}
				++PieceIndex;
				for (int32 J = 2; J < Ring.Num(); ++J)
				{
					const int32 Face[] = { Ring[0], Ring[J-1], Ring[J] };
					const FFace Made(M, Face, S, bDeck);
					if (Made.Area2() >= -Eps) continue;
					M.Indices.Append(Face, 3);
					if (!bGround && !bPaint) Grid.Add(Made);
					if (bGround && (bTouch || Face[0] != V[0] || Face[1] != V[1] || Face[2] != V[2])) GroundCuts.Add(Made);
				}
			}
		}
	};

	// The ground skin is one physical surface. A lot and a path share its paving channel.
	// Keep the stronger coverage and filter along the local tangent, ignoring flat interiors.
	void PavingMask(FOsdsTileBuild& B, const FInputs& Inputs)
	{
		constexpr int32 N = OsdsGroundMask::Size;
		if ((!Inputs.bHasPaths && Inputs.LotCoverage.IsEmpty()) || B.Mask.Num() != N*N) return;
		TArray<uint8> Paved;
		Paved.SetNumUninitialized(N*N);
		for (int32 I = 0; I < N*N; ++I)
		{
			FColor& C = B.Mask[I];
			if (!Inputs.LotCoverage.IsEmpty()) C.B = FMath::Max(C.B, Inputs.LotCoverage[I]);
			Paved[I] = C.B;
		}
		for (int32 Y = 1; Y < N-1; ++Y)
		for (int32 X = 1; X < N-1; ++X)
		{
			const int32 I = Y*N+X;
			const int32 Dx = FMath::Abs(Paved[I+1] - Paved[I-1]), Dy = FMath::Abs(Paved[I+N] - Paved[I-N]);
			if (Dx == 0 && Dy == 0) continue;
			const int32 Along = Dx > Dy ? N : 1;
			B.Mask[I].B = static_cast<uint8>((Paved[I-Along] + 2*Paved[I] + Paved[I+Along] + 2) / 4);
		}
	}

	// Keep unrecorded walls, kerb ramps, props and race detail verbatim. Reclaim the
	// unused vertices of buried surfaces before both the static mesh and collision copy them.
	void Compact(FOsdsMeshData& M)
	{
		TArray<int32> Remap;
		Remap.Init(INDEX_NONE, M.Positions.Num());
		for (int32 I : M.Indices) Remap[I] = 0;
		int32 Count = 0;
		for (int32 I = 0; I < Remap.Num(); ++I)
		{
			if (Remap[I] == INDEX_NONE) continue;
			Remap[I] = Count;
			if (I != Count)
			{
				M.Positions[Count] = M.Positions[I];
				M.Normals[Count] = M.Normals[I];
				M.Colors[Count] = M.Colors[I];
				if (!M.UV0.IsEmpty()) M.UV0[Count] = M.UV0[I];
				if (!M.UV1.IsEmpty()) M.UV1[Count] = M.UV1[I];
				if (!M.UV2.IsEmpty()) M.UV2[Count] = M.UV2[I];
			}
			++Count;
		}
		for (int32& I : M.Indices) I = Remap[I];
		M.Positions.SetNum(Count); M.Normals.SetNum(Count); M.Colors.SetNum(Count);
		if (!M.UV0.IsEmpty()) M.UV0.SetNum(Count);
		if (!M.UV1.IsEmpty()) M.UV1.SetNum(Count);
		if (!M.UV2.IsEmpty()) M.UV2.SetNum(Count);
	}
}

bool Enabled()
{
	return CVarWeb.GetValueOnAnyThread() != 0;
}

bool FGround::Height(int32 Cell, FVector2d P, double& OutM) const
{
	for (auto It = Cells.CreateConstKeyIterator(Cell); It; ++It)
	{
		const FTriangle& T = It.Value();
		const FPoint A(T.A.X, T.A.Y), AB = FPoint(T.B.X, T.B.Y) - A, AC = FPoint(T.C.X, T.C.Y) - A;
		const double Det = Cross(AB, AC);
		if (FMath::Abs(Det) < 1.e-12) continue;
		const double U = Cross(P - A, AC) / Det, V = Cross(AB, P - A) / Det;
		if (U < -1.e-5 || V < -1.e-5 || U + V > 1.0 + 1.e-5) continue;
		OutM = T.A.Z + U * (T.B.Z - T.A.Z) + V * (T.C.Z - T.A.Z);
		return true;
	}
	return false;
}

void Apply(FOsdsTileBuild& B, FInputs& Inputs)
{
	const double Start = FPlatformTime::Seconds();
	const FParts Parts = FParts::Read();
	if (Parts.bMask) PavingMask(B, Inputs);
	if (Inputs.Spans.IsEmpty())
	{
		B.SeamWebMs = (FPlatformTime::Seconds() - Start) * 1000.0;
		return;
	}
	static const FRules Rules = FRules::Read();
	if (Parts.bFair) Fair(B, Inputs);
	FWeb Web(B, Parts);
	FOsdsMeshData& Terrain = B.Layer(EOsdsTileLayer::Terrain);
	Inputs.Add({ EOsdsTileLayer::Terrain, 0, Terrain.Indices.Num(), EKind::Terrain });
	Web.GroundVertices.Init(INDEX_NONE, Terrain.Positions.Num());
	// Gather in emission order before sorting. Builders always append to their own layer.
	for (const FSpan& S : Inputs.Spans)
	{
		FOsdsMeshData& M = B.Layer(S.Layer);
		TArray<int32>& Original = Web.Original[static_cast<int32>(S.Layer)];
		if (Original.IsEmpty())
		{
			// As in MakeRenderData, a partial optional channel is absent. In particular,
			// Props can include faces from several independent detail builders.
			if (M.UV0.Num() != M.Positions.Num() || M.UV1.Num() != M.Positions.Num())
			{
				M.UV0.Reset();
				M.UV1.Reset();
			}
			if (M.UV2.Num() != M.Positions.Num()) M.UV2.Reset();
			Original = MoveTemp(M.Indices);
			M.Indices.Reserve(Original.Num());
		}
		if (Parts.bGround) Grade(M, S);
	}
	Inputs.Spans.StableSort([&](const FSpan& A, const FSpan& C)
	{
		return Rules.Score(A, B.Roads) > Rules.Score(C, B.Roads);
	});

	// The asphalt shader bites up to 12 cm out of its outer edge (#129). The ground now
	// ends exactly at that edge. Keep the ravel and spill but move the opacity cut beyond it.
	if (Parts.bGround) for (FVector2D& UV : B.Layer(EOsdsTileLayer::Asphalt).UV0) if (UV.Y >= 0.3) UV.Y += 0.13;
	B.CarriagewayPoints.Reset();
	for (const FSpan& S : Inputs.Spans)
	{
		TArray<int32>& Original = Web.Original[static_cast<int32>(S.Layer)];
		FOsdsMeshData& M = B.Layer(S.Layer);
		if (S.Kind == EKind::Terrain)
		{
			if (Parts.bGround) Web.Ground(Original, S);
			else M.Indices.Append(Original);
			continue;
		}
		const int32 Begin = M.Indices.Num();
		for (int32 I = S.Begin; I < S.End; I += 3)
		{
			if (Original[I] == INDEX_NONE) continue; // already taken by an overlapping range
			Web.Resolve(S, &Original[I]);
			Original[I] = INDEX_NONE;
		}
		if (S.Kind == EKind::Ribbon || S.Kind == EKind::Junction)
		{
			TBitArray<> Used(false, M.Positions.Num());
			for (int32 I = Begin; I < M.Indices.Num(); ++I)
			{
				const int32 Id = M.Indices[I];
				if (!Used[Id]) B.CarriagewayPoints.Add(M.Positions[Id]);
				Used[Id] = true;
			}
		}
	}

	// The ground never owns pavement. Index only its cut cells, after all subtractions.
	for (const FFace& F : Web.GroundCuts) Web.Grid.Add(F);
	const int32 BeforeStitch = Terrain.Indices.Num();
	for (const FFace& F : Web.Grid.Faces) Stitch(B, Web.Grid, F);
	if (!Web.GroundCuts.IsEmpty() && B.TerrainN > 0)
	{
		TSharedRef<FGround, ESPMode::ThreadSafe> Patch = MakeShared<FGround, ESPMode::ThreadSafe>();
		auto Keep = [&](int32 I)
		{
			const FVector A = Terrain.Positions[Terrain.Indices[I]] * 0.01;
			const FVector C = Terrain.Positions[Terrain.Indices[I+1]] * 0.01;
			const FVector D = Terrain.Positions[Terrain.Indices[I+2]] * 0.01;
			const FVector Mid = (A + C + D) * (B.TerrainN / (3.0 * B.TileSizeM));
			Patch->Cells.Add(FMath::FloorToInt(Mid.Y) * B.TerrainN + FMath::FloorToInt(Mid.X),
				FGround::FTriangle{ FVector3f(A), FVector3f(C), FVector3f(D) });
		};
		for (const FFace& F : Web.GroundCuts) Keep(F.Offset);
		for (int32 I = BeforeStitch; I < Terrain.Indices.Num(); I += 3) Keep(I);
		B.WebGround = Patch;
	}
	for (int32 L = 0; L < static_cast<int32>(EOsdsTileLayer::Count); ++L)
	{
		const TArray<int32>& Original = Web.Original[L];
		if (Original.IsEmpty()) continue;
		FOsdsMeshData& M = B.Layers[L];
		for (int32 I = 0; L != static_cast<int32>(EOsdsTileLayer::Terrain) && I < Original.Num(); I += 3)
		{
			if (Original[I] != INDEX_NONE) M.Indices.Append(&Original[I], 3);
		}
		Compact(M);
	}
	B.SeamWebMs = (FPlatformTime::Seconds() - Start) * 1000.0;
	// The first tiles' cost in the log, for the frame-time report; the rest at Verbose.
	static std::atomic<int32> Logged{0};
	if (Logged.fetch_add(1) < 40)
	{
		UE_LOG(LogTemp, Display, TEXT("SeamWeb Tile %d_%d: %.2f ms, %d cuts, %d faces"), B.Tile.X, B.Tile.Y, B.SeamWebMs, Web.Cuts, Web.Grid.Faces.Num());
	}
	else
	{
		UE_LOG(LogTemp, Verbose, TEXT("SeamWeb Tile %d_%d: %.2f ms, %d cuts"), B.Tile.X, B.Tile.Y, B.SeamWebMs, Web.Cuts);
	}
}
}

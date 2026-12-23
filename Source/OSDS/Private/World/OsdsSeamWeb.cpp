// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsSeamWeb.h"

#include "Containers/IndirectArray.h"
#include "Dom/JsonObject.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Vehicle/OsdsSurfaces.h"
#include "World/OsdsGeo.h"
#include "World/OsdsPaveRegion.h"
#include "World/OsdsRoadCheck.h"
#include "World/OsdsTracks.h"
#include "World/OsdsTransitions.h"

#include <atomic>

namespace OsdsSeamWeb
{
namespace
{
	TAutoConsoleVariable<int32> CVarWeb(TEXT("osds.World.SeamWeb"), 1,
		TEXT("Resolve pavement, markings and ground on newly built Tiles. 0 keeps the original meshes."));
	// Each part can be switched off alone (read once per Tile; only with osds.World.SeamWeb 1).
	TAutoConsoleVariable<int32> CVarPave(TEXT("osds.World.SeamWeb.Pave"), 1,
		TEXT("Seam Web: one paved surface owns the ground; lower ones are clipped to its edge and stitched."));
	TAutoConsoleVariable<int32> CVarGround(TEXT("osds.World.SeamWeb.Ground"), 1,
		TEXT("Seam Web: terrain is cut under pavement and joined to its edges; the old skirts go."));
	TAutoConsoleVariable<int32> CVarGroundNear(TEXT("osds.World.SeamWeb.GroundNear"), 1,
		TEXT("1 (default): a point on the very border of a cut ground cell has the cut ground's height, in new tiles. 0: some such points get the ground from before the cut, as in 4.3."));
	TAutoConsoleVariable<int32> CVarVerge(TEXT("osds.World.SeamWeb.VergeJoin"), 1,
		TEXT("1 (default): beside a sidewalk or another road's edge the outer edge of a road's verge rises or falls to it as the ground there does, in new tiles. 0: it keeps the height of the ground from before the cut, as in 4.3 (steps of up to 45 cm)."));
	TAutoConsoleVariable<int32> CVarBlend(TEXT("osds.World.SeamWeb.EdgeBlend"), 1,
		TEXT("1 (default): the ground and a road's verge pass smoothly from one paved edge to the next, and a flush road edge stays level where a sidewalk ends beside it, in new tiles. 0: each point follows its nearest edge alone, with steps where that changes."));
	TAutoConsoleVariable<int32> CVarPaint(TEXT("osds.World.SeamWeb.Paint"), 1,
		TEXT("Seam Web: markings only on their own surviving road; no street markings in a race venue."));
	// Fair and Mask are off: with Ground and both of them on, Chicago's median had dark ragged gaps (docs/reference/seam-web.md).
	TAutoConsoleVariable<int32> CVarFair(TEXT("osds.World.SeamWeb.Fair"), 0,
		TEXT("Seam Web: smooth sawtooth road edges and the material boundaries that share them."));
	TAutoConsoleVariable<int32> CVarMask(TEXT("osds.World.SeamWeb.Mask"), 0,
		TEXT("Seam Web: parking and plaza areas in the ground's paving channel, its edges smoothed."));
	TAutoConsoleVariable<int32> CVarMesh(TEXT("osds.World.SeamWeb.Mesh"), 1,
		TEXT("Seam Web: where carriageways meet (junctions, merges, bends between ways, cul-de-sacs), one resolved paved mesh."));

	TAutoConsoleVariable<int32> CVarTracks(TEXT("osds.World.SeamWeb.Tracks"), 1,
		TEXT("Seam Web: on a banked oval, pit roads, links, aprons and streets lie at the oval's own height and end at the lap's edge. 0: tracks as without the web."));

	// Counted, not timed: with a clock (300 ms, up to 4.4) a busy PC gave up regions a quiet one made, so one tile came out two ways.
	TAutoConsoleVariable<float> CVarLimit(TEXT("osds.World.SeamWeb.LimitWork"), 150.f,
		TEXT("Seam Web: a paved region that takes more work than this (million steps, the same count on every PC) keeps its old pieces and is logged; 0: no limit."));
	TAutoConsoleVariable<int32> CVarAudit(TEXT("osds.World.SeamWeb.Audit"), 0,
		TEXT("1: count overlaps, holes, steps and stray paint on every newly built Tile and log them (slow; also with osds.World.SeamWeb 0)."));

	struct FParts
	{
		bool bPave = true, bGround = true, bVerge = true, bBlend = true, bPaint = true, bFair = true, bMask = true, bMesh = true;
		static FParts Read()
		{
			FParts P;
			P.bPave = CVarPave.GetValueOnAnyThread() != 0;
			P.bGround = CVarGround.GetValueOnAnyThread() != 0;
			P.bVerge = P.bGround && CVarVerge.GetValueOnAnyThread() != 0;
			P.bBlend = P.bGround && CVarBlend.GetValueOnAnyThread() != 0;
			P.bPaint = CVarPaint.GetValueOnAnyThread() != 0;
			P.bFair = CVarFair.GetValueOnAnyThread() != 0;
			P.bMask = CVarMask.GetValueOnAnyThread() != 0;
			P.bMesh = CVarMesh.GetValueOnAnyThread() != 0;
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
				if (R.bPit || R.bYieldsToOval || (R.bTrack && R.Name.Contains(TEXT("apron")))) return Pit;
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

	// Two paved surfaces nearer in height than this are one level and share an owner; farther apart they are a road and
	// one that crosses over it. One rule for every pair, whether or not the map tags a bridge (estimate).
	constexpr double LevelCm = 150.0;

	/** A sidewalk with its curb and gutter, or a raised median: it stands over what lies beside it. */
	bool IsKerb(const FSpan& S) { return S.Layer == EOsdsTileLayer::Concrete && S.Kind == EKind::Side; }
	/** A road's flush edge or gravel shoulder, or the verge past it. */
	bool IsFlush(const FSpan& S) { return S.Layer == EOsdsTileLayer::Asphalt && (S.Kind == EKind::Side || S.Kind == EKind::Grade); }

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
		uint8 Ends = 0; // a kerb's: bit K for the edge from corner K that is its strip's end. The builder closed it with an upright face.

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
		/** Height near the face: its plane, never past the face's own lowest and highest corner. */
		double Near(FPoint Q) const
		{
			return FMath::Clamp(Height(Q), FMath::Min3(P[0].Z, P[1].Z, P[2].Z), FMath::Max3(P[0].Z, P[1].Z, P[2].Z));
		}
	};

	// How far apart two faces are in height where they meet: in the middle of the ground they share, or of the gap.
	double Apart(const FFace& A, const FFace& C)
	{
		const FPoint Lo = FPoint::Max(A.Box.Min, C.Box.Min), Hi = FPoint::Min(A.Box.Max, C.Box.Max);
		const FPoint Mid = 0.5 * (Lo + Hi);
		return FMath::Abs(A.Near(Mid) - C.Near(Mid));
	}
	bool SameLevel(const FFace& A, const FFace& C) { return Apart(A, C) < LevelCm; }

	// A local broad phase: the Tile's square in bins, with one ring outside it for all that reaches past the edge.
	// A face spanning several bins is visited once per query.
	struct FGrid
	{
		TArray<FFace> Faces;
		TArray<TArray<int32>> Bins; // Across * Across, by row
		int32 Across;
		int32 Query = 0;
		static constexpr double BinCm = 400.0;
		explicit FGrid(double SideCm) : Across(FMath::Clamp(FMath::CeilToInt(SideCm / BinCm), 1, 1024) + 2) { Bins.SetNum(Across * Across); }
		int32 BinOf(double V) const { return FMath::FloorToInt(FMath::Clamp(V / BinCm + 1.0, 0.0, Across - 1.0)); }
		FIntPoint Bin(FPoint P) const { return FIntPoint(BinOf(P.X), BinOf(P.Y)); }
		void Add(const FFace& F)
		{
			const int32 Id = Faces.Add(F);
			const FIntPoint A = Bin(F.Box.Min), B = Bin(F.Box.Max);
			for (int32 Y = A.Y; Y <= B.Y; ++Y)
			for (int32 X = A.X; X <= B.X; ++X) Bins[Y * Across + X].Add(Id);
		}

		template<class Func> void Visit(const FBox2d& Box, Func Fn)
		{
			++Query;
			const FIntPoint A = Bin(Box.Min), B = Bin(Box.Max);
			for (int32 Y = A.Y; Y <= B.Y; ++Y)
			for (int32 X = A.X; X <= B.X; ++X)
			{
				for (int32 Id : Bins[Y * Across + X])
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

	/**
	 * May a verge's outer edge be moved here? Not on a banked oval's own ground, where it is on the oval's one surface already.
	 * That is asked at the place itself: bOneGround only says that the web resolves tracks and is true on every Tile, so as the
	 * question it kept the join off in every town (Miami Beach, 2026-12-23: 74 of the 74 verge steps that could be compared had not moved).
	 */
	bool VergeMoves(const FOsdsRoadNetwork& Roads, const FFace& Source, FPoint P, bool bVerge)
	{
		return bVerge && Source.Span->Kind == EKind::Grade && !(Roads.bOneGround && Roads.OvalGround(P / 100.0) >= 0);
	}

	// The terrain at an exposed edge takes its exact height. Ease the surrounding fill back to
	// the conditioned DEM within two grid cells, keeping the existing shared Seam samples.
	// So does a road's verge (EKind::Grade) at its outer edge, with bVerge. The builder laid that edge on its own ground, held
	// some 8 cm under the paving; the ground beside it now goes up to the paving's edge. A sidewalk's back 4 cm from a verge's
	// corner stood 24 cm over it, and the ground between was a wall (Alton Road, Miami Beach: 0.471 to 0.713 m).
	// With EdgeBlend it passes smoothly from one edge's height to the next, and nothing beside a kerb's closed end climbs it.
	double JoinHeight(FGrid& Grid, const FOsdsRoadNetwork& Roads, const FFace& Source, FPoint P, double Cell, double Side, const FParts& Parts)
	{
		double Z = Source.Height(P);
		const bool bGround = Source.Span->Kind == EKind::Terrain;
		const bool bRoad = Source.Span->Kind == EKind::Ribbon || Source.Span->Kind == EKind::Junction;
		const bool bSeam = FMath::Min(FMath::Min(P.X, P.Y), FMath::Min(Side - P.X, Side - P.Y)) < Eps;
		const bool bSoft = !bSeam && VergeMoves(Roads, Source, P, Parts.bVerge);
		// A verge is 1.5 m wide. Under that it never sees its own road's edge, and paving further off leaves the ground room to rise.
		constexpr double VergeReachCm = 140.0;
		const double Reach = bGround && !bSeam ? 2.0 * Cell : (bRoad && !bSeam ? 200.0 : (bSoft ? VergeReachCm : Eps)); // approach length (estimate)
		const bool bBlend = Parts.bBlend && !bSeam && (bGround || bSoft);
		// A kerb's end has its own upright face, so the ground and the verge there stay down, and a road's flush edge never climbs
		// a kerb at all: a sidewalk's end 5 cm inside an alley's edge pulled that edge up to the walk, 16 cm over half a metre.
		constexpr double KerbCm = 5.0;
		const bool bEdge = Parts.bBlend && Source.Span->Layer == EOsdsTileLayer::Asphalt && Source.Span->Kind == EKind::Side;
		auto StaysDown = [&](const FFace& F, int32 I, double EdgeZ)
		{
			return (bEdge || bBlend) && IsKerb(*F.Span) && EdgeZ > Z + KerbCm && (bEdge || (F.Ends >> I & 1));
		};
		double Best = 0.0, Target = Z;
		FPoint Edge = P;
		const FSpan* Owner = nullptr;
		// The nearest edge decides, and most of these points lie on one: look close by before looking all the way.
		for (double Within : { Eps, 200.0, Reach })
		{
			if (Owner || Best >= Reach * Reach) break;
			Within = FMath::Min(Within, Reach);
			Best = Within * Within;
			Grid.Visit(FBox2d(P, P).ExpandBy(Within), [&](const FFace& F)
			{
				if (bGround && (F.bDeck || (F.Span->bBeyond && !F.Span->bFloor))) return;
				if (Source.Span->bRegion && F.Span->bRegion) return; // one solved surface already
				if (F.Box.ComputeSquaredDistanceToPoint(P) >= Best) return;
				if (!bGround && FMath::Abs(F.Near(P) - Z) >= LevelCm) return;
				for (int32 I = 0; I < 3; ++I)
				{
					const FPoint A = F.XY(I), D = F.XY(I+1) - A;
					const double T = FMath::Clamp(FPoint::DotProduct(P - A, D) / FMath::Max(D.SizeSquared(), Eps * Eps), 0.0, 1.0);
					const double Dist = (P - (A + D * T)).SizeSquared();
					// Its own span, and for a verge a bridge's deck and the next Tile's lap (the ground here does not go up to that),
					// count only where they touch the point.
					if (Dist >= Best || ((F.Span == Source.Span || (bSoft && (F.bDeck || F.Span->bBeyond))) && Dist > Eps * Eps)) continue;
					const double EdgeZ = FMath::Lerp(F.P[I].Z, F.P[(I+1)%3].Z, T);
					if (StaysDown(F, I, EdgeZ)) continue;
					Target = EdgeZ;
					Owner = F.Span;
					Edge = A + D * T;
					Best = Dist;
				}
			});
		}
		if (!Owner) return Z;
		// Between a road's flush edge and a walk that ends close beside it the verge climbs at 1:4 (estimate), not in one wall along
		// the edge. The walk's own back face shows there (ShowsBack).
		double Bank = TNumericLimits<double>::Max();
		if (bBlend && bSoft && IsKerb(*Owner))
		{
			double Near = FMath::Square(100.0);
			Grid.Visit(FBox2d(P, P).ExpandBy(100.0), [&](const FFace& F)
			{
				if (F.bDeck || F.Span->bBeyond || F.Span->Layer != EOsdsTileLayer::Asphalt || F.Span->Kind != EKind::Side) return;
				if (F.Box.ComputeSquaredDistanceToPoint(P) >= Near || FMath::Abs(F.Near(P) - Target) >= LevelCm) return;
				for (int32 I = 0; I < 3; ++I)
				{
					const FPoint A = F.XY(I), D = F.XY(I+1) - A;
					const double T = FMath::Clamp(FPoint::DotProduct(P - A, D) / FMath::Max(D.SizeSquared(), Eps * Eps), 0.0, 1.0);
					const double Dist = (P - (A + D * T)).SizeSquared();
					if (Dist >= Near) continue;
					Near = Dist;
					Bank = FMath::Lerp(F.P[I].Z, F.P[(I+1)%3].Z, T) + 0.25 * FMath::Sqrt(Dist);
				}
			});
		}
		if (Best <= Eps * Eps) return FMath::Min(Target, Bank);
		// On a banked oval's ground every piece is on the oval's one surface already. Held to 8 % beside an edge it
		// stood up to 16 cm off it where the bank rounds off (24 degrees into level over 4 m).
		if (bRoad && Roads.bOneGround && Roads.Ribbons.IsValidIndex(Source.Span->Ribbon) && Roads.Ribbons[Source.Span->Ribbon].bOnOval
			&& Roads.OvalGround(P / 100.0) >= 0) return Z;
		double OvalZ = 0.0, OvalW = 0.0;
		if (bGround && !bSeam && Roads.bOneGround && Roads.OvalApronAt(P / 100.0, OvalZ, OvalW))
		{
			// The ground too: the builder held it under the paving beside it, which would leave a trench along a pit road.
			Z = FMath::Lerp(Z, OvalZ * 100.0, FMath::Min(OvalW, 1.0));
			if (OvalW >= 0.999) return Z;
		}
		const double D = FMath::Sqrt(Best);
		if (bBlend)
		{
			// Every edge up to three times as far as the nearest has a say, less the farther it is. With the nearest alone, two
			// points a hand apart took the heights of two edges: a wall in the open ground halfway between a road and a walk.
			// Ground also looks for paving on its other side. One search serves both.
			const double Near = FMath::Min(3.0 * D, Reach), Far = bGround ? Reach - D : 0.0;
			if (Near > D + 0.1)
			{
				struct FFoot { FPoint Away; double Z, Long; }; // the nearest point of a face that counts here, and its height
				TArray<FFoot, TInlineAllocator<64>> Feet;
				const double Wide = FMath::Max(Near, Far);
				Grid.Visit(FBox2d(P, P).ExpandBy(Wide), [&](const FFace& F)
				{
					if (F.bDeck || F.Box.ComputeSquaredDistanceToPoint(P) >= Wide * Wide) return;
					if (bGround ? F.Span->bBeyond && !F.Span->bFloor
						: F.Span->bBeyond || F.Span == Source.Span || FMath::Abs(F.Near(P) - Z) >= LevelCm) return;
					double Least = Wide * Wide;
					FFoot Foot{ FPoint::ZeroVector, 0.0, -1.0 };
					for (int32 I = 0; I < 3; ++I)
					{
						const FPoint A = F.XY(I), Run = F.XY(I+1) - A;
						const double T = FMath::Clamp(FPoint::DotProduct(P - A, Run) / FMath::Max(Run.SizeSquared(), Eps * Eps), 0.0, 1.0);
						const FPoint Q = P - (A + Run * T);
						if (Q.SizeSquared() >= Least) continue;
						const double H = FMath::Lerp(F.P[I].Z, F.P[(I+1)%3].Z, T);
						if (StaysDown(F, I, H)) continue;
						Least = Q.SizeSquared();
						Foot = { Q, H, FMath::Sqrt(Least) };
					}
					if (Foot.Long >= 0.0) Feet.Add(Foot);
				});
				double Sum = 0.0, Weights = 0.0;
				for (const FFoot& Foot : Feet)
				{
					if (Foot.Long >= Near) continue;
					const double W = FMath::Square(1.0 - FMath::Max(Foot.Long - D, 0.0) / (Near - D));
					Sum += W * Foot.Z;
					Weights += W;
				}
				if (Weights > 0.0) Target = Sum / Weights;
				// Ground with paving on two opposite sides (a median, the gap beside a pit road). The builder lowered it to keep it under
				// the paving; cut out of it, that would be a row of pits. It lies at most 5 % under the edges (estimate: a flush median's
				// own drain). How far it is shut in comes and goes gradually: a yes or no here was a step of up to 18 cm.
				if (bGround && Z < Target)
				{
					// Only paving on the far side of the nearest edge shuts it in. Asked by compass direction alone, a straight road did
					// so by itself (its edge far to the left against its edge far to the right) and filled its own ditch in patches.
					const FPoint Off = (P - Edge) / D;
					double In = 0.0;
					for (const FFoot& Foot : Feet)
					{
						if (Foot.Long >= Far || Foot.Long <= Eps || FMath::Abs(Foot.Z - Target) >= LevelCm) continue;
						const double Room = FMath::Min((Far - Foot.Long) / (0.1 * Reach), 1.0);
						In = FMath::Max(In, Room * FMath::Clamp((-FPoint::DotProduct(Foot.Away, Off) / Foot.Long - 0.4) / 0.2, 0.0, 1.0));
					}
					Z = FMath::Lerp(Z, FMath::Max(Z, Target - 0.05 * D), In);
				}
			}
		}
		else if (bGround && !bSeam && Z < Target)
		{
			// A narrow strip between two paved edges (a median, the gap beside a pit road). The builder lowered the ground
			// there to keep it under the paving; cut out of it, that would be a row of pits. It runs from edge to edge,
			// at most 5 % lower between them (estimate: a flush median's own drain).
			const FPoint Away = P - Edge;
			double Far = FMath::Square(FMath::Max(Reach - D, 0.0)), FarZ = Target;
			bool bStrip = false;
			Grid.Visit(FBox2d(P, P).ExpandBy(FMath::Max(Reach - D, 0.0)), [&](const FFace& F)
			{
				if (F.bDeck || F.Box.ComputeSquaredDistanceToPoint(P) >= Far) return;
				for (int32 I = 0; I < 3; ++I)
				{
					const FPoint A = F.XY(I), Run = F.XY(I+1) - A;
					const double T = FMath::Clamp(FPoint::DotProduct(P - A, Run) / FMath::Max(Run.SizeSquared(), Eps * Eps), 0.0, 1.0);
					const FPoint Q = P - (A + Run * T);
					if (Q.SizeSquared() >= Far || FPoint::DotProduct(Q, Away) >= -0.5 * Q.Size() * D) continue; // the other side only
					Far = Q.SizeSquared();
					FarZ = FMath::Lerp(F.P[I].Z, F.P[(I+1)%3].Z, T);
					bStrip = true;
				}
			});
			if (bStrip && FMath::Abs(FarZ - Target) < LevelCm)
			{
				const double D2 = FMath::Sqrt(Far);
				Z = FMath::Max(Z, FMath::Lerp(Target, FarZ, D / (D + D2)) - 0.05 * FMath::Min(D, D2));
			}
		}
		// A verge fades as the ground beside it does, or the two part again half a metre from a walk.
		const double U = D / (bSoft ? FMath::Max(2.0 * Cell, Reach) : Reach);
		// Allow the existing shoulder's drainage and crown. Limit the residual correction on
		// the first row, fading to the existing profile with zero derivative at the far end.
		const double Rise = D * (bGround || bSoft ? 0.25 : 0.08); // (estimate) 1:4 fill, 8% approach
		return FMath::Min(FMath::Lerp(FMath::Clamp(Z, Target - Rise, Target + Rise), Z, U * U * (3.0 - 2.0 * U)), Bank);
	}

	// A cutter can end halfway along a surviving edge. Insert its samples in order so
	// a crown or bank break between the two ends cannot leave a vertical crack.
	void Stitch(FOsdsTileBuild& B, FGrid& Grid, const FFace& F, bool bBlend)
	{
		// Corner J of Other lies on edge K of F, at another height. Is there an upright face between the two (a kerb's end, or a walk's
		// back beside a flush edge)? Then they are not one edge: joined, the lower one would climb the kerb.
		auto Faced = [&F](int32 K, const FFace& Other, int32 J)
		{
			const bool bKerb = IsKerb(*F.Span);
			if (bKerb == IsKerb(*Other.Span)) return false;
			const FSpan& Low = bKerb ? *Other.Span : *F.Span;
			if (IsFlush(Low)) return true;
			if (Low.Kind != EKind::Terrain) return false;
			if (bKerb) return (F.Ends >> K & 1) != 0;
			const FPoint D = F.XY(K+1) - F.XY(K);
			for (const int32 E : { J, (J + 2) % 3 })
			{
				if ((Other.Ends >> E & 1) && FMath::Abs(Cross(D, Other.XY(E == J ? J + 1 : E) - F.XY(K))) <= 1.e-3 * D.Size()) return true;
			}
			return false;
		};
		struct FKnot { double Along; FVector P; };
		TArray<FKnot, TInlineAllocator<4>> Knots;
		const FBox2d Box = F.Box.ExpandBy(Eps);
		Grid.Visit(Box, [&](const FFace& Other)
		{
			if (&Other == &F || Other.Span->bBeyond) return;
			// The ground is never joined to a deck; pavement only to pavement on its own level.
			const bool bGround = Other.Span->Kind == EKind::Terrain || F.Span->Kind == EKind::Terrain;
			if (bGround && (Other.bDeck || F.bDeck)) return;
			for (int32 J = 0; J < 3; ++J)
			{
				const FVector& P = Other.P[J];
				if (!Box.IsInsideOrOn(FPoint(P))) continue;
				for (int32 K = 0; K < 3; ++K)
				{
					const FPoint D = F.XY(K+1) - F.XY(K), Delta = FPoint(P) - F.XY(K);
					const double L2 = D.SizeSquared();
					if (L2 <= Eps || FMath::Square(Cross(D, Delta)) > Eps * Eps * L2) continue;
					const double T = FPoint::DotProduct(Delta, D) / L2;
					if (T <= 1.e-7 || T >= 1.0 - 1.e-7) continue;
					const double H = FMath::Lerp(F.P[K].Z, F.P[(K+1)%3].Z, T);
					if (FMath::Abs(P.Z - H) < 0.001 || (!bGround && (FMath::Abs(P.Z - H) >= LevelCm || !SameLevel(F, Other)))) continue;
					if (bBlend && FMath::Abs(P.Z - H) > 1.0 && Faced(K, Other, J)) continue;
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

	// A lap's ribbon ends square to its own line where that line crosses a Tile's edge. Where it crosses at a slant, a wedge of
	// this Tile (53 m long at 9 degrees: Kansas's front stretch) is the next Tile's lap, drawn from there. This Tile knew of
	// no lap in it, so its ground, a link's shoulders and a road course's lines lay on the racing surface (2026-12-22).
	constexpr double LapOffM = 1.5;          // a ribbon that ends further than this off the oval's mapped line is not the lap (Daytona's lap: 0.8 m; estimate)
	constexpr double LapMeanOffM = 1.0;      // ... nor one that lies further than this off it on average (estimate)
	constexpr double LapBeyondM = 20.0;      // past the Tile's edge a yielding ribbon and its shoulder reach no further than this (estimate)
	// The ground under it: a floor until the next Tile is there. The next Tile's lap follows the map's line, which leaves the
	// line this Tile goes on by up to 1.14 m within a wedge (Talladega; the cached map of all 22 ovals: 0.15 m on average, and
	// no better when the offset at the end is eased to the curated line). So near its edges the floor is shallow, not a trench,
	// and it goes on LapDriftM past them before it comes up to the ground: no ground at the lap or over it wherever its edge is.
	constexpr double LapDriftM = 1.5;
	constexpr double FloorRiseM = 1.0;       // ... over this (estimate)
	constexpr double FloorMidCm = 30.0;      // under the middle of the lap (estimate)
	constexpr double FloorInCm = 8.0;        // at the bottom edge: the floor's own chords rise 2 cm over the rounded bank (31 degrees, a metre each)
	// At the top edge a lap that lies further out runs up the bank, then level: its chord dips up to 20 cm under the edge there.
	constexpr double FloorOutCm = 25.0;
	constexpr double FloorShelfCm = 3.0;     // where the floor ends outside: the shelf's own depth under the top edge (OsdsTracks)

	/** Which ribbons are the oval's lap itself, and not a link or a road course that shares some of it. */
	TBitArray<> LapRibbons(const FOsdsRoadNetwork& Roads)
	{
		TBitArray<> Out(false, Roads.Ribbons.Num());
		const FOsdsTrackFrame* Frame = Roads.GetOvalFrame();
		if (!Roads.bOneGround || !Frame || !Frame->Track) return Out;
		const double TrackHalf = 0.5 * FMath::Max(Frame->Track->WidthM, 1.0);
		for (int32 R = 0; R < Roads.Ribbons.Num(); ++R)
		{
			const FOsdsRibbon& Ribbon = Roads.Ribbons[R];
			if (!Ribbon.bTrack || Ribbon.bPit || Ribbon.bYieldsToOval || Ribbon.St.Num() < 2) continue;
			auto Off = [&](const FOsdsRibbonStation& St) { return FMath::Abs(OsdsTracks::InFromBottomEdge(*Frame, St.C) + TrackHalf); };
			if (Off(Ribbon.St[0]) > LapOffM || Off(Ribbon.St.Last()) > LapOffM) continue;
			double Sum = 0.0;
			for (const FOsdsRibbonStation& St : Ribbon.St) Sum += Off(St);
			Out[R] = Sum <= LapMeanOffM * Ribbon.St.Num();
		}
		return Out;
	}

	/**
	 * The lap where this Tile does not draw it: on from each of its ends at the Tile's edge, along the oval's line, and beside
	 * the Tile where the line itself never comes in. Lap takes the racing surface, Apron the ApronM inside it (none at 0),
	 * Floor the ground under both and a little past them.
	 */
	void LapBeyond(const FOsdsTileBuild& B, const TBitArray<>& Laps, double ApronM, FOsdsMeshData& Lap, FOsdsMeshData& Apron, FOsdsMeshData& Floor)
	{
		const FOsdsRoadNetwork& Roads = B.Roads;
		const FOsdsTrackFrame* Frame = Roads.GetOvalFrame();
		if (!Roads.bOneGround || !Frame || !Frame->Track) return;
		const int32 N = Frame->Loop.Num() - 1;
		if (N < 3 || Frame->Out.Num() != N || Frame->MappedOut.Num() != N) return;
		const double TrackHalf = 0.5 * FMath::Max(Frame->Track->WidthM, 1.0);
		const FBox2d Square(FPoint::ZeroVector, FPoint(B.TileSizeM, B.TileSizeM));
		const FBox2d Reach = Square.ExpandBy(TrackHalf + LapBeyondM);
		auto Middle = [&](int32 K, double Off) { return Frame->Loop[K] + Frame->Out[K] * (Frame->MappedOut[K] + Off); };
		FOsdsRibbon AsLap; // takes the oval's own height
		AsLap.bTrack = true;
		struct FRow { FPoint In, Out; };
		auto Strip = [&](FOsdsMeshData& M, const FRow& A, const FRow& C)
		{
			int32 Id[4];
			const FPoint P[] = { A.In, A.Out, C.Out, C.In };
			for (int32 I = 0; I < 4; ++I)
			{
				double Z = 0.0, Weight = 0.0;
				if (!Roads.OvalTakeAt(AsLap, P[I], Z, Weight) || Weight < 0.999) return;
				Id[I] = M.Add(FVector(P[I] * 100.0, Z * 100.0), FVector::UpVector, FLinearColor::White);
			}
			M.Quad(Id[0], Id[1], Id[2], Id[3], FVector::UpVector);
		};
		// The floor's cross-section: how far out from the lap's bottom edge, as a part of its width and metres more, and how far under.
		struct FKnee { double Part, M, UnderCm; };
		TArray<FKnee, TInlineAllocator<24>> Knees;
		Knees.Add({ 0.0, -ApronM - LapDriftM - FloorRiseM, 0.0 });
		for (double M = -ApronM - LapDriftM; M < LapDriftM - 0.01; M += 1.0) Knees.Add({ 0.0, M, FloorInCm }); // a metre each: the bank rounds off here
		Knees.Add({ 0.0, LapDriftM, FloorInCm });
		Knees.Add({ 0.0, LapDriftM + FloorRiseM, FloorMidCm });
		Knees.Add({ 0.5, 0.0, FloorMidCm });
		Knees.Add({ 1.0, -LapDriftM - FloorRiseM, FloorMidCm });
		Knees.Add({ 1.0, -LapDriftM, FloorOutCm });
		Knees.Add({ 1.0, 0.0, FloorOutCm });
		Knees.Add({ 1.0, LapDriftM, FloorOutCm });
		Knees.Add({ 1.0, LapDriftM + FloorRiseM, FloorShelfCm });
		auto FloorAt = [&](const FRow& R, const FKnee& Knee, FVector& Out)
		{
			const double Wide = FPoint::Distance(R.In, R.Out);
			if (Wide < 2.0 * (LapDriftM + FloorRiseM) + 0.5) return false; // no room for the section
			const FPoint P = R.In + (R.Out - R.In) * (Knee.Part + Knee.M / Wide);
			double Z = 0.0, Weight = 0.0, TopZ = 0.0, PastM = 0.0, HalfM = 0.0;
			if (!Roads.OvalTakeAt(AsLap, P, Z, Weight) || Weight < 0.999) return false;
			if (Roads.OvalTopEdgeAt(P, TopZ, PastM, HalfM)) Z = FMath::Min(Z, TopZ); // the surface runs on up a metre past its edge, the ground does not
			Out = FVector(P * 100.0, Z * 100.0 - Knee.UnderCm);
			return true;
		};
		auto Lay = [&](const FRow& A, const FRow& C)
		{
			Strip(Lap, A, C);
			for (int32 I = 0; I + 1 < Knees.Num(); ++I)
			{
				FVector P[4];
				if (!FloorAt(A, Knees[I], P[0]) || !FloorAt(A, Knees[I + 1], P[1]) || !FloorAt(C, Knees[I + 1], P[2]) || !FloorAt(C, Knees[I], P[3])) continue;
				int32 Id[4];
				for (int32 J = 0; J < 4; ++J) Id[J] = Floor.Add(P[J], FVector::UpVector, FLinearColor::White);
				Floor.Quad(Id[0], Id[1], Id[2], Id[3], FVector::UpVector);
			}
			if (ApronM <= 0.0) return;
			auto Inside = [ApronM](const FRow& R) { return FRow{ R.In - (R.Out - R.In).GetSafeNormal() * ApronM, R.In }; };
			Strip(Apron, Inside(A), Inside(C));
		};
		auto RowAt = [&](int32 K, double Off, double HalfW)
		{
			const FPoint C = Middle(K, Off);
			return FRow{ C - Frame->Out[K] * HalfW, C + Frame->Out[K] * HalfW };
		};
		// Per vertex of the line: 1 this Tile's own lap is there, 2 laid here.
		TArray<uint8> Held;
		Held.Init(0, N);
		for (int32 K = 0; K < N; ++K)
		{
			const FPoint P = Middle(K, 0.0);
			if (!Reach.IsInside(P)) continue;
			for (TConstSetBitIterator<> It(Laps); It && !Held[K]; ++It)
			{
				const TArray<FOsdsRibbonStation>& St = Roads.Ribbons[It.GetIndex()].St;
				for (int32 I = 0; I + 1 < St.Num() && !Held[K]; ++I)
				{
					const FPoint D = St[I + 1].C - St[I].C;
					const double T = FPoint::DotProduct(P - St[I].C, D) / FMath::Max(D.SizeSquared(), Eps);
					if (T >= 0.0 && T <= 1.0 && FPoint::Distance(P, St[I].C + D * T) <= 2.0 * LapOffM) Held[K] = 1;
				}
			}
		}
		for (TConstSetBitIterator<> It(Laps); It; ++It)
		{
			const FOsdsRibbon& Ribbon = Roads.Ribbons[It.GetIndex()];
			for (int32 End = 0; End < 2; ++End)
			{
				if (!(End == 0 ? Ribbon.bStartOnBoundary : Ribbon.bEndOnBoundary)) continue;
				const FOsdsRibbonStation& St = End == 0 ? Ribbon.St[0] : Ribbon.St.Last();
				const FPoint Onward = End == 0 ? -St.T : St.T;
				double Dist = 0.0;
				FVector2d OutN;
				int32 K = 0;
				if (!Frame->Nearest(St.C, Dist, OutN, nullptr, &K)) continue;
				const double Way = FPoint::DotProduct((Frame->Loop[K + 1] - Frame->Loop[K]).GetSafeNormal(), Onward);
				if (FMath::Abs(Way) < 0.7) continue; // across the lap, not along it
				const int32 Step = Way > 0.0 ? 1 : -1;
				const double Off = -OsdsTracks::InFromBottomEdge(*Frame, St.C) - TrackHalf;
				const FPoint OutW = St.R * (FPoint::DotProduct(St.R, OutN) >= 0.0 ? St.HalfW : -St.HalfW);
				const FPoint From = St.C - Onward * 0.05; // a little under the lap's own end, so no hair of ground is left between
				FRow Prev{ From - OutW, From + OutW };
				int32 At = Step > 0 ? K + 1 : K;
				for (int32 Count = 0; Count < N; ++Count, At += Step)
				{
					At = (At % N + N) % N;
					const FPoint P = Middle(At, Off);
					if (Count < 2 && FPoint::DotProduct(P - St.C, Onward) < 0.5) continue; // beside the end or behind it
					// The line back in this Tile with no lap on it (a hole in the map): nothing says the next Tile draws one.
					if (Held[At] == 1 || Square.ExpandBy(-3.0).IsInside(P)) break;
					const FRow Row = RowAt(At, Off, St.HalfW);
					Lay(Prev, Row);
					Prev = Row;
					if (Held[At] == 2 || !Reach.IsInside(P)) break;
					Held[At] = 2;
				}
			}
		}
		// The line runs past outside the Tile and only the lap's edge comes in.
		for (int32 K = 0; K < N; ++K)
		{
			const int32 K1 = (K + 1) % N;
			const FPoint P = Middle(K, 0.0), Q = Middle(K1, 0.0);
			if (Held[K] || Held[K1] || !Reach.IsInside(P) || !Reach.IsInside(Q) || Square.IsInside(P) || Square.IsInside(Q)) continue;
			Lay(RowAt(K, 0.0, TrackHalf), RowAt(K1, 0.0, TrackHalf));
		}
	}

	struct FWeb
	{
		FOsdsTileBuild& B;
		FVenue Venue;
		FGrid Grid;
		TArray<FFace> GroundCuts;
		TArray<int32> GroundUnder; // the first index of each ground face let down under the next Tile's lap
		TArray<int32> GroundVertices;
		TArray<int32> Original[static_cast<int32>(EOsdsTileLayer::Count)];
		// What a tyre stands on, per face (FOsdsTileBuild::AsphaltSurface, ConcreteSurface): the built faces' types, and
		// the finished faces' in step with the layer's index list. Every cut or meshed face keeps its source face's type.
		// The asphalt's graded verge (FOsdsTileBuild::VergeFaces) goes along as one more bit: its index ranges are for the
		// built faces, and the finished ones lie in another order.
		static constexpr uint8 VergeBit = 0x80;
		static_assert(static_cast<uint8>(EOsdsSurfaceType::Count) <= VergeBit, "a surface type needs the verge's bit");
		struct FTypes { TArray<uint8> Old, New; bool bOn = false; bool bTyped = false; };
		FTypes Types[static_cast<int32>(EOsdsTileLayer::Count)];
		static TArray<uint8>* TypesOf(FOsdsTileBuild& Build, int32 Layer)
		{
			if (Layer == static_cast<int32>(EOsdsTileLayer::Asphalt)) return &Build.AsphaltSurface;
			return Layer == static_cast<int32>(EOsdsTileLayer::Concrete) ? &Build.ConcreteSurface : nullptr;
		}
		/** Take over a layer's types (only a list that matches the faces) and its verge when its faces are taken over. */
		void TakeTypes(int32 Layer)
		{
			TArray<uint8>* From = TypesOf(B, Layer);
			FTypes& T = Types[Layer];
			if (!From || Original[Layer].IsEmpty()) return;
			const bool bVerge = Layer == static_cast<int32>(EOsdsTileLayer::Asphalt) && !B.VergeFaces.IsEmpty();
			T.bTyped = From->Num() * 3 == Original[Layer].Num();
			if (!T.bTyped && !bVerge) return;
			if (T.bTyped) T.Old = MoveTemp(*From);
			else T.Old.Init(0, Original[Layer].Num() / 3);
			if (bVerge)
			{
				for (const FIntPoint& Range : B.VergeFaces)
				{
					for (int32 F = Range.X / 3; F < Range.Y / 3 && F < T.Old.Num(); ++F) T.Old[F] |= VergeBit;
				}
			}
			T.New.Reserve(T.Old.Num());
			T.bOn = true;
		}
		/** The faces added to the layer since the last call are made from this built face (its first index). */
		void Tag(int32 Layer, int32 FirstIndex)
		{
			FTypes& T = Types[Layer];
			if (!T.bOn) return;
			const uint8 Type = T.Old[FirstIndex / 3];
			while (T.New.Num() * 3 < B.Layers[Layer].Indices.Num()) T.New.Add(Type);
		}
		/** Hand the finished faces' types back to the Tile, and the verge as ranges of the finished index list. */
		void GiveTypes(int32 Layer)
		{
			FTypes& T = Types[Layer];
			if (!T.bOn) return;
			if (Layer == static_cast<int32>(EOsdsTileLayer::Asphalt))
			{
				B.VergeFaces.Reset();
				for (int32 F = 0; F < T.New.Num(); ++F)
				{
					if (!(T.New[F] & VergeBit)) continue;
					T.New[F] &= static_cast<uint8>(~VergeBit);
					if (!B.VergeFaces.IsEmpty() && B.VergeFaces.Last().Y == 3 * F) B.VergeFaces.Last().Y += 3;
					else B.VergeFaces.Add(FIntPoint(3 * F, 3 * F + 3));
				}
			}
			if (T.bTyped) *TypesOf(B, Layer) = MoveTemp(T.New);
		}
		FParts Parts;
		bool bRegions = false;
		bool bTracksFirst = false; // the tracks are in the grid before the streets' regions are made
		int32 Cuts = 0;
		explicit FWeb(FOsdsTileBuild& Build, const FParts& InParts) : B(Build), Venue(B), Grid(Build.TileSizeM * 100.0), Parts(InParts) {}

		/** Does this new face lie on or beside a race track's surface (within the 2 m a road eases over)? */
		bool NearTrack(const FFace& Made)
		{
			bool bNear = false;
			Grid.Visit(Made.Box.ExpandBy(200.0), [&](const FFace& F)
			{
				bNear = bNear || (F.Span->bBeyond && SameLevel(Made, F)) || (F.Span->Kind == EKind::Ribbon && B.Roads.Ribbons.IsValidIndex(F.Span->Ribbon) && B.Roads.Ribbons[F.Span->Ribbon].bTrack && SameLevel(Made, F));
			});
			return bNear;
		}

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
				for (int32 Bin = 0; Bin < Grid.Bins.Num(); ++Bin)
				{
					if (Grid.Bins[Bin].IsEmpty()) continue;
					const FIntPoint K(Bin % Grid.Across - 1, Bin / Grid.Across - 1);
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

		/** Is this vertical face (a skirt) inside a resolved region, 5 cm clear on both sides of it? */
		bool InRegion(const FOsdsMeshData& M, const int32* V)
		{
			if (!bRegions) return false;
			FPoint A(M.Positions[V[0]]), C = A;
			for (int32 K = 1; K < 3; ++K) if (FPoint::Distance(A, FPoint(M.Positions[V[K]])) > FPoint::Distance(A, C)) C = FPoint(M.Positions[V[K]]);
			const FPoint D = (C - A).GetSafeNormal();
			if (D.IsNearlyZero()) return false;
			const FPoint Mid = 0.5 * (A + C), N(-D.Y, D.X);
			const double TopZ = FMath::Max3(M.Positions[V[0]].Z, M.Positions[V[1]].Z, M.Positions[V[2]].Z);
			auto Covered = [&](FPoint P)
			{
				bool bIn = false;
				Grid.Visit(FBox2d(P, P), [&](const FFace& F) { bIn |= F.Span->bRegion && F.Weights(P).GetMin() >= -1.e-6 && FMath::Abs(F.Near(P) - TopZ) < LevelCm; });
				return bIn;
			};
			return Covered(Mid + N * 5.0) && Covered(Mid - N * 5.0);
		}

		/** Does this part of a walk's back skirt stand over a road's flush edge or its verge? Elsewhere the ground comes up to the walk. */
		bool ShowsBack(const FOsdsMeshData& M, const FSpan& S, const int32* V)
		{
			if (!Parts.bBlend || S.Layer != EOsdsTileLayer::Concrete || S.Columns != 2) return false;
			const int32 Row = (FMath::Min3(V[0], V[1], V[2]) - S.FirstVertex) / 2;
			if (Row < 0 || Row + 1 >= S.Rows) return false;
			const FVector A = M.Positions[S.FirstVertex + 2 * Row], C = M.Positions[S.FirstVertex + 2 * Row + 2];
			const FPoint Out = (FPoint(M.Positions[S.FirstVertex + 2 * Row + 1]) - FPoint(A)).GetSafeNormal(); // the foot is 2 cm further out
			FBox2d Box(ForceInit);
			Box += FPoint(A); Box += FPoint(C);
			bool bShows = false;
			Grid.Visit(Box.ExpandBy(1.5), [&](const FFace& F)
			{
				if (bShows || F.bDeck || F.Span->bBeyond || !IsFlush(*F.Span)) return;
				for (const double T : { 0.02, 0.25, 0.5, 0.75, 0.98 })
				{
					const FVector Top = FMath::Lerp(A, C, T);
					const FPoint P = FPoint(Top) + Out;
					if (F.Weights(P).GetMin() < -1.e-6) continue;
					const double Under = Top.Z - F.Near(P);
					bShows |= Under > 1.0 && Under < LevelCm;
				}
			});
			return bShows;
		}

		/** Which edges of a kerb's face are its strip's end. A built face knows by its rows, a cut one by the built face's edges. */
		static uint8 EndsOf(const FSpan& S, const int32* V)
		{
			uint8 Ends = 0;
			if (!IsKerb(S) || S.Columns <= 0 || S.Rows < 2) return Ends;
			for (int32 K = 0; K < 3; ++K)
			{
				const int32 Row = (V[K] - S.FirstVertex) / S.Columns;
				if (Row == (V[(K+1) % 3] - S.FirstVertex) / S.Columns && (Row == 0 || Row == S.Rows - 1)) Ends |= uint8(1 << K);
			}
			return Ends;
		}
		static uint8 EndsOf(const FFace& Made, const FFace& Source)
		{
			uint8 Ends = 0;
			for (int32 K = 0; Source.Ends && K < 3; ++K)
			{
				if (!(Source.Ends >> K & 1)) continue;
				const FPoint A = Source.XY(K), D = Source.XY(K+1) - A;
				const double Tol = 1.e-3 * D.Size();
				for (int32 I = 0; I < 3; ++I)
				{
					if (FMath::Abs(Cross(D, Made.XY(I) - A)) <= Tol && FMath::Abs(Cross(D, Made.XY(I+1) - A)) <= Tol) Ends |= uint8(1 << I);
				}
			}
			return Ends;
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
				// A skirt inside a resolved region (a ribbon's end at a junction) would stand through it.
				if (InRegion(M, V)) return;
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
						if (F.bDeck || F.Span->bFloor || F.Weights(Mid).GetMin() < -1.e-7) return;
						Incident += F.Span->Ribbon == S.Ribbon && (F.Span->Kind == EKind::Junction || F.Span->Kind == EKind::Ribbon) ? 1 : 2;
					});
					bOpenEnd = Incident == 1;
				}
				if (bDeck || bOpenEnd || ShowsBack(M, S, V)) M.Indices.Append(V, 3);
				return;
			}

			FFace Source(M, V, S, bDeck);
			Source.Ends = EndsOf(S, V);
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
			TArray<const FFace*, TInlineAllocator<8>> Floors; // ground under the next Tile's lap goes down to these
			if (!bPaint) Pieces.Add(Triangle);
			bool bNear = bGround; // Ground already culled the distant cells
			const double Cell = B.TileSizeM * 100.0 / FMath::Max(1, B.TerrainN);
			const double Margin = S.Kind == EKind::Ribbon || S.Kind == EKind::Junction ? 200.0 : Eps;
			bool bTouch = false;
			Grid.Visit(Source.Box.ExpandBy(Margin), [&](const FFace& F)
			{
				if (bGround && F.Span->bBeyond)
				{
					if (F.Span->bFloor && F.Box.Intersect(Source.Box)) Floors.Add(&F);
					return;
				}
				if (bGround && F.bDeck) return;
				if ((bPaint || bNear || F.Span == &S) && !F.Box.Intersect(Source.Box)) return; // it can change nothing here
				if (!bGround && !SameLevel(Source, F)) return; // a road over a road: both stay, with their own paint
				if (bPaint)
				{
					if ((F.Span->Kind != EKind::Ribbon && !F.Span->bRegion) || F.Span->Ribbon != S.Ribbon || !F.Box.Intersect(Source.Box) || !Overlaps(Triangle, F)) return;
					const int32 Before = Pieces.Num();
					Cut(Triangle, F, Pieces, true);
					if (Pieces.Num() != Before) Painted.Add(&F);
					return;
				}
				if (Pieces.IsEmpty()) return;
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
			// What this Tile's own paving left. In no grid; the ground beside it ends at the floor's edge, at the floor's height.
			for (const FFace* Floor : Floors)
			{
				for (int32 I = Pieces.Num() - 1; I >= 0; --I)
				{
					if (!Overlaps(Pieces[I], *Floor)) continue;
					FPoly Piece = MoveTemp(Pieces[I]);
					Pieces.RemoveAtSwap(I, 1, EAllowShrinking::No);
					FPieces Under;
					Cut(Piece, *Floor, Under, true);
					Cut(MoveTemp(Piece), *Floor, Pieces, false);
					bTouch = true;
					++Cuts;
					for (const FPoly& Poly : Under)
					{
						TArray<int32, TInlineAllocator<8>> Ring;
						for (FPoint Q : Poly) Ring.Add(Vertex(M, Source, V, FVector(Q, Floor->Height(Q))));
						for (int32 J = 2; J < Ring.Num(); ++J)
						{
							const int32 Face[] = { Ring[0], Ring[J-1], Ring[J] };
							if (FFace(M, Face, S, bDeck).Area2() >= -Eps) continue;
							GroundUnder.Add(M.Indices.Num());
							M.Indices.Append(Face, 3);
						}
					}
				}
			}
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
				bool bMoved = false; // a verge's piece that is no longer where the builder laid it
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
						: JoinHeight(Grid, B.Roads, Source, Q, Cell, B.TileSizeM * 100.0, Parts);
					bMoved |= FMath::Abs(Z - Source.Height(Q)) > 1.0 && VergeMoves(B.Roads, Source, Q, Parts.bVerge);
					const int32 Id = Vertex(M, Source, V, FVector(Q, Z));
					if (OriginalId != INDEX_NONE) GroundVertices[OriginalId] = Id;
					Ring.Add(Id);
				}
				++PieceIndex;
				for (int32 J = 2; J < Ring.Num(); ++J)
				{
					const int32 Face[] = { Ring[0], Ring[J-1], Ring[J] };
					FFace Made(M, Face, S, bDeck);
					Made.Ends = EndsOf(Made, Source);
					if (Made.Area2() >= -Eps) continue;
					M.Indices.Append(Face, 3);
					if (!bGround && !bPaint) Grid.Add(Made);
					// Grass asks TerrainHeightAt, which knows the ground from before the cut here: a tuft on a verge that
					// rose to a sidewalk would stand buried under it.
					if (bMoved) B.PlantedTops.Add(Made.P[0] * 0.01, Made.P[1] * 0.01, Made.P[2] * 0.01);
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
	// ------------------------------------------------------------------ resolved paved regions

	struct FRegionStats { int32 Regions = 0, Faces = 0, Failed = 0, Members = 0; double ClosedM2 = 0.0, MaxMoveCm = 0.0; };

	double TriGap(const FFace& A, const FFace& C)
	{
		// Overlap: a vertex of one inside the other, or two edges crossing.
		for (int32 K = 0; K < 3; ++K)
		{
			if (A.Weights(C.XY(K)).GetMin() >= 0.0 || C.Weights(A.XY(K)).GetMin() >= 0.0) return 0.0;
		}
		double Best = TNumericLimits<double>::Max();
		for (int32 I = 0; I < 3; ++I)
		for (int32 J = 0; J < 3; ++J)
		{
			const FPoint P = A.XY(I), Q = A.XY(I + 1), R = C.XY(J), T = C.XY(J + 1);
			const double D1 = Cross(Q - P, R - P), D2 = Cross(Q - P, T - P), D3 = Cross(T - R, P - R), D4 = Cross(T - R, Q - R);
			if (((D1 > 0) != (D2 > 0)) && ((D3 > 0) != (D4 > 0))) return 0.0;
			auto Seg = [](FPoint X, FPoint U, FPoint W)
			{
				const FPoint D = W - U;
				const double S = FMath::Clamp(FPoint::DotProduct(X - U, D) / FMath::Max(D.SizeSquared(), 1.e-12), 0.0, 1.0);
				return FPoint::Distance(X, U + D * S);
			};
			Best = FMath::Min(Best, FMath::Min(Seg(P, R, T), Seg(R, P, Q)));
		}
		return Best;
	}

	/**
	 * Where carriageways meet on one level (a junction, a merge, two ways joined at a bend, a turnaround
	 * pad on its street), the pieces become one paved mesh (OsdsPaveRegion): the cells of each ribbon
	 * within GapCm of another piece, plus enough approach to take up the step between them gently, and
	 * every junction fill they touch.
	 * The region keeps each approach's row where it meets the plain strip, vertex for vertex.
	 */
	void Regions(FWeb& Web, FInputs& Inputs, const FRules& Rules, TIndirectArray<FSpan>& Made, FRegionStats& Stats)
	{
		FOsdsTileBuild& B = Web.B;
		FOsdsMeshData& M = B.Layer(EOsdsTileLayer::Asphalt);
		TArray<int32>& Original = Web.Original[static_cast<int32>(EOsdsTileLayer::Asphalt)];
		if (Original.IsEmpty()) return;
		constexpr double GapCm = 100.0;    // pieces this near are one surface (estimate)
		// A step between two pieces eases out at paved_joins max_rollover_pct on the one that yields
		// (transitions.json), over 2 m at least; the region reaches twice that along each approach, 3 to 30 m (estimate).
		const double EaseSlope = 0.01 * OsdsTransitions::PavedJoins().MaxRolloverPct;
		auto BlendFor = [EaseSlope](double StepCm) { return FMath::Max(200.0, StepCm / EaseSlope); };
		auto ExtendFor = [&BlendFor](double StepCm) { return FMath::Clamp(2.0 * BlendFor(StepCm) - 100.0, 300.0, 3000.0); };
		const float LimitM = CVarLimit.GetValueOnAnyThread();
		const int64 LimitWork = LimitM > 0.f ? FMath::Max<int64>(1, static_cast<int64>(LimitM * 1.e6)) : 0;

		struct FElem { int32 Span; int32 Cell; TArray<int32> Slots; TArray<FFace> Faces; FBox2d Box = FBox2d(ForceInit); double StepCm = 0.0; bool bInv = false; };
		TArray<FElem> Elems;
		TMap<FIntPoint, int32> ByCell;
		for (int32 SI = 0; SI < Inputs.Spans.Num(); ++SI)
		{
			const FSpan& S = Inputs.Spans[SI];
			if (S.Layer != EOsdsTileLayer::Asphalt) continue;
			const bool bRibbon = S.Kind == EKind::Ribbon && B.Roads.Ribbons.IsValidIndex(S.Ribbon) && !B.Roads.Ribbons[S.Ribbon].bTrack && S.Columns > 0;
			if (!bRibbon && S.Kind != EKind::Junction) continue;
			for (int32 I = S.Begin; I < S.End; I += 3)
			{
				if (Original[I] == INDEX_NONE) continue;
				const int32* V = &Original[I];
				const FFace F(M, V, S, false);
				if (F.Area2() >= -Eps) continue;
				int32 Cell = 0;
				if (bRibbon)
				{
					Cell = (FMath::Min3(V[0], V[1], V[2]) - S.FirstVertex) / S.Columns;
					auto DeckRow = [&](int32 R) { return S.DeckRows.IsValidIndex(R) && S.DeckRows[R]; };
					if (DeckRow(Cell) || DeckRow(Cell + 1)) continue; // a deck is another level
				}
				const int32* Found = ByCell.Find(FIntPoint(SI, Cell));
				const int32 Id = Found ? *Found : Elems.AddDefaulted();
				if (!Found) { ByCell.Add(FIntPoint(SI, Cell), Id); Elems[Id].Span = SI; Elems[Id].Cell = Cell; }
				FElem& E = Elems[Id];
				E.Slots.Add(I);
				E.Faces.Add(F);
				E.Box += F.Box;
			}
		}
		if (Elems.IsEmpty()) return;

		// Which pieces meet: another ribbon or a junction fill within GapCm, on the same level.
		TArray<int32> Parent;
		Parent.SetNum(Elems.Num());
		for (int32 I = 0; I < Parent.Num(); ++I) Parent[I] = I;
		auto Find = [&](int32 I) { while (Parent[I] != I) { Parent[I] = Parent[Parent[I]]; I = Parent[I]; } return I; };
		auto Join = [&](int32 A, int32 C) { A = Find(A); C = Find(C); if (A != C) Parent[FMath::Max(A, C)] = FMath::Min(A, C); };
		TMap<FIntPoint, TArray<int32>> Bins;
		constexpr double BinCm = 1000.0;
		auto BinOf = [](FPoint P) { return FIntPoint(FMath::FloorToInt(P.X / BinCm), FMath::FloorToInt(P.Y / BinCm)); };
		for (int32 I = 0; I < Elems.Num(); ++I)
		{
			const FIntPoint A = BinOf(Elems[I].Box.Min), C = BinOf(Elems[I].Box.Max);
			for (int32 Y = A.Y; Y <= C.Y; ++Y) for (int32 X = A.X; X <= C.X; ++X) Bins.FindOrAdd(FIntPoint(X, Y)).Add(I);
		}
		TSet<FIntPoint> Tested;
		for (int32 I = 0; I < Elems.Num(); ++I)
		{
			const FElem& E = Elems[I];
			const FSpan& SE = Inputs.Spans[E.Span];
			const FBox2d Box = E.Box.ExpandBy(GapCm);
			const FIntPoint A = BinOf(Box.Min), C = BinOf(Box.Max);
			for (int32 Y = A.Y; Y <= C.Y; ++Y)
			for (int32 X = A.X; X <= C.X; ++X)
			{
				const TArray<int32>* List = Bins.Find(FIntPoint(X, Y));
				if (!List) continue;
				for (int32 J : *List)
				{
					if (J <= I) continue;
					const FElem& O = Elems[J];
					const FSpan& SO = Inputs.Spans[O.Span];
					if (O.Span == E.Span || (SE.Kind == EKind::Ribbon && SO.Kind == EKind::Ribbon && SE.Ribbon == SO.Ribbon)) continue;
					if (!Box.Intersect(O.Box) || Tested.Contains(FIntPoint(I, J))) continue;
					Tested.Add(FIntPoint(I, J));
					bool bMeet = false;
					double StepCm = 0.0;
					for (const FFace& F : E.Faces)
					{
						for (const FFace& G : O.Faces)
						{
							if (!F.Box.ExpandBy(GapCm).Intersect(G.Box)) continue;
							const double Step = Apart(F, G);
							if (Step >= LevelCm || (bMeet && Step <= StepCm) || TriGap(F, G) > GapCm) continue;
							bMeet = true;
							StepCm = FMath::Max(StepCm, Step);
						}
					}
					if (!bMeet) continue;
					Elems[I].StepCm = FMath::Max(Elems[I].StepCm, StepCm);
					Elems[J].StepCm = FMath::Max(Elems[J].StepCm, StepCm);
					Elems[I].bInv = Elems[J].bInv = true;
					Join(I, J);
				}
			}
		}

		// Each approach takes a stretch more, so the region has room to bend the lower surface to the higher.
		TMap<int32, TArray<int32>> Cells; // span -> elements by cell
		for (int32 I = 0; I < Elems.Num(); ++I) if (Inputs.Spans[Elems[I].Span].Kind == EKind::Ribbon) Cells.FindOrAdd(Elems[I].Span).Add(I);
		TMap<int32, TBitArray<>> HardRows;
		for (TPair<int32, TArray<int32>>& Pair : Cells)
		{
			const FSpan& S = Inputs.Spans[Pair.Key];
			TArray<int32> At;
			At.Init(INDEX_NONE, FMath::Max(S.Rows - 1, 0));
			for (int32 I : Pair.Value) if (At.IsValidIndex(Elems[I].Cell)) At[Elems[I].Cell] = I;
			auto Centre = [&](int32 Row) { return FPoint(M.Positions[S.FirstVertex + S.Columns * Row + S.Columns / 2]); };
			TBitArray<> Seed(false, At.Num());
			for (int32 C = 0; C < At.Num(); ++C) Seed[C] = At[C] != INDEX_NONE && Elems[At[C]].bInv;
			for (int32 C = 0; C < At.Num(); ++C)
			{
				if (!Seed[C]) continue;
				const double ExtendCm = ExtendFor(Elems[At[C]].StepCm);
				for (int32 Dir : { -1, 1 })
				{
					double Run = 0.0;
					for (int32 K = C + Dir; At.IsValidIndex(K) && At[K] != INDEX_NONE && Run < ExtendCm; K += Dir)
					{
						Run += FPoint::Distance(Centre(K), Centre(K + 1));
						Elems[At[K]].bInv = true;
					}
				}
			}
			for (int32 C = 0; C + 1 < At.Num(); ++C)
			{
				if (At[C] != INDEX_NONE && At[C + 1] != INDEX_NONE && Elems[At[C]].bInv && Elems[At[C + 1]].bInv) Join(At[C], At[C + 1]);
			}
			// A row between a region cell and a cell outside it (or none: a deck, an end) is shared: it keeps its height.
			TBitArray<>& Hard = HardRows.Add(Pair.Key, TBitArray<>(false, S.Rows));
			for (int32 R = 1; R + 1 < S.Rows; ++R)
			{
				const bool bL = At.IsValidIndex(R - 1) && At[R - 1] != INDEX_NONE && Elems[At[R - 1]].bInv;
				const bool bR = At.IsValidIndex(R) && At[R] != INDEX_NONE && Elems[At[R]].bInv;
				Hard[R] = bL != bR;
			}
			// A ribbon's end row at or past the Tile's edge is the seam contract with the neighbour: it stays.
			const double SideCm = B.TileSizeM * 100.0;
			for (const int32 R : { 0, S.Rows - 1 })
			{
				if (R < 0 || R >= S.Rows) continue;
				const FPoint C = Centre(R);
				if (FMath::Min(C.X, C.Y) < 100.0 || FMath::Max(C.X, C.Y) > SideCm - 100.0) Hard[R] = true;
			}
		}

		// One mesh per connected region.
		TMap<int32, TArray<int32>> Groups;
		for (int32 I = 0; I < Elems.Num(); ++I) if (Elems[I].bInv) Groups.FindOrAdd(Find(I)).Add(I);
		TMap<FIntVector, double> Moves;
		TMap<int32, FSpan*> SpanFor;
		auto OwnerSpan = [&](int32 Owner) -> const FSpan&
		{
			if (FSpan** Found = SpanFor.Find(Owner)) return **Found;
			FSpan* S = new FSpan{ EOsdsTileLayer::Asphalt, 0, 0, EKind::Junction, Owner };
			S->bRegion = true;
			Made.Add(S);
			SpanFor.Add(Owner, S);
			return *S;
		};
		for (TPair<int32, TArray<int32>>& Group : Groups)
		{
			TArray<int32>& Members = Group.Value;
			Members.Sort([&](int32 A, int32 C) { return Elems[A].Span != Elems[C].Span ? Elems[A].Span < Elems[C].Span : Elems[A].Cell < Elems[C].Cell; });
			OsdsPaveRegion::FIn In;
			In.GapCm = GapCm;
			In.SideCm = B.TileSizeM * 100.0;
			In.LimitWork = LimitWork;
			// Refused, the pieces keep their steps (45 cm at the worst, Miami Beach): a short 30 % (estimate) is better to drive on than a wall.
			In.MaxBend = 0.30;
			double StepCm = 0.0;
			for (int32 Id : Members) StepCm = FMath::Max(StepCm, Elems[Id].StepCm);
			In.BlendCm = BlendFor(StepCm);
			TArray<int32> TriSlot; // per member face: its first index in the built layer
			TArray<int32> PointMesh;
			TMap<int32, int32> PointOf;
			TArray<FIntVector> TriV;
			for (int32 Id : Members)
			{
				const FElem& E = Elems[Id];
				const FSpan& S = Inputs.Spans[E.Span];
				const int32 Score = Rules.Score(S, B.Roads);
				const TBitArray<>* Hard = HardRows.Find(E.Span);
				for (int32 Slot : E.Slots)
				{
					OsdsPaveRegion::FTri& T = In.Tris.AddDefaulted_GetRef();
					T.Owner = S.Kind == EKind::Ribbon ? S.Ribbon : INDEX_NONE;
					T.Score = Score;
					T.Piece = E.Span;
					TriSlot.Add(Slot);
					FIntVector V;
					for (int32 K = 0; K < 3; ++K)
					{
						const int32 Vi = Original[Slot + K];
						V[K] = Vi;
						T.P[K] = M.Positions[Vi];
						if (!PointOf.Contains(Vi))
						{
							PointOf.Add(Vi, In.Points.Num());
							In.Points.Add(M.Positions[Vi]);
							PointMesh.Add(Vi);
							const int32 Row = S.Columns > 0 ? (Vi - S.FirstVertex) / S.Columns : INDEX_NONE;
							In.Hard.Add(Hard && Hard->IsValidIndex(Row) && (*Hard)[Row]);
						}
					}
					TriV.Add(V);
				}
			}
			OsdsPaveRegion::FOut Out;
			if (!OsdsPaveRegion::Build(In, Out))
			{
				// The pieces stay as they were built. Never silent: the log says where to look.
				++Stats.Failed;
				FBox2d Box(ForceInit);
				for (int32 Id : Members) Box += Elems[Id].Box;
				const FString& Line = B.SeamWebFailures.Add_GetRef(FString::Printf(TEXT("%s (step %.0f cm, bend %.0f %%), %d pieces at %s"),
					Out.Fail ? Out.Fail : TEXT("could not be meshed"), StepCm, Out.WorstBend * 100.0, Members.Num(), *Place(B, Box.GetCenter())));
				UE_LOG(LogTemp, Warning, TEXT("SeamWeb Tile %d_%d: a paved region keeps its old pieces: %s"), B.Tile.X, B.Tile.Y, *Line);
				continue;
			}
			++Stats.Regions;
			Stats.Members += Members.Num();
			Stats.Faces += Out.Faces.Num();
			Stats.ClosedM2 += Out.ClosedCm2 * 1.e-4;
			Stats.MaxMoveCm = FMath::Max(Stats.MaxMoveCm, Out.MaxMoveCm);
			// The vertices: an original point keeps its index (a shared row stays shared), the rest are new,
			// their channels from the member face they lie in.
			TArray<int32> Index;
			Index.SetNum(Out.Verts.Num());
			for (int32 I = 0; I < Out.Verts.Num(); ++I)
			{
				const int32 Pt = Out.Point[I];
				if (Pt != INDEX_NONE)
				{
					FVector& P = M.Positions[PointMesh[Pt]];
					if (!FMath::IsNearlyEqual(P.Z, Out.Verts[I].Z, 0.01)) Moves.Add(Key(P), Out.Verts[I].Z);
					P.Z = Out.Verts[I].Z;
					Index[I] = PointMesh[Pt];
					continue;
				}
				const OsdsPaveRegion::FTri& T = In.Tris[Out.From[I]];
				const FIntVector& V = TriV[Out.From[I]];
				const FPoint Q(Out.Verts[I]);
				const FPoint A(T.P[0]), Bv(T.P[1]), C(T.P[2]);
				const double D = Cross(Bv - A, C - A);
				FVector W = FMath::Abs(D) > 1.e-9 ? FVector(0.0, Cross(Q - A, C - A) / D, Cross(Bv - A, Q - A) / D) : FVector(0.0, 0.0, 0.0);
				W.X = 1.0 - W.Y - W.Z;
				W = FVector(FMath::Max(W.X, 0.0), FMath::Max(W.Y, 0.0), FMath::Max(W.Z, 0.0));
				W /= FMath::Max(W.X + W.Y + W.Z, 1.e-9);
				auto UV = [&](TArray<FVector2D>& Channel)
				{
					if (Channel.IsEmpty()) return;
					Channel.Add(Channel[V.X] * W.X + Channel[V.Y] * W.Y + Channel[V.Z] * W.Z);
				};
				UV(M.UV0); UV(M.UV1); UV(M.UV2);
				const FLinearColor Color = M.Colors[V.X] * float(W.X) + M.Colors[V.Y] * float(W.Y) + M.Colors[V.Z] * float(W.Z);
				Index[I] = M.Add(Out.Verts[I], FVector::UpVector, Color);
			}
			// Normals from the solved surface, except on the shared rows (the strip's own normals there).
			TArray<FVector> Normal;
			Normal.Init(FVector::ZeroVector, Out.Verts.Num());
			for (const FIntVector& F : Out.Faces)
			{
				const FVector N = FVector::CrossProduct(Out.Verts[F.Z] - Out.Verts[F.X], Out.Verts[F.Y] - Out.Verts[F.X]);
				Normal[F.X] += N; Normal[F.Y] += N; Normal[F.Z] += N;
			}
			for (int32 I = 0; I < Out.Verts.Num(); ++I)
			{
				const int32 Pt = Out.Point[I];
				if (Pt != INDEX_NONE && In.Hard[Pt]) continue;
				const FVector N = Normal[I].GetSafeNormal();
				if (N.Z > 0.0) M.Normals[Index[I]] = N;
			}
			for (int32 F = 0; F < Out.Faces.Num(); ++F)
			{
				const int32 Face[] = { Index[Out.Faces[F].X], Index[Out.Faces[F].Y], Index[Out.Faces[F].Z] };
				const FFace Made_(M, Face, OwnerSpan(Out.FaceOwner[F]), false);
				// A race track laid before this keeps its ground: the street's mesh is cut at its edge like any other piece.
				if (Web.bTracksFirst && Web.NearTrack(Made_)) Web.Resolve(*Made_.Span, Face);
				else
				{
					M.Indices.Append(Face, 3);
					Web.Grid.Add(Made_);
				}
				Web.Tag(static_cast<int32>(EOsdsTileLayer::Asphalt), TriSlot[Out.FaceFrom[F]]);
			}
			for (const FVector& P : Out.Verts) B.CarriagewayPoints.Add(P);
			for (int32 Id : Members) for (int32 Slot : Elems[Id].Slots) Original[Slot] = INDEX_NONE;
		}
		// The curbs, walks and shoulders along a region's edge follow its heights.
		if (!Moves.IsEmpty())
		{
			for (EOsdsTileLayer L : { EOsdsTileLayer::Asphalt, EOsdsTileLayer::Concrete, EOsdsTileLayer::Props })
			{
				for (FVector& P : B.Layer(L).Positions)
				{
					if (const double* Z = Moves.Find(Key(P))) P.Z = *Z;
				}
			}
		}
		Web.bRegions = Stats.Regions > 0;
	}
}

bool Enabled()
{
	return CVarWeb.GetValueOnAnyThread() != 0;
}

bool TracksOn()
{
	return Enabled() && CVarTracks.GetValueOnAnyThread() != 0 && CVarPave.GetValueOnAnyThread() != 0 && CVarGround.GetValueOnAnyThread() != 0;
}

FString Place(const FOsdsTileBuild& B, const FVector2d& P)
{
	const double Side = FMath::Max(B.TileSizeM, 1.0) * 100.0;
	double Lon = 0.0, Lat = 0.0;
	OsdsGeo::TileToLonLat(FVector2d(B.Tile.X + P.X / Side, B.Tile.Y + P.Y / Side), Lon, Lat);
	// The roads whose edge is within 5 m, measured to the line between stations, each named once.
	TArray<FString> Names;
	for (const FOsdsRibbon& R : B.Roads.Ribbons)
	{
		bool bNear = false;
		for (int32 I = 0; I < R.St.Num() && !bNear; ++I)
		{
			const FOsdsRibbonStation& A = R.St[I];
			const FOsdsRibbonStation& C = R.St[FMath::Min(I + 1, R.St.Num() - 1)];
			const FPoint D = C.C - A.C, Q = P / 100.0 - A.C;
			const double T = D.SizeSquared() > 1.e-9 ? FMath::Clamp(FPoint::DotProduct(Q, D) / D.SizeSquared(), 0.0, 1.0) : 0.0;
			bNear = FPoint::Distance(Q, D * T) < FMath::Lerp(A.HalfW, C.HalfW, T) + 5.0;
		}
		if (bNear) Names.AddUnique(!R.Name.IsEmpty() ? R.Name : (!R.Ref.IsEmpty() ? R.Ref : TEXT("unnamed ") + R.Class));
	}
	if (Names.Num() > 4) Names.SetNum(4);
	return FString::Printf(TEXT("%.6f, %.6f (%s)"), Lat, Lon, Names.IsEmpty() ? TEXT("no road near") : *FString::Join(Names, TEXT(" / ")));
}

FString FAudit::ToString() const
{
	auto At = [](const FString& Where) { return Where.IsEmpty() ? FString() : TEXT(" [") + Where + TEXT("]"); };
	return FString::Printf(TEXT("overlap %.2f m2%s, holes %d of %d%s, steps %d (worst %.1f cm)%s, stray paint %.2f m2%s, regions %d, failed %d"),
		OverlapM2, *At(OverlapAt), Holes, Samples, *At(HoleAt), Steps, WorstStepCm, *At(StepAt), PaintOffM2, *At(PaintAt), Regions, Failed);
}

FAudit Audit(const FOsdsTileBuild& B)
{
	FAudit R;
	R.Regions = B.SeamWebRegions;
	R.Failed = B.SeamWebFailures.Num();
	const FSpan Any{ EOsdsTileLayer::Asphalt, 0, 0, EKind::Side };
	const FOsdsMeshData& Road = B.Layer(EOsdsTileLayer::Asphalt);
	// Upward faces only; Offset is the face's place in the layer.
	auto Gather = [&Any](FGrid& Grid, const FOsdsMeshData& M)
	{
		for (int32 I = 0; I + 2 < M.Indices.Num(); I += 3)
		{
			FFace F(M, &M.Indices[I], Any, false);
			F.Offset = I;
			if (F.Area2() < -1.e-3) Grid.Add(F);
		}
	};
	FGrid Roads(B.TileSizeM * 100.0), Paved(B.TileSizeM * 100.0);
	Gather(Roads, Road);
	Gather(Paved, Road);
	Gather(Paved, B.Layer(EOsdsTileLayer::Concrete));

	double WorstCm2 = 0.0, TotalCm2 = 0.0;
	FPoint WorstP = FPoint::ZeroVector;
	for (int32 I = 0; I < Roads.Faces.Num(); ++I)
	{
		const FFace& F = Roads.Faces[I];
		const FPoly Triangle{ F.XY(0), F.XY(1), F.XY(2) };
		Roads.Visit(F.Box, [&](const FFace& G)
		{
			if (G.Offset <= F.Offset || !Overlaps(Triangle, G)) return;
			FPieces Common;
			Cut(Triangle, G, Common, true);
			for (const FPoly& Poly : Common)
			{
				double Twice = 0.0;
				FPoint Mid = FPoint::ZeroVector;
				for (int32 K = 0; K < Poly.Num(); ++K) { Twice += Cross(Poly[K], Poly[(K + 1) % Poly.Num()]); Mid += Poly[K] / Poly.Num(); }
				if (FMath::Abs(F.Height(Mid) - G.Height(Mid)) >= LevelCm) continue;
				const double Cm2 = 0.5 * FMath::Abs(Twice);
				TotalCm2 += Cm2;
				if (Cm2 > WorstCm2) { WorstCm2 = Cm2; WorstP = Mid; }
			}
		});
	}
	R.OverlapM2 = TotalCm2 * 1.e-4;
	if (R.OverlapM2 > 0.01) R.OverlapAt = Place(B, WorstP);

	const double Side = B.TileSizeM * 100.0;
	for (const FOsdsRibbon& Ribbon : B.Roads.Ribbons)
	{
		for (int32 I = 0; I + 1 < Ribbon.St.Num(); ++I)
		{
			const FOsdsRibbonStation& A = Ribbon.St[I];
			const FOsdsRibbonStation& C = Ribbon.St[I + 1];
			const int32 Count = FMath::Max(1, FMath::CeilToInt(C.S - A.S));
			for (int32 K = 0; K < Count; ++K)
			{
				const double T = (K + 0.5) / Count;
				for (const double Across : { -0.9, -0.5, 0.0, 0.5, 0.9 })
				{
					const double La = Across * A.HalfW, Lc = Across * C.HalfW;
					const FPoint P = FMath::Lerp(A.C + A.R * La, C.C + C.R * Lc, T) * 100.0;
					if (FMath::Min(P.X, P.Y) < 25.0 || FMath::Max(P.X, P.Y) > Side - 25.0) continue;
					const double Z = FMath::Lerp(A.Height(La), C.Height(Lc), T) * 100.0;
					bool bFound = false;
					Roads.Visit(FBox2d(P, P), [&](const FFace& F)
					{
						bFound = bFound || (F.Weights(P).GetMin() >= -1.e-6 && FMath::Abs(F.Height(P) - Z) < LevelCm);
					});
					++R.Samples;
					if (!bFound && R.Holes++ == 0) R.HoleAt = Place(B, P);
				}
			}
		}
	}

	const TArray<FOsdsRoadStep> Steps = OsdsRoadCheck::FindSteps(B);
	R.Steps = Steps.Num();
	if (Steps.Num()) { R.WorstStepCm = Steps[0].JumpCm; R.StepAt = Place(B, Steps[0].PositionM * 100.0); }

	// Markings float, lie buried or lie on grass when no pavement is close under them. A lot's lines lie on the
	// ground's own paving (the mask's paved channel).
	const FOsdsMeshData& Paint = B.Layer(EOsdsTileLayer::Paint);
	constexpr int32 N = OsdsGroundMask::Size;
	double StrayCm2 = 0.0, WorstStray = 0.0;
	for (int32 I = 0; I + 2 < Paint.Indices.Num(); I += 3)
	{
		const FFace F(Paint, &Paint.Indices[I], Any, false);
		if (F.Area2() >= -1.e-3) continue;
		const FPoint P = (F.XY(0) + F.XY(1) + F.XY(2)) / 3.0;
		const double Z = F.Height(P);
		bool bOn = false;
		Paved.Visit(FBox2d(P, P), [&](const FFace& G)
		{
			bOn = bOn || (G.Weights(P).GetMin() >= -1.e-6 && FMath::Abs(G.Height(P) - Z) < 10.0);
		});
		if (!bOn && B.TerrainN > 0 && B.Mask.Num() == N * N)
		{
			const int32 X = FMath::Clamp(FMath::FloorToInt(P.X / Side * N), 0, N - 1), Y = FMath::Clamp(FMath::FloorToInt(P.Y / Side * N), 0, N - 1);
			bOn = B.Mask[Y * N + X].B >= 128 && FMath::Abs(B.TerrainHeightAt(P / 100.0) * 100.0 - Z) < 10.0;
		}
		if (bOn) continue;
		const double Cm2 = -0.5 * F.Area2();
		StrayCm2 += Cm2;
		if (Cm2 > WorstStray) { WorstStray = Cm2; WorstP = P; }
	}
	R.PaintOffM2 = StrayCm2 * 1.e-4;
	if (R.PaintOffM2 > 0.01) R.PaintAt = Place(B, WorstP);
	return R;
}

void LogAudit(const FOsdsTileBuild& B)
{
	if (CVarAudit.GetValueOnAnyThread() == 0) return;
	UE_LOG(LogTemp, Display, TEXT("SeamWeb audit Tile %d_%d (web %d): %s"), B.Tile.X, B.Tile.Y, Enabled() ? 1 : 0, *Audit(B).ToString());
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
	// On no face: the border of a cut cell is no hole. Only a question in a cut cell that found nothing pays for this.
	double Best = NearM;
	bool bFound = false;
	for (auto It = Cells.CreateConstKeyIterator(Cell); It && NearM > 0.0; ++It)
	{
		const FTriangle& T = It.Value();
		const FVector3f Corners[] = { T.A, T.B, T.C };
		for (int32 K = 0; K < 3; ++K)
		{
			const FVector3f& From = Corners[K];
			const FVector3f& To = Corners[(K + 1) % 3];
			const FPoint At(From.X, From.Y), D(To.X - From.X, To.Y - From.Y);
			const double S = FMath::Clamp(FPoint::DotProduct(P - At, D) / FMath::Max(D.SizeSquared(), 1.e-12), 0.0, 1.0);
			const double Off = FPoint::Distance(P, At + D * S);
			if (Off >= Best) continue;
			Best = Off;
			bFound = true;
			OutM = From.Z + S * (To.Z - From.Z);
		}
	}
	return bFound;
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
			Web.TakeTypes(static_cast<int32>(S.Layer));
		}
		if (Parts.bGround) Grade(M, S);
	}
	// The oval's lap before any other racing ribbon: a road course's end that lies on it for a few metres is no lap.
	const TBitArray<> Laps = LapRibbons(B.Roads);
	auto IsLap = [&](const FSpan& S) { return S.Kind == EKind::Ribbon && Laps.IsValidIndex(S.Ribbon) && Laps[S.Ribbon]; };
	Inputs.Spans.StableSort([&](const FSpan& A, const FSpan& C)
	{
		const int32 ScoreA = Rules.Score(A, B.Roads), ScoreC = Rules.Score(C, B.Roads);
		if (ScoreA != ScoreC) return ScoreA > ScoreC;
		if (IsLap(A) != IsLap(C)) return IsLap(A);
		// A walk before a flush edge, whichever road was built first. The other way round the walk was cut back 5 cm and sank to
		// the edge, and its end face stayed standing alone.
		return Parts.bBlend && IsKerb(A) && !IsKerb(C);
	});

	// The asphalt shader bites up to 12 cm out of its outer edge (#129). The ground now
	// ends exactly at that edge. Keep the ravel and spill but move the opacity cut beyond it.
	if (Parts.bGround) for (FVector2D& UV : B.Layer(EOsdsTileLayer::Asphalt).UV0) if (UV.Y >= 0.3) UV.Y += 0.13;
	B.CarriagewayPoints.Reset();
	double GroundMs = 0.0;
	auto Lay = [&](const FSpan& S)
	{
		TArray<int32>& Original = Web.Original[static_cast<int32>(S.Layer)];
		FOsdsMeshData& M = B.Layer(S.Layer);
		if (S.Kind == EKind::Terrain)
		{
			const double GroundStart = FPlatformTime::Seconds();
			if (Parts.bGround) Web.Ground(Original, S);
			else M.Indices.Append(Original);
			GroundMs += (FPlatformTime::Seconds() - GroundStart) * 1000.0;
			return;
		}
		const int32 Begin = M.Indices.Num();
		for (int32 I = S.Begin; I < S.End; I += 3)
		{
			if (Original[I] == INDEX_NONE) continue; // already taken by an overlapping range
			Web.Resolve(S, &Original[I]);
			Web.Tag(static_cast<int32>(S.Layer), I);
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
	};
	// A race track and its pit road before the streets are made one mesh, so that mesh is cut at the track's edge.
	int32 Laid = 0;
	FSpan Beyond{ EOsdsTileLayer::Asphalt, 0, 0, EKind::Ribbon }, BeyondApron{ EOsdsTileLayer::Asphalt, 0, 0, EKind::Side }, BeyondFloor{ EOsdsTileLayer::Asphalt, 0, 0, EKind::Side };
	Beyond.bBeyond = BeyondApron.bBeyond = BeyondFloor.bBeyond = BeyondFloor.bFloor = true;
	auto Reserve = [&Web](const FOsdsMeshData& M, const FSpan& S)
	{
		for (int32 I = 0; I + 2 < M.Indices.Num(); I += 3)
		{
			const FFace F(M, &M.Indices[I], S, false);
			if (F.Area2() < -Eps) Web.Grid.Add(F);
		}
	};
	FOsdsMeshData LapNext, ApronNext, FloorNext;
	if (B.Roads.bOneGround && Parts.bPave)
	{
		while (Laid < Inputs.Spans.Num() && IsLap(Inputs.Spans[Laid])) Lay(Inputs.Spans[Laid++]);
		// ... and the lap goes on past its ends, in the next Tile's drawing: all that comes after yields to it there too.
		LapBeyond(B, Laps, OsdsTracks::OvalApronM(), LapNext, ApronNext, FloorNext);
		Reserve(LapNext, Beyond);
		Web.bTracksFirst = Laid > 0 || !LapNext.Indices.IsEmpty();
	}
	while (B.Roads.bOneGround && Parts.bPave && Laid < Inputs.Spans.Num() && Rules.Score(Inputs.Spans[Laid], B.Roads) >= Rules.Pit)
	{
		Lay(Inputs.Spans[Laid++]);
		Web.bTracksFirst = true;
	}
	// Where carriageways meet: one resolved mesh, before any other surface is clipped against it.
	const double RegionStart = FPlatformTime::Seconds();
	TIndirectArray<FSpan> RegionSpans;
	FRegionStats RegionStats;
	if (Parts.bMesh) Regions(Web, Inputs, Rules, RegionSpans, RegionStats);
	const double RegionMs = (FPlatformTime::Seconds() - RegionStart) * 1000.0;
	B.SeamWebRegions = RegionStats.Regions;
	while (Laid < Inputs.Spans.Num() && Rules.Score(Inputs.Spans[Laid], B.Roads) > Rules.Side) Lay(Inputs.Spans[Laid++]);
	Reserve(ApronNext, BeyondApron); // an apron yields to every road and wins over shoulders and ground, as this Tile's own does
	while (Laid < Inputs.Spans.Num() && Inputs.Spans[Laid].Kind != EKind::Terrain) Lay(Inputs.Spans[Laid++]);
	Reserve(FloorNext, BeyondFloor); // for the ground alone, which comes after every paved surface
	while (Laid < Inputs.Spans.Num()) Lay(Inputs.Spans[Laid++]);
	const double StitchStart = FPlatformTime::Seconds();

	// The ground never owns pavement. Index only its cut cells, after all subtractions.
	for (const FFace& F : Web.GroundCuts) Web.Grid.Add(F);
	const int32 BeforeStitch = Terrain.Indices.Num();
	for (const FFace& F : Web.Grid.Faces)
	{
		if (F.Span->bBeyond) continue; // not drawn here
		Stitch(B, Web.Grid, F, Parts.bBlend);
		// The faces a stitch adds are parts of F, so they are what F is.
		FWeb::FTypes& T = Web.Types[static_cast<int32>(F.Span->Layer)];
		if (!T.bOn) continue;
		const uint8 Type = T.New[F.Offset / 3];
		while (T.New.Num() * 3 < B.Layer(F.Span->Layer).Indices.Num()) T.New.Add(Type);
	}
	if ((!Web.GroundCuts.IsEmpty() || !Web.GroundUnder.IsEmpty()) && B.TerrainN > 0)
	{
		TSharedRef<FGround, ESPMode::ThreadSafe> Patch = MakeShared<FGround, ESPMode::ThreadSafe>();
		if (CVarGroundNear.GetValueOnAnyThread() == 0) Patch->NearM = 0.0;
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
		for (const int32 I : Web.GroundUnder) Keep(I);
		for (int32 I = BeforeStitch; I < Terrain.Indices.Num(); I += 3) Keep(I);
		B.WebGround = Patch;
	}
	const double StitchMs = (FPlatformTime::Seconds() - StitchStart) * 1000.0;
	for (int32 L = 0; L < static_cast<int32>(EOsdsTileLayer::Count); ++L)
	{
		const TArray<int32>& Original = Web.Original[L];
		if (Original.IsEmpty()) continue;
		FOsdsMeshData& M = B.Layers[L];
		for (int32 I = 0; L != static_cast<int32>(EOsdsTileLayer::Terrain) && I < Original.Num(); I += 3)
		{
			if (Original[I] == INDEX_NONE) continue;
			M.Indices.Append(&Original[I], 3);
			Web.Tag(L, I);
		}
		Web.GiveTypes(L);
		if (L == static_cast<int32>(EOsdsTileLayer::Asphalt)) OsdsSeamWeb::PlainWhereMixed(M);
		Compact(M);
	}
	B.DropStandingIndex(); // one made before this holds the old faces
	B.SeamWebMs = (FPlatformTime::Seconds() - Start) * 1000.0;
	// The first tiles' cost in the log, for the frame-time report; the rest at Verbose.
	static std::atomic<int32> Logged{0};
	if (Logged.fetch_add(1) < 40)
	{
		UE_LOG(LogTemp, Display, TEXT("SeamWeb Tile %d_%d: %.2f ms (regions %.1f, ground %.1f, stitch %.1f), %d cuts, %d faces; %d regions of %d pieces (%d failed), %d region faces, %.1f m2 of gaps closed, %.1f cm largest move"),
			B.Tile.X, B.Tile.Y, B.SeamWebMs, RegionMs, GroundMs, StitchMs, Web.Cuts, Web.Grid.Faces.Num(), RegionStats.Regions, RegionStats.Members, RegionStats.Failed,
			RegionStats.Faces, RegionStats.ClosedM2, RegionStats.MaxMoveCm);
	}
	else
	{
		UE_LOG(LogTemp, Verbose, TEXT("SeamWeb Tile %d_%d: %.2f ms, %d cuts"), B.Tile.X, B.Tile.Y, B.SeamWebMs, Web.Cuts);
	}
}
}

int32 OsdsSeamWeb::PlainWhereMixed(FOsdsMeshData& M)
{
	if (M.UV2.Num() != M.Positions.Num()) return 0;
	TMap<int32, int32> Plain;
	int32 Faces = 0;
	for (int32 I = 0; I + 2 < M.Indices.Num(); I += 3)
	{
		bool bMixed = false;
		for (int32 K = 0; K < 3 && !bMixed; ++K)
		{
			const int32 A = M.Indices[I + K], C = M.Indices[I + (K + 1) % 3];
			const double HalfA = M.UV2[A].Y, HalfC = M.UV2[C].Y;
			if (HalfA < 0.01 && HalfC < 0.01) continue;
			const double Long = FVector::Dist(M.Positions[A], M.Positions[C]) * 0.01;
			const double Across = FMath::Abs((M.UV2[A].X - 0.5) * 2.0 * HalfA - (M.UV2[C].X - 0.5) * 2.0 * HalfC);
			bMixed = HalfA < 0.01 || HalfC < 0.01 || Across > 1.15 * Long + 0.1 || FMath::Abs(HalfA - HalfC) > 0.25 * Long + 0.3;
		}
		if (!bMixed && M.UV2[M.Indices[I]].Y >= 0.01)
		{
			// On one carriageway a metre sideways is a metre of the coordinate. Two roads' corners can pass the edge rule
			// above and still tilt it (a turn lane leaving Michigan Avenue): then the face's slope is not 1.
			const FVector P = M.Positions[M.Indices[I]];
			const FVector2D E1 = FVector2D(M.Positions[M.Indices[I + 1]] - P) * 0.01, E2 = FVector2D(M.Positions[M.Indices[I + 2]] - P) * 0.01;
			auto AcrossM = [&](int32 K) { const FVector2D& UV = M.UV2[M.Indices[I + K]]; return (UV.X - 0.5) * 2.0 * UV.Y; };
			const double D1 = AcrossM(1) - AcrossM(0), D2 = AcrossM(2) - AcrossM(0);
			const double Twice = E1.X * E2.Y - E1.Y * E2.X;
			if (FMath::Abs(Twice) > 0.02) // slivers have no slope worth reading, and nobody sees them
			{
				const double Slope = FVector2D(D1 * E2.Y - D2 * E1.Y, D2 * E1.X - D1 * E2.X).Size() / FMath::Abs(Twice);
				bMixed = Slope < 0.8 || Slope > 1.25;
			}
		}
		if (!bMixed) continue;
		++Faces;
		for (int32 K = 0; K < 3; ++K)
		{
			const int32 V = M.Indices[I + K];
			if (M.UV2[V].Y < 0.01) continue;
			int32& Copy = Plain.FindOrAdd(V, INDEX_NONE);
			if (Copy == INDEX_NONE)
			{
				const FVector P = M.Positions[V], N = M.Normals[V];
				const FLinearColor Color = M.Colors[V];
				Copy = M.Add(P, N, Color);
				if (!M.UV0.IsEmpty()) { const FVector2D UV = M.UV0[V]; M.UV0.Add(UV); }
				if (!M.UV1.IsEmpty()) { const FVector2D UV = M.UV1[V]; M.UV1.Add(UV); }
				M.UV2.Add(FVector2D(FOsdsMeshData::AcrossOffRoad, 0.0));
			}
			M.Indices[I + K] = Copy;
		}
	}
	return Faces;
}

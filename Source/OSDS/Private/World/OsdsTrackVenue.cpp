// Copyright OSDS contributors. All Rights Reserved.

#include "OsdsTrackVenue.h"

#include "Gameplay/OsdsTrackRubber.h"
#include "HAL/IConsoleManager.h"
#include "Misc/ScopeLock.h"
#include "OsdsTileDetail.h"
#include "OsdsVenueMeshes.h"
#include "World/OsdsGeo.h"
#include "World/OsdsPeople.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsStreetProps.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTrackDetail.h"
#include "World/OsdsTracks.h"

static TAutoConsoleVariable<int32> CVarStands(TEXT("osds.Track.Stands"), 1,
	TEXT("Mapped grandstands, in new tiles: 0 off (plain outlines), 1 each stand one swept mesh with its crowd painted on the rake (tiers, concourses, fascia, suite glass), 2 the old blocks of seats and people."), ECVF_Default);
static TAutoConsoleVariable<float> CVarCrowd(TEXT("osds.Track.Crowd"), 0.75f,
	TEXT("How full those grandstands are, 0 (empty stands) to 1, in new tiles."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarGarages(TEXT("osds.Track.Garages"), 1,
	TEXT("Garages and pit buildings with doors at race tracks, in new tiles: 0 off (plain boxes), 1 on."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarWalls(TEXT("osds.Track.Walls"), 1,
	TEXT("Walls, guard rails and tyre walls along the mapped lines, guard rails by rule where none are mapped, in new tiles: 0 off, 1 on, 2 mapped only."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarWallFeet(TEXT("osds.Track.WallFeet"), 1,
	TEXT("1 (default): a mapped wall at a race track is lifted clear of the rises in the ground along it, in new tiles. 0: on the ground at its ends alone, where it sank into every rise between them, as in 4.3."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarFences(TEXT("osds.Track.Fences"), 1,
	TEXT("Fences along the mapped fence lines at race tracks, in new tiles: 0 off, 1 on."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarGround(TEXT("osds.Track.Ground"), 1,
	TEXT("Mown grass on an oval's infield and the mapped lawns, no weeds beside the track, in new tiles: 0 off, 1 on."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarParking(TEXT("osds.Track.Parking"), 1,
	TEXT("Rows of parked cars on the mapped parking at race tracks, in new tiles: 0 off, 1 on."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarCamping(TEXT("osds.Track.Camping"), 1,
	TEXT("Motorhomes and trailers on the mapped camping at race tracks, in new tiles: 0 off, 1 on."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarPaddock(TEXT("osds.Track.Paddock"), 1,
	TEXT("Team trucks in a row behind the garages or the pit lane, in new tiles: 0 off, 1 on."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarRunOff(TEXT("osds.Track.RunOff"), 1,
	TEXT("Gravel and paved run-off where mapped, outside tight corners by rule elsewhere, in new tiles: 0 off, 1 on, 2 mapped only."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarMapped(TEXT("osds.Track.Mapped"), 1,
	TEXT("A race venue only from what is mapped, in new tiles: 0 also by rule (sheds as garages, guard rails, run-off beds, trucks by the pit lane, a stand by the start where none is mapped, roadside odds and ends), 1 mapped only."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarDress(TEXT("osds.Track.Dress"), 1,
	TEXT("Models that dress a venue, in new tiles: toilet banks behind mapped stands and small props within mapped camping areas: 0 off, 1 on."), ECVF_Default);
static TAutoConsoleVariable<int32> CVarClear(TEXT("osds.Track.Clear"), 1,
	TEXT("No trailer, tyre stack or parked car beside the racing surface, in new tiles: 0 as before, 1 on."), ECVF_Default);

namespace OsdsTrackVenue
{
	bool GroundOn() { return CVarGround.GetValueOnAnyThread() != 0; }
	int32 RunOffMode() { return CVarRunOff.GetValueOnAnyThread(); }
	bool ClearOn() { return CVarClear.GetValueOnAnyThread() != 0; }
	bool MappedOnly() { return CVarMapped.GetValueOnAnyThread() != 0; }

	namespace
	{
		namespace VM = OsdsVenueMeshes;
		namespace VK = OsdsSurfaceKind;

		constexpr double CourseStepM = 2.0;
		constexpr double MaxStandDepthM = 90.0;   // Daytona's is about 60 m deep (the card's outline)
		constexpr int32 MaxCarsPerTile = 700;     // each has a box that stops a car: kept low for the install's cost (estimate)
		constexpr int32 MaxCampersPerTile = 180;
		constexpr int32 MaxTrucksPerTile = 48;

		bool InRing(const TArray<FVector2d>& Ring, const FVector2d& P)
		{
			bool bIn = false;
			for (int32 i = 0, j = Ring.Num() - 1; i < Ring.Num(); j = i++)
			{
				if ((Ring[i].Y > P.Y) != (Ring[j].Y > P.Y) && P.X < (Ring[j].X - Ring[i].X) * (P.Y - Ring[i].Y) / (Ring[j].Y - Ring[i].Y) + Ring[i].X) bIn = !bIn;
			}
			return bIn;
		}

		double DistToSegment(const FVector2d& P, const FVector2d& A, const FVector2d& B)
		{
			const FVector2d D = B - A;
			const double T = FMath::Clamp(FVector2d::DotProduct(P - A, D) / FMath::Max(D.SizeSquared(), 1e-9), 0.0, 1.0);
			return FVector2d::Distance(P, A + D * T);
		}

		double DistToRing(const TArray<FVector2d>& Ring, const FVector2d& P)
		{
			double Best = TNumericLimits<double>::Max();
			for (int32 i = 0, j = Ring.Num() - 1; i < Ring.Num(); j = i++) Best = FMath::Min(Best, DistToSegment(P, Ring[j], Ring[i]));
			return Best;
		}

		double AreaOf(const TArray<FVector2d>& Ring)
		{
			double Twice = 0.0;
			for (int32 i = 0, j = Ring.Num() - 1; i < Ring.Num(); j = i++) Twice += Ring[j].X * Ring[i].Y - Ring[i].X * Ring[j].Y;
			return 0.5 * FMath::Abs(Twice);
		}

		/** A closed line resampled to even steps and smoothed a little (mapped points lie 5 to 80 m apart). */
		TArray<FVector2d> EvenLoop(TArray<FVector2d> Raw, double StepM, double SmoothM)
		{
			TArray<FVector2d> Out;
			if (Raw.Num() < 3) return Out;
			if (FVector2d::Distance(Raw[0], Raw.Last()) > 0.5) { const FVector2d First = Raw[0]; Raw.Add(First); }
			TArray<double> S;
			S.Add(0.0);
			for (int32 i = 1; i < Raw.Num(); ++i) S.Add(S.Last() + FVector2d::Distance(Raw[i - 1], Raw[i]));
			const int32 N = FMath::RoundToInt(S.Last() / StepM);
			if (N < 16) return Out;
			int32 Seg = 0;
			for (int32 k = 0; k < N; ++k)
			{
				const double At = S.Last() * k / N;
				while (Seg + 2 < S.Num() && S[Seg + 1] < At) ++Seg;
				Out.Add(FMath::Lerp(Raw[Seg], Raw[Seg + 1], FMath::Clamp((At - S[Seg]) / FMath::Max(S[Seg + 1] - S[Seg], 1e-6), 0.0, 1.0)));
			}
			// Two passes of a running mean: near enough a bell, at a fixed cost a point.
			const int32 Half = FMath::Clamp(FMath::RoundToInt(SmoothM / StepM), 1, N / 4);
			for (int32 Pass = 0; Pass < 2; ++Pass)
			{
				TArray<FVector2d> Mean;
				Mean.SetNumUninitialized(N);
				FVector2d Sum = FVector2d::ZeroVector;
				for (int32 o = -Half; o <= Half; ++o) Sum += Out[(o + N) % N];
				for (int32 k = 0; k < N; ++k)
				{
					Mean[k] = Sum / (2 * Half + 1);
					Sum += Out[(k + Half + 1) % N] - Out[(k - Half + N) % N];
				}
				Out = MoveTemp(Mean);
			}
			return Out;
		}

		uint32 TextHash(const FString& Text)
		{
			uint32 H = 2166136261u;
			for (const TCHAR C : Text) H = (H ^ static_cast<uint32>(C)) * 16777619u;
			return H;
		}

		bool IsStandUse(const FString& Use)
		{
			return Use == TEXT("grandstand") || Use == TEXT("bleachers") || Use == TEXT("stadium");
		}
	}

	double FitRectangle(const TArray<FVector2d>& Ring, FVector2d& OutMiddle, FVector2d& OutAlong, FVector2d& OutHalf)
	{
		double Best = TNumericLimits<double>::Max();
		for (int32 i = 0, j = Ring.Num() - 1; i < Ring.Num(); j = i++)
		{
			const FVector2d U = (Ring[i] - Ring[j]).GetSafeNormal();
			if (U.IsNearlyZero()) continue;
			const FVector2d V(-U.Y, U.X);
			double U0 = 1e18, U1 = -1e18, V0 = 1e18, V1 = -1e18;
			for (const FVector2d& P : Ring)
			{
				const double A = FVector2d::DotProduct(P, U), B = FVector2d::DotProduct(P, V);
				U0 = FMath::Min(U0, A); U1 = FMath::Max(U1, A); V0 = FMath::Min(V0, B); V1 = FMath::Max(V1, B);
			}
			const double Area = (U1 - U0) * (V1 - V0);
			if (Area >= Best) continue;
			Best = Area;
			OutMiddle = U * (0.5 * (U0 + U1)) + V * (0.5 * (V0 + V1));
			const bool bLong = U1 - U0 >= V1 - V0;
			OutAlong = bLong ? U : V;
			OutHalf = bLong ? FVector2d(0.5 * (U1 - U0), 0.5 * (V1 - V0)) : FVector2d(0.5 * (V1 - V0), 0.5 * (U1 - U0));
		}
		return Best < 1e17 && Best > 1e-6 ? AreaOf(Ring) / Best : 0.0;
	}

	namespace
	{
		/** The longest stretch of a ray from P along D (distances From and on) inside a ring. */
		bool RayInside(const TArray<FVector2d>& Ring, const FVector2d& P, const FVector2d& D, double From, double& OutT0, double& OutT1)
		{
			TArray<double, TInlineAllocator<16>> T;
			if (InRing(Ring, P + D * From)) T.Add(From);
			const FVector2d N(-D.Y, D.X);
			for (int32 i = 0, j = Ring.Num() - 1; i < Ring.Num(); j = i++)
			{
				const double A = FVector2d::DotProduct(Ring[j] - P, N), B = FVector2d::DotProduct(Ring[i] - P, N);
				if ((A > 0.0) == (B > 0.0)) continue;
				const double At = FVector2d::DotProduct(FMath::Lerp(Ring[j], Ring[i], A / (A - B)) - P, D);
				if (At > From) T.Add(At);
			}
			T.Sort();
			double Best = 0.0;
			for (int32 k = 0; k + 1 < T.Num(); k += 2)
			{
				if (T[k + 1] - T[k] > Best) { Best = T[k + 1] - T[k]; OutT0 = T[k]; OutT1 = T[k + 1]; }
			}
			return Best > 0.0;
		}
	}

	TArray<FStandColumn> PlanStand(const TArray<FVector2d>& Ring, const TArray<FVector2d>& TrackPoints, bool bClosedCourse, double HalfTrackM, double PitchM)
	{
		TArray<FStandColumn> Out;
		if (Ring.Num() < 3 || TrackPoints.IsEmpty()) return Out;
		FVector2d Middle, Along, Half;
		const double Fill = FitRectangle(Ring, Middle, Along, Half);
		if (Fill <= 0.0) return Out;
		const FBox2d Box(Ring);
		bool bHoldsTrack = false;
		for (const FVector2d& P : TrackPoints) if (Box.IsInside(P) && InRing(Ring, P)) { bHoldsTrack = true; break; }
		constexpr double LeastM = VM::BlockDeepM;

		if (bClosedCourse && (bHoldsTrack || Fill < 0.72))
		{
			// Along the course: from each of its points straight out to the stand, on either side.
			const int32 N = TrackPoints.Num();
			const double ReachM = 170.0; // the farthest stand from its course in the cards is nearer than this
			const FBox2d Near = Box.ExpandBy(ReachM);
			// Which way the course turns: an outline that holds the track has its seats outside it, not over the infield.
			double Twice = 0.0;
			for (int32 i = 0, j = N - 1; i < N; j = i++) Twice += TrackPoints[j].X * TrackPoints[i].Y - TrackPoints[i].X * TrackPoints[j].Y;
			const double OutSide = Twice > 0.0 ? -1.0 : 1.0;
			for (const double Side : { -1.0, 1.0 })
			{
				if (bHoldsTrack && Side != OutSide) continue;
				bool bAny = false;
				FVector2d Last = FVector2d::ZeroVector;
				const int32 FirstOfSide = Out.Num();
				for (int32 k = 0; k < N; ++k)
				{
					const FVector2d C = TrackPoints[k];
					if (!Near.IsInside(C)) continue;
					const FVector2d T = (TrackPoints[(k + 2) % N] - TrackPoints[(k + N - 2) % N]).GetSafeNormal();
					const FVector2d D = FVector2d(-T.Y, T.X) * Side;
					double T0 = 0.0, T1 = 0.0;
					if (!RayInside(Ring, C, D, HalfTrackM + StandClearM, T0, T1) || T0 > ReachM) continue;
					const double Depth = FMath::Min(T1 - T0, MaxStandDepthM);
					const FVector2d Front = C + D * T0;
					if (Depth < LeastM || (bAny && FVector2d::Distance(Front, Last) < PitchM * 0.985)) continue;
					// Another part of the course is nearer: that part has this piece of the stand.
					bool bOthers = false;
					for (int32 o = 0; o < N && !bOthers; o += 3) bOthers = FVector2d::Distance(TrackPoints[o], Front) < 0.93 * T0 - 1.0;
					if (bOthers) continue;
					FStandColumn& Col = Out.AddDefaulted_GetRef();
					Col.Front = Front; Col.Away = D; Col.DepthM = Depth;
					Col.bFirst = !bAny || FVector2d::Distance(Front, Last) > 1.7 * PitchM;
					if (Col.bFirst && bAny) Out[Out.Num() - 2].bLast = true;
					Last = Front;
					bAny = true;
				}
				if (Out.Num() > FirstOfSide)
				{
					// A stand right round the lap has no ends.
					const bool bRound = FVector2d::Distance(Out[FirstOfSide].Front, Out.Last().Front) < 1.7 * PitchM && Out.Num() - FirstOfSide > 8;
					Out.Last().bLast = !bRound;
					if (bRound) Out[FirstOfSide].bFirst = false;
				}
			}
			return Out;
		}

		// A plain outline: the side that looks at the nearest part of the track, the long ones before the short.
		const FVector2d Across(-Along.Y, Along.X);
		FVector2d NearPoint = TrackPoints[0];
		for (const FVector2d& P : TrackPoints) if (FVector2d::DistSquared(P, Middle) < FVector2d::DistSquared(NearPoint, Middle)) NearPoint = P;
		const FVector2d To = (NearPoint - Middle).GetSafeNormal();
		FVector2d Away = FVector2d::DotProduct(To, Across) >= 0.0 ? -Across : Across;
		FVector2d Row = Along, RowHalf = Half;
		if (Half.X < 1.5 * Half.Y && FMath::Abs(FVector2d::DotProduct(To, Along)) > FMath::Abs(FVector2d::DotProduct(To, Across)))
		{
			Away = FVector2d::DotProduct(To, Along) >= 0.0 ? -Along : Along;
			Row = Across;
			RowHalf = FVector2d(Half.Y, Half.X);
		}
		const int32 Count = FMath::FloorToInt(2.0 * RowHalf.X / PitchM + 0.15);
		for (int32 i = 0; i < Count; ++i)
		{
			const FVector2d At = Middle + Row * ((i - 0.5 * (Count - 1)) * PitchM) - Away * (RowHalf.Y + 1.0);
			double T0 = 0.0, T1 = 0.0;
			const bool bIn = RayInside(Ring, At, Away, 0.0, T0, T1) && T1 - T0 >= LeastM;
			if (!bIn)
			{
				if (Out.Num()) Out.Last().bLast = true;
				continue;
			}
			FStandColumn& Col = Out.AddDefaulted_GetRef();
			Col.Front = At + Away * T0; Col.Away = Away; Col.DepthM = FMath::Min(T1 - T0, MaxStandDepthM);
			Col.bFirst = Out.Num() == 1 || Out[Out.Num() - 2].bLast;
		}
		if (Out.Num()) Out.Last().bLast = true;
		return Out;
	}

	double FStandRun::LengthM() const
	{
		double L = 0.0;
		for (int32 i = 1; i < Stations.Num(); ++i) L += FVector2d::Distance(Stations[i - 1].Front, Stations[i].Front);
		if (bClosed && Stations.Num() > 2) L += FVector2d::Distance(Stations.Last().Front, Stations[0].Front);
		return L;
	}

	namespace
	{
		/** A ray's hit on a stand outline: where along the course (or the side) it came from, the ray and the outline's span on it. */
		struct FStandSample { int32 K = 0; FVector2d C, D; double T0 = 0.0, Depth = 0.0; };

		/** One group of neighbouring hits into a run: smoothed, then a station every StepM along its front. */
		FStandRun MakeRun(TArray<FStandSample> S, bool bClosed, bool bCourse, double StepM)
		{
			FStandRun Run;
			Run.bClosed = bClosed;
			Run.bCourse = bCourse;
			const int32 N = S.Num();
			if (N < 2) return Run;
			// The outline's edges are straight between points 5 to 80 m apart: a running mean of where it
			// begins and how deep it is takes out the notches (ends are not wrapped on an open run).
			if (bCourse)
			{
				const int32 Half = 3;
				TArray<double> T0, Depth;
				for (int32 i = 0; i < N; ++i)
				{
					double A = 0.0, B = 0.0;
					int32 Cnt = 0;
					for (int32 o = -Half; o <= Half; ++o)
					{
						int32 j = i + o;
						if (bClosed) j = (j + N) % N;
						else if (j < 0 || j >= N) continue;
						A += S[j].T0; B += S[j].Depth; ++Cnt;
					}
					T0.Add(A / Cnt); Depth.Add(B / Cnt);
				}
				for (int32 i = 0; i < N; ++i) { S[i].T0 = T0[i]; S[i].Depth = Depth[i]; }
			}
			TArray<FVector2d> F;
			for (const FStandSample& X : S) F.Add(X.C + X.D * X.T0);
			TArray<double> Arc;
			Arc.Add(0.0);
			for (int32 i = 1; i < N; ++i) Arc.Add(Arc.Last() + FVector2d::Distance(F[i - 1], F[i]));
			if (bClosed) Arc.Add(Arc.Last() + FVector2d::Distance(F.Last(), F[0]));
			const double L = Arc.Last();
			if (L < 1.0) return Run;
			const int32 Count = FMath::Max(1, FMath::RoundToInt(L / StepM));
			int32 Seg = 0;
			for (int32 k = 0; k <= Count; ++k)
			{
				if (bClosed && k == Count) break;
				const double At = L * k / Count;
				while (Seg + 2 < Arc.Num() && Arc[Seg + 1] < At) ++Seg;
				const int32 A = Seg % N, B = (Seg + 1) % N;
				const double T = FMath::Clamp((At - Arc[Seg]) / FMath::Max(Arc[Seg + 1] - Arc[Seg], 1e-9), 0.0, 1.0);
				FStandStation& St = Run.Stations.AddDefaulted_GetRef();
				St.Front = FMath::Lerp(F[A], F[B], T);
				St.Away = FMath::Lerp(S[A].D, S[B].D, T).GetSafeNormal();
				St.DepthM = FMath::Lerp(S[A].Depth, S[B].Depth, T);
			}
			// Where the front bends toward the stand (the inside of a corner) the rows behind would cross: no deeper than the bend allows.
			const int32 M = Run.Stations.Num();
			for (int32 i = 0; i < M; ++i)
			{
				const int32 j = bClosed ? (i + 1) % M : FMath::Min(i + 1, M - 1), h = bClosed ? (i + M - 1) % M : FMath::Max(i - 1, 0);
				if (j == h) continue;
				const FStandStation &P = Run.Stations[h], &Q = Run.Stations[j];
				const double Ds = FVector2d::Distance(P.Front, Q.Front), Turn = FMath::Acos(FMath::Clamp(FVector2d::DotProduct(P.Away, Q.Away), -1.0, 1.0));
				if (Turn < 1e-4 || FVector2d::DotProduct(Q.Away - P.Away, Q.Front - P.Front) >= 0.0) continue;
				Run.Stations[i].DepthM = FMath::Min(Run.Stations[i].DepthM, 0.7 * Ds / Turn);
			}
			return Run;
		}

		/** Hits in order into groups: a new one where the hits stop or jump. A group across the course's start joins the first. */
		void GroupRuns(const TArray<FStandSample>& Hits, int32 KCount, bool bCourse, double StepM, TArray<FStandRun>& Out)
		{
			if (Hits.IsEmpty()) return;
			TArray<TArray<FStandSample>> Groups;
			Groups.AddDefaulted();
			for (int32 i = 0; i < Hits.Num(); ++i)
			{
				if (i > 0)
				{
					const FStandSample &P = Hits[i - 1], &Q = Hits[i];
					if (Q.K - P.K > 3 || FVector2d::Distance(P.C + P.D * P.T0, Q.C + Q.D * Q.T0) > 14.0) Groups.AddDefaulted();
				}
				Groups.Last().Add(Hits[i]);
			}
			bool bClosed = false;
			if (bCourse && KCount > 0)
			{
				const FStandSample &P = Groups.Last().Last(), &Q = Groups[0][0];
				const bool bJoin = (KCount - P.K) + Q.K <= 3 && FVector2d::Distance(P.C + P.D * P.T0, Q.C + Q.D * Q.T0) <= 14.0;
				if (bJoin && Groups.Num() == 1) bClosed = true;
				else if (bJoin)
				{
					Groups.Last().Append(Groups[0]);
					Groups.RemoveAt(0);
				}
			}
			for (TArray<FStandSample>& G : Groups)
			{
				FStandRun Run = MakeRun(MoveTemp(G), bClosed, bCourse, StepM);
				if (Run.Stations.Num() >= 2) Out.Add(MoveTemp(Run));
			}
		}
	}

	TArray<FStandRun> PlanStandRuns(const TArray<FVector2d>& Ring, const TArray<FVector2d>& TrackPoints, bool bClosedCourse, double HalfTrackM, double StepM)
	{
		TArray<FStandRun> Out;
		if (Ring.Num() < 3 || TrackPoints.IsEmpty()) return Out;
		FVector2d Middle, Along, Half;
		const double Fill = FitRectangle(Ring, Middle, Along, Half);
		if (Fill <= 0.0) return Out;
		const FBox2d Box(Ring);
		bool bHoldsTrack = false;
		for (const FVector2d& P : TrackPoints) if (Box.IsInside(P) && InRing(Ring, P)) { bHoldsTrack = true; break; }
		constexpr double LeastM = VM::BlockDeepM;

		if (bClosedCourse && (bHoldsTrack || Fill < 0.72))
		{
			// Every course point (2 m apart) straight out to the stand, on either side; the runs follow from the hits.
			const int32 N = TrackPoints.Num();
			const double ReachM = 170.0;
			const FBox2d Near = Box.ExpandBy(ReachM);
			double Twice = 0.0;
			for (int32 i = 0, j = N - 1; i < N; j = i++) Twice += TrackPoints[j].X * TrackPoints[i].Y - TrackPoints[i].X * TrackPoints[j].Y;
			const double OutSide = Twice > 0.0 ? -1.0 : 1.0;
			for (const double Side : { -1.0, 1.0 })
			{
				if (bHoldsTrack && Side != OutSide) continue;
				TArray<FStandSample> Hits;
				for (int32 k = 0; k < N; ++k)
				{
					const FVector2d C = TrackPoints[k];
					if (!Near.IsInside(C)) continue;
					const FVector2d T = (TrackPoints[(k + 2) % N] - TrackPoints[(k + N - 2) % N]).GetSafeNormal();
					const FVector2d D = FVector2d(-T.Y, T.X) * Side;
					double T0 = 0.0, T1 = 0.0;
					if (!RayInside(Ring, C, D, HalfTrackM + StandClearM, T0, T1) || T0 > ReachM) continue;
					const double Depth = FMath::Min(T1 - T0, MaxStandDepthM);
					if (Depth < LeastM) continue;
					const FVector2d Front = C + D * T0;
					bool bOthers = false;
					for (int32 o = 0; o < N && !bOthers; o += 3) bOthers = FVector2d::Distance(TrackPoints[o], Front) < 0.93 * T0 - 1.0;
					if (bOthers) continue;
					Hits.Add({ k, C, D, T0, Depth });
				}
				GroupRuns(Hits, N, true, StepM, Out);
			}
			return Out;
		}

		// A plain outline: the long side that looks at the nearest part of the track, swept straight.
		const FVector2d Across(-Along.Y, Along.X);
		FVector2d NearPoint = TrackPoints[0];
		for (const FVector2d& P : TrackPoints) if (FVector2d::DistSquared(P, Middle) < FVector2d::DistSquared(NearPoint, Middle)) NearPoint = P;
		const FVector2d To = (NearPoint - Middle).GetSafeNormal();
		FVector2d Away = FVector2d::DotProduct(To, Across) >= 0.0 ? -Across : Across;
		FVector2d Row = Along, RowHalf = Half;
		if (Half.X < 1.5 * Half.Y && FMath::Abs(FVector2d::DotProduct(To, Along)) > FMath::Abs(FVector2d::DotProduct(To, Across)))
		{
			Away = FVector2d::DotProduct(To, Along) >= 0.0 ? -Along : Along;
			Row = Across;
			RowHalf = FVector2d(Half.Y, Half.X);
		}
		const double Usable = 2.0 * RowHalf.X - 0.6; // the ends a little in, so the rays meet the outline
		if (Usable < 2.0) return Out;
		const int32 Count = FMath::Max(1, FMath::RoundToInt(Usable / StepM));
		TArray<FStandSample> Hits;
		for (int32 i = 0; i <= Count; ++i)
		{
			const FVector2d At = Middle + Row * (Usable * (static_cast<double>(i) / Count - 0.5)) - Away * (RowHalf.Y + 1.0);
			double T0 = 0.0, T1 = 0.0;
			if (!RayInside(Ring, At, Away, 0.0, T0, T1) || T1 - T0 < LeastM) continue;
			Hits.Add({ i, At, Away, T0, FMath::Min(T1 - T0, MaxStandDepthM) });
		}
		GroupRuns(Hits, 0, false, StepM, Out);
		return Out;
	}

	TArray<FPlace> FillRows(const TArray<FVector2d>& Ring, const TArray<double>& RowsM, double ModuleM, double PitchM, double EdgeM, uint32 Seed)
	{
		TArray<FPlace> Out;
		FVector2d Middle, Along, Half;
		if (Ring.Num() < 3 || FitRectangle(Ring, Middle, Along, Half) <= 0.0) return Out;
		const FVector2d Across(-Along.Y, Along.X);
		const int32 Modules = FMath::CeilToInt(2.0 * Half.Y / ModuleM), Places = FMath::FloorToInt(2.0 * Half.X / PitchM);
		if (static_cast<double>(Modules) * Places * RowsM.Num() > 60000.0) return Out; // not a car park: a mapping error
		for (int32 m = 0; m < Modules; ++m) for (int32 r = 0; r < RowsM.Num(); ++r)
		{
			const double V = -Half.Y + m * ModuleM + RowsM[r];
			for (int32 i = 0; i < Places; ++i)
			{
				const FVector2d P = Middle + Along * ((i - 0.5 * (Places - 1)) * PitchM) + Across * V;
				if (!InRing(Ring, P) || DistToRing(Ring, P) < EdgeM) continue;
				// Two rows of a module stand nose to nose.
				Out.Add({ P, r % 2 == 0 ? Across : -Across, VM::Mix(Seed, static_cast<uint32>(m * 8 + r) * 4099u + static_cast<uint32>(i)) });
			}
		}
		return Out;
	}

	double RacingEdgeM(const FOsdsRoadNetwork& Roads, const FVector2d& P, double ReachM)
	{
		TArray<TPair<int32, int32>> Segments;
		Roads.GatherSegments(P, ReachM + 15.0, Segments);
		double Best = ReachM;
		for (const TPair<int32, int32>& S : Segments)
		{
			const FOsdsRibbon& R = Roads.Ribbons[S.Key];
			if (!R.bTrack || R.bPit || !R.St.IsValidIndex(S.Value + 1)) continue;
			const FOsdsRibbonStation& A = R.St[S.Value];
			Best = FMath::Min(Best, DistToSegment(P, A.C, R.St[S.Value + 1].C) - A.HalfW);
		}
		for (const FOsdsRacingStrip& S : Roads.RacingNextDoor) if (!S.bPit) Best = FMath::Min(Best, S.EdgeM(P));
		return Best;
	}

	TArray<FOsdsRacingStrip> RacingNextDoor(const FOsdsVenueTile& Venue)
	{
		TArray<FOsdsRacingStrip> Out;
		if (!Venue.Track || Venue.SideM <= 0.0) return Out;
		constexpr double PieceM = 4.0;
		const FBox2d Here(FVector2d::ZeroVector, FVector2d(Venue.SideM, Venue.SideM)), Near = Here.ExpandBy(FOsdsRoadNetwork::RacingNextDoorM);
		const double Width = 2.0 * Venue.HalfWidthM;
		auto Add = [&](const TArray<FVector2d>& LonLat, double WidthM, bool bPit)
		{
			TArray<FVector2d> P;
			for (const FVector2d& LL : LonLat) P.Add((OsdsGeo::LonLatToTile(LL.X, LL.Y) - FVector2d(Venue.Tile.X, Venue.Tile.Y)) * Venue.SideM);
			for (int32 i = 0; i + 1 < P.Num(); ++i)
			{
				double T0 = 0.0, T1 = 1.0;
				if (!OsdsTrackDetail::ClipToSquare(P[i] - Near.Min, P[i + 1] - Near.Min, Near.GetSize().X, T0, T1)) continue;
				const FVector2d A = FMath::Lerp(P[i], P[i + 1], T0), B = FMath::Lerp(P[i], P[i + 1], T1);
				const int32 N = FMath::Max(1, FMath::CeilToInt32(FVector2d::Distance(A, B) / PieceM));
				for (int32 k = 0; k < N; ++k)
				{
					const FVector2d Q0 = FMath::Lerp(A, B, static_cast<double>(k) / N), Q1 = FMath::Lerp(A, B, (k + 1.0) / N);
					// What lies in this tile is a ribbon here.
					if (!Here.IsInsideOrOn(0.5 * (Q0 + Q1))) Out.Add({ Q0, Q1, 0.5 * WidthM, bPit });
				}
			}
		};
		Add(Venue.Track->CourseLonLat, Width, false);
		if (!Venue.Card.IsValid()) return Out;
		for (const TCHAR* Kind : { TEXT("layouts"), TEXT("pit_lane") })
		{
			const bool bPit = FCString::Strcmp(Kind, TEXT("pit_lane")) == 0;
			for (const FOsdsCardFeature& F : Venue.Card->Of(Kind))
			{
				if (F.Shape != FOsdsCardFeature::EShape::Line) continue;
				if (Venue.Card->Of(TEXT("tunnels")).ContainsByPredicate([&](const FOsdsCardFeature& O) { return O.Id == F.Id; })) continue;
				Add(F.LonLat, bPit ? FMath::Min(OsdsTracks::PitWidthM, Width) : Width, bPit);
			}
		}
		return Out;
	}

	TSharedPtr<const FOsdsTrackLine, ESPMode::ThreadSafe> LineFor(const FOsdsTrack& Track)
	{
		static FCriticalSection Lock;
		static TMap<FString, TSharedPtr<const FOsdsTrackLine, ESPMode::ThreadSafe>> Lines;
		FScopeLock Scope(&Lock); // the first tile works it out, the others wait some tens of milliseconds on their workers
		if (const TSharedPtr<const FOsdsTrackLine, ESPMode::ThreadSafe>* Known = Lines.Find(Track.Id)) return *Known;
		TSharedPtr<const FOsdsTrackLine, ESPMode::ThreadSafe>& Slot = Lines.Add(Track.Id);
		if (Track.CourseLonLat.Num() < 8) return Slot;
		TSharedPtr<FOsdsTrackLine, ESPMode::ThreadSafe> Made = MakeShared<FOsdsTrackLine, ESPMode::ThreadSafe>();
		Made->StartTile = OsdsGeo::LonLatToTile(Track.StartLon, Track.StartLat);
		Made->SideM = OsdsGeo::TileSizeMetres(Track.StartLat);
		TArray<FVector2d> Loop;
		for (const FVector2d& LL : Track.CourseLonLat)
		{
			const FVector2d D = (OsdsGeo::LonLatToTile(LL.X, LL.Y) - Made->StartTile) * Made->SideM;
			Loop.Add(FVector2d(D.X, -D.Y));
		}
		// The field that laid the rubber: a production-based race car on slicks (estimates).
		FOsdsLineCar Racer;
		Racer.GripG = 1.35; Racer.BrakeG = 1.4; Racer.MassKg = 1450.0; Racer.WheelPowerW = 380000.0; Racer.DragAreaM2 = 0.85; Racer.TopSpeedMps = 88.0;
		const double B = FMath::DegreesToRadians(Track.bHasBearing ? Track.BearingDeg : 0.0);
		const FVector2d Dir = Track.bHasBearing ? FVector2d(FMath::Sin(B), FMath::Cos(B)) : (Loop[1] - Loop[0]).GetSafeNormal();
		FOsdsLineSurface Road;
		const bool bRoad = FOsdsLineSurface::ForTrack(Track, Road);
		const double WidthM = Track.WidthM > 0.0 ? Track.WidthM : 12.0;
		if (!Made->Line.Build(Loop, WidthM, FVector2d::ZeroVector, Dir, Racer, bRoad ? &Road : nullptr)) return Slot;
		const int32 N = Made->Line.Line.Num();
		OsdsTrackRubber::Along(Made->Line, Made->Line.Speed, Racer.GripG, Made->Rubber);
		TArray<double> Raw;
		Raw.SetNumZeroed(N);
		for (int32 i = 0; i < N; ++i)
		{
			const int32 j = Made->Line.Wrap(i + 1);
			const double Ds = FMath::Max(FVector2d::Distance(Made->Line.Line[i], Made->Line.Line[j]), 0.1);
			const double Slow = (FMath::Square(Made->Line.Speed[i]) - FMath::Square(Made->Line.Speed[j])) / (2.0 * Ds);
			Raw[i] = FMath::Clamp((Slow - 2.0) / (0.75 * Racer.BrakeG * 9.81), 0.0, 1.0); // a lift of the throttle leaves no marks
		}
		Made->Brake.SetNumZeroed(N);
		const int32 Reach = FMath::RoundToInt(OsdsTrackRubber::AlongSpreadM / FOsdsRacingLine::StepM);
		for (int32 i = 0; i < N; ++i)
		{
			for (int32 o = -Reach; o <= Reach; ++o) Made->Brake[i] += Raw[Made->Line.Wrap(i + o)] / (2 * Reach + 1);
		}
		Slot = Made;
		return Slot;
	}

	TArray<FRunOff> RuleRunOff(const FOsdsRoadNetwork& Roads, const FOsdsVenueTile* Venue)
	{
		TArray<FRunOff> Out;
		if (Venue && Venue->bOval) return Out; // an oval has its wall there
		// Corners both ways on the tile's track, or a list that says road course: an unknown one-way loop may be a walled oval.
		constexpr double TightM = 130.0, NearM = 7.0, FarM = 24.0; // estimates: grass first, then a bed of about 17 m
		auto Turn = [](const FOsdsRibbon& R, int32 i)
		{
			const int32 A = FMath::Max(i - 3, 0), C = FMath::Min(i + 3, R.St.Num() - 1);
			const double Ds = R.St[C].S - R.St[A].S;
			if (Ds < 6.0) return 0.0;
			return FMath::Atan2(R.St[A].T.X * R.St[C].T.Y - R.St[A].T.Y * R.St[C].T.X, FVector2d::DotProduct(R.St[A].T, R.St[C].T)) / Ds;
		};
		bool bLeft = false, bRight = false;
		for (const FOsdsRibbon& R : Roads.Ribbons)
		{
			if (!R.bTrack || R.bPit) continue;
			for (int32 i = 0; i < R.St.Num(); ++i) { const double K = Turn(R, i); bLeft |= K < -1.0 / TightM; bRight |= K > 1.0 / TightM; }
		}
		if (!(Venue && Venue->Track) && !(bLeft && bRight)) return Out;
		for (const FOsdsRibbon& R : Roads.Ribbons)
		{
			if (!R.bTrack || R.bPit) continue;
			for (int32 i = 0; i + 1 < R.St.Num(); ++i)
			{
				const double K0 = Turn(R, i), K1 = Turn(R, i + 1);
				if (FMath::Abs(K0) < 1.0 / TightM || K0 * K1 <= 0.0 || R.St[i].bBridge) continue;
				const double Outside = K0 > 0.0 ? -1.0 : 1.0; // +K turns toward +R (x east, y south)
				auto At = [&](int32 k, double Off) { return R.St[k].C + R.St[k].R * (Outside * (R.St[k].HalfW + Off)); };
				if (RacingEdgeM(Roads, At(i, FarM), FarM + 1.0) < FarM * 0.6) continue; // another part of the track
				Out.Add({ { At(i, NearM), At(i + 1, NearM), At(i + 1, FarM), At(i, FarM) } });
			}
		}
		return Out;
	}

	double StandBaseM(const FOsdsTileBuild& B, const FVector2d& P)
	{
		// The ground on a tile's edge is the source ground, metres under an oval's run-off fill a cell further in: taken
		// from it, the whole section (rows, fascia, roof) dived at each Seam. A tile whose racing ribbon is clipped away has
		// no fill further in either (Dover, 9 m), so the rule holds for the whole stand. Only ever higher than the ground.
		const FVector2d In(FMath::Clamp(P.X, 0.0, B.TileSizeM), FMath::Clamp(P.Y, 0.0, B.TileSizeM));
		const double Z = B.TerrainHeightAt(In);
		double RunOffZ = 0.0;
		return OsdsTileBuilder::SeamRunOffAt(B, In, RunOffZ) ? FMath::Max(Z, RunOffZ) : Z;
	}

	bool Takes(const FOsdsTileBuild& B, int32 BuildingRow)
	{
		return B.Venue.IsValid() && B.Venue->Taken.Contains(BuildingRow);
	}

	bool HasMappedStands(const FOsdsTileBuild& B)
	{
		return CVarStands.GetValueOnAnyThread() != 0 && B.Venue.IsValid() && B.Venue->Card.IsValid() && B.Venue->Card->Of(TEXT("grandstands")).Num() > 0;
	}

	TSharedPtr<const FOsdsVenueTile, ESPMode::ThreadSafe> Prepare(const FOsdsTileData& Data, double SideM)
	{
		double Lon = 0.0, Lat = 0.0;
		const FVector2d Origin(Data.Id.X, Data.Id.Y);
		OsdsGeo::TileToLonLat(Origin + FVector2d(0.5, 0.5), Lon, Lat);
		const FOsdsTrack* Track = OsdsTracks::Near(Lon, Lat);
		if (!Track)
		{
			double Best = 1500.0; // a small raceway's grounds (estimate)
			const double Kx = 111320.0 * FMath::Cos(FMath::DegreesToRadians(Lat));
			for (const FOsdsTrack& T : OsdsTracks::Mapped())
			{
				const double D = FMath::Sqrt(FMath::Square((T.CentreLon - Lon) * Kx) + FMath::Square((T.CentreLat - Lat) * 110540.0));
				if (D < Best) { Best = D; Track = &T; }
			}
		}
		const bool bRaceway = Data.Roads.ContainsByPredicate([](const FOsdsRoadRow& R) { return OsdsTracks::IsRacewayClass(R.Class); });
		if (!Track && !bRaceway) return nullptr;

		TSharedPtr<FOsdsVenueTile, ESPMode::ThreadSafe> Out = MakeShared<FOsdsVenueTile, ESPMode::ThreadSafe>();
		FOsdsVenueTile& V = *Out;
		V.Track = Track; V.Tile = Data.Id; V.SideM = SideM;
		auto Local = [&](const FVector2d& LL) { return (OsdsGeo::LonLatToTile(LL.X, LL.Y) - Origin) * SideM; };
		if (Track)
		{
			V.Card = OsdsTrackCards::Find(Track->Id);
			V.bOval = Track->bBanked && Track->Kind == EOsdsTrackKind::Oval;
			V.HalfWidthM = 0.5 * (Track->WidthM > 0.0 ? Track->WidthM : 12.0);
			TArray<FVector2d> Raw;
			for (const FVector2d& LL : Track->CourseLonLat) Raw.Add(Local(LL));
			V.Course = EvenLoop(MoveTemp(Raw), CourseStepM, V.bOval ? 24.0 : 5.0);
		}
		if (V.Card.IsValid())
		{
			// The card's shapes that reach the tile (a stand that faces it may stand a little outside).
			double Lon0, Lat0, Lon1, Lat1;
			OsdsGeo::TileToLonLat(Origin - FVector2d(0.06, 0.06), Lon0, Lat0);
			OsdsGeo::TileToLonLat(Origin + FVector2d(1.06, 1.06), Lon1, Lat1);
			const FBox2d Near(FVector2d(Lon0, Lat1), FVector2d(Lon1, Lat0));
			auto Take = [&](const TCHAR* Kind, TArray<FOsdsVenueShape>& To, TFunctionRef<bool(const FOsdsCardFeature&)> Want)
			{
				for (const FOsdsCardFeature& F : V.Card->Of(Kind))
				{
					if (!Near.Intersect(F.Box) || !Want(F)) continue;
					FOsdsVenueShape& S = To.AddDefaulted_GetRef();
					S.Feature = &F;
					for (const FVector2d& LL : F.LonLat) S.P.Add(Local(LL));
					S.Box = FBox2d(S.P);
				}
			};
			auto Area = [](const FOsdsCardFeature& F) { return F.Shape == FOsdsCardFeature::EShape::Area; };
			auto NotPoint = [](const FOsdsCardFeature& F) { return F.Shape != FOsdsCardFeature::EShape::Point; };
			Take(TEXT("grandstands"), V.Stands, Area);
			Take(TEXT("grass"), V.Grass, Area);
			Take(TEXT("gravel"), V.Gravel, Area);
			Take(TEXT("paved_runoff"), V.PavedRunoff, Area);
			Take(TEXT("parking"), V.Parking, Area);
			Take(TEXT("camping"), V.Camping, Area);
			Take(TEXT("barriers"), V.Walls, NotPoint);
			Take(TEXT("fences"), V.Fences, [](const FOsdsCardFeature& F) { return F.Shape != FOsdsCardFeature::EShape::Point && F.Barrier == TEXT("fence"); });
			// Garages: those mapped as one, and the long low sheds in the grounds with no mapped use. That
			// such a shed has doors is detail we add, not a fact of the map.
			Take(TEXT("buildings"), V.Garages, [&](const FOsdsCardFeature& F)
			{
				if (F.Shape != FOsdsCardFeature::EShape::Area) return false;
				if (F.Use == TEXT("garage") || F.Use == TEXT("garages")) return true;
				if (MappedOnly() || !F.Use.IsEmpty() || F.HeightM > 9.0 || F.Levels > 2 || F.Building == TEXT("roof")) return false;
				TArray<FVector2d> P;
				for (const FVector2d& LL : F.LonLat) P.Add(Local(LL));
				FVector2d M, U, H;
				return FitRectangle(P, M, U, H) > 0.86 && H.X >= 12.0 && H.Y >= 3.5 && H.Y <= 22.0;
			});
		}
		// The building rows those outlines (or the rows' own use) stand for.
		const bool bStands = CVarStands.GetValueOnAnyThread() != 0, bGarages = CVarGarages.GetValueOnAnyThread() != 0;
		for (int32 b = 0; b < Data.Buildings.Num(); ++b)
		{
			const FOsdsBuildingRow& Row = Data.Buildings[b];
			if (Row.Ring.Num() < 3) continue;
			TArray<FVector2d> Ring;
			FVector2d Mid = FVector2d::ZeroVector;
			for (const FVector2d& P : Row.Ring) { Ring.Add(P * SideM); Mid += P * SideM / Row.Ring.Num(); }
			const FBox2d Box(Ring);
			const double Area = AreaOf(Ring);
			auto Same = [&](const FOsdsVenueShape& S)
			{
				if (!S.Box.Intersect(Box)) return false;
				const double Other = AreaOf(S.P);
				if (Area > 3.0 * Other) return false;                            // a small stand on a large building
				if (InRing(S.P, Mid)) return true;
				FVector2d C = FVector2d::ZeroVector;
				for (const FVector2d& P : S.P) C += P / S.P.Num();
				// A bent outline's middle can lie outside it: the two then agree on their boxes.
				return (InRing(Ring, C) && Other > 0.3 * Area) || (S.Box.Min.Equals(Box.Min, 6.0) && S.Box.Max.Equals(Box.Max, 6.0));
			};
			if (bStands && (V.Stands.ContainsByPredicate(Same) || (bRaceway && IsStandUse(Row.Use)))) V.Taken.Add(b, FOsdsVenueTile::ETake::Stand);
			else if (bGarages && Row.MinHeightM < 0.5 && V.Garages.ContainsByPredicate(Same)) V.Taken.Add(b, FOsdsVenueTile::ETake::Garage);
		}
		return Out;
	}

	namespace
	{
		/** What a face of a stand's cross-section is. */
		enum class ESurf : uint8 { Front, Walk, Rake, Fascia, Recess, Glass, Deck, Back };

		/** A point of the cross-section: metres away from the front and up from the front's ground (scaled at a short station). */
		struct FProfilePt { double A = 0.0, Z = 0.0; bool bGround = false, bRear = false; };

		/**
		 * One cross-section for a whole run, front to back over the top: Surf[k] and Band[k] are the face from P[k] to P[k+1].
		 * The last two points stand at each station's own rear (the roof deck takes up what the outline adds behind).
		 */
		struct FStandProfile
		{
			TArray<FProfilePt> P;
			TArray<ESurf> Surf;
			TArray<int32> Band;
			TArray<double> BandA0, BandA1;
			TArray<int32> BandRows;
			double TopA = 0.0, TopZ = 0.0;
			bool bLarge = false;
		};

		constexpr double StandStepM = 6.0;   // stations along a run's front (a curve of 300 m radius is 1.5 cm off a chord)
		constexpr double PersonClearM = 12.0; // a person behind a fence, from the racing (estimate)
		constexpr double StandRowM = 0.8;    // a row's tread, as the seat blocks (estimate: 32 in)

		/**
		 * A large stand: a wall at the front, then one to three seating bands. Between them a white fascia, a ledge and a dark
		 * recessed concourse (or, under the top band, a strip of suite glass); a white parapet and a press level on top.
		 * Daytona's main stand (42.6 m on its card) comes out with three bands and two concourse levels, as its rebuild
		 * describes (daytonainternationalspeedway.com, Daytona Rising: three concourse levels, over 60 suites). A small one is
		 * a steel bleacher: a low front, one band, a top rail. Rakes of 27 to 33 degrees (estimates: lower decks flatter).
		 */
		FStandProfile MakeProfile(double DepthM, double HeightM, bool bLarge)
		{
			FStandProfile Pr;
			Pr.bLarge = bLarge;
			auto Add = [&](double A, double Z, ESurf S, int32 Band = -1, bool bGround = false) { Pr.P.Add({ A, Z, bGround, false }); Pr.Surf.Add(S); Pr.Band.Add(Band); };
			auto Rake = [&](double& A, double& Z, double D, double Slope, int32 b)
			{
				Pr.BandA0.Add(A);
				Add(A, Z, ESurf::Rake, b);
				A += D; Z += D * Slope;
				Pr.BandA1.Add(A);
				Pr.BandRows.Add(FMath::Max(1, FMath::RoundToInt(D / StandRowM)));
			};
			double A = 0.0, Z = 0.0;
			if (bLarge)
			{
				constexpr double FrontUp = 2.4, Walk = 1.4, Ledge = 2.0, Lip = 0.6, Fascia = 1.1, Recess = 3.8, Crown = 1.3, Press = 3.2, Cap = 0.9;
				const int32 Bands = HeightM >= 26.0 ? 3 : HeightM >= 13.0 ? 2 : 1;
				const bool bPress = HeightM >= 26.0;
				static const double Slopes[3] = { 0.5, 0.58, 0.66 };
				static const double Shares[3][3] = { { 1.0, 0.0, 0.0 }, { 0.6, 0.4, 0.0 }, { 0.45, 0.3, 0.25 } };
				const double FixedUp = FrontUp + (Bands - 1) * (Fascia + Recess) + Crown + (bPress ? Press + Cap : 0.0);
				const double FixedDeep = Walk + (Bands - 1) * (Ledge + Lip) + (bPress ? 1.0 : 0.0) + 2.0;
				const double Rise = FMath::Max(HeightM - FixedUp, 2.0);
				double Weighted = 0.0;
				for (int32 b = 0; b < Bands; ++b) Weighted += Slopes[b] * Shares[Bands - 1][b];
				double Deep = Rise / Weighted, Steeper = 1.0;
				const double Room = FMath::Max(DepthM - FixedDeep, 6.0);
				if (Deep > Room) { Steeper = FMath::Min(Deep / Room, 0.8 / Slopes[Bands - 1]); Deep = Room; }
				Add(0.0, 0.0, ESurf::Front, -1, true);
				Add(0.0, FrontUp, ESurf::Walk);
				A = Walk; Z = FrontUp;
				for (int32 b = 0; b < Bands; ++b)
				{
					Rake(A, Z, Deep * Shares[Bands - 1][b], Slopes[b] * Steeper, b);
					if (b + 1 == Bands) break;
					Add(A, Z, ESurf::Fascia); Z += Fascia;
					Add(A, Z, ESurf::Walk); A += Ledge;
					Add(A, Z, Bands == 3 && b == 1 ? ESurf::Glass : ESurf::Recess); Z += Recess;
					Add(A, Z, ESurf::Walk); A += Lip;
				}
				Add(A, Z, ESurf::Fascia); Z += Crown;
				if (bPress)
				{
					Add(A, Z, ESurf::Walk); A += 1.0;
					Add(A, Z, ESurf::Glass); Z += Press;
					Add(A, Z, ESurf::Fascia); Z += Cap;
				}
			}
			else
			{
				constexpr double FrontUp = 0.7, Walk = 0.5, Slope = 0.5, Rail = 1.1;
				const double Deep = FMath::Clamp((HeightM - FrontUp - Rail) / Slope, 2.0, FMath::Max(DepthM - Walk - 0.4, 2.0));
				Add(0.0, 0.0, ESurf::Front, -1, true);
				Add(0.0, FrontUp, ESurf::Walk);
				A = Walk; Z = FrontUp;
				Rake(A, Z, Deep, Slope, 0);
				Add(A, Z, ESurf::Fascia); Z += Rail;
			}
			Pr.TopA = A; Pr.TopZ = Z;
			Add(A, Z, ESurf::Deck);
			Pr.P.Add({ 0.0, Z, false, true }); Pr.Surf.Add(ESurf::Back); Pr.Band.Add(-1);
			Pr.P.Add({ 0.0, 0.0, true, true });
			return Pr;
		}

		/** What every builder below needs: the tile, its writers and its random numbers. */
		struct FBuilder
		{
			const OsdsTileDetail::FContext& X;
			const FOsdsVenueTile& V;
			FCounts& Out;
			VM::FWriter Solid, Seen;
			TSharedRef<const OsdsTileDetail::FGroundPlan> Plan;
			TArray<OsdsTrackDetail::FSeamOverhang> Overhangs; // roads whose next tile's end leans back over this one

			FBuilder(const OsdsTileDetail::FContext& InX, const FOsdsVenueTile& InV, FCounts& InOut)
				: X(InX), V(InV), Out(InOut), Solid{ InX.B.Layer(EOsdsTileLayer::Props) }, Seen{ InX.B.Layer(EOsdsTileLayer::Scenery) },
				  Plan(OsdsTileDetail::GroundPlan(InX)), Overhangs(OsdsTrackDetail::SeamOverhangs(InX.B.Roads)) {}

			bool Here(const FVector2d& P) const { return P.X >= 0.0 && P.Y >= 0.0 && P.X < X.Side && P.Y < X.Side; }
			double Ground(const FVector2d& P) const
			{
				const FVector2d In(FMath::Clamp(P.X, 0.0, X.Side), FMath::Clamp(P.Y, 0.0, X.Side));
				return X.B.TerrainN > 0 ? X.B.TerrainHeightAt(In) : X.Data.HeightAtUnit(In / X.Side);
			}
			static FVector3d Pt(const FVector2d& P, double Z) { return FVector3d(P.X, P.Y, Z); }
			/** On a carriageway of this tile, or on one the next tile lays back over this tile's edge. */
			bool OnRoad(const FVector2d& P, double MarginM) const
			{
				FOsdsRoadHit Hit;
				if (X.B.Roads.FindCarriageway(P, Hit, INDEX_NONE, MarginM) || X.B.Roads.OnRacingNextDoor(P, MarginM)) return true;
				double Lateral = 0.0;
				return Overhangs.ContainsByPredicate([&](const OsdsTrackDetail::FSeamOverhang& E) { return E.Covers(P, MarginM, Lateral); });
			}
			/** Within MarginM of a racing surface's edge (PitM of a pit lane's middle) where it lies over this tile from the next one. */
			bool ByTrackOverhang(const FVector2d& P, double MarginM, double PitM) const
			{
				double Lateral = 0.0;
				return Overhangs.ContainsByPredicate([&](const OsdsTrackDetail::FSeamOverhang& E)
				{
					const FOsdsRibbon& R = X.B.Roads.Ribbons[E.Ribbon];
					return R.bTrack && E.Covers(P, R.bPit ? PitM - E.HalfW : MarginM, Lateral);
				});
			}
			bool InStand(const FVector2d& P) const
			{
				return V.Stands.ContainsByPredicate([&](const FOsdsVenueShape& S) { return S.Box.IsInside(P) && InRing(S.P, P); });
			}
			/** Free ground for a thing about RadiusM across: no road, building, stand or water there, and clear of the racing. */
			bool Free(const FVector2d& P, double RadiusM, double RacingM) const
			{
				return Here(P) && !OnRoad(P, RadiusM + 0.4) && RacingEdgeM(X.B.Roads, P, RacingM + RadiusM + 1.0) >= RacingM + RadiusM
					&& !InStand(P) && !Plan->Walls().Contains(P) && !(X.IsWater && X.IsWater(P));
			}
			/** A place for a person (AOsdsPeople), Z the ground under the feet. */
			void Person(const FVector2d& P, double Z, const FVector2d& Front, uint32 H, bool bOnStand)
			{
				FOsdsPersonSpot& Q = X.B.PeopleSpots.AddDefaulted_GetRef();
				Q.Kind = EOsdsPersonSpot::Venue;
				Q.LocationCm = FVector(P.X * 100.0, P.Y * 100.0, Z * 100.0);
				Q.YawDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(Front.Y, Front.X)) + 40.0 * (VM::Unit(VM::Mix(H, 41u)) - 0.5));
				Q.Rank = static_cast<float>(0.999 * VM::Unit(VM::Mix(H, 42u)));
				Q.Hash = H;
				Q.bOnStand = bOnStand;
				if (!bOnStand) Q.Back = FVector2f(-Front);
				++PeopleSpots;
			}
			/** Nobody stands where a vehicle was parked after the fence went up. */
			void ClearPeople()
			{
				X.B.PeopleSpots.RemoveAll([this](const FOsdsPersonSpot& Q)
				{
					return X.B.VenueInstances.ContainsByPredicate([&Q](const FOsdsVenueInstance& I)
					{
						if (I.Kind < EOsdsVenueMesh::TyreWall || I.Kind == EOsdsVenueMesh::LowFencePosts) return false; // seats and fences
						const double Reach = I.Kind >= EOsdsVenueMesh::HaulerWhite ? 1200.0 : I.Kind >= EOsdsVenueMesh::MotorhomeWhite ? 650.0 : I.Kind == EOsdsVenueMesh::TyreWall ? 200.0 : 380.0;
						return FVector::DistSquaredXY(I.LocationCm, Q.LocationCm) < Reach * Reach;
					});
				});
			}
			int32 PeopleSpots = 0;
			void Instance(EOsdsVenueMesh Kind, const FVector2d& P, double Z, const FVector2d& Along, double ScaleX = 1.0, double PitchDeg = 0.0, double ScaleZ = 1.0) const
			{
				FOsdsVenueInstance I;
				I.Kind = Kind;
				I.LocationCm = FVector(P.X * 100.0, P.Y * 100.0, Z * 100.0);
				I.YawDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(Along.Y, Along.X)));
				I.PitchDeg = static_cast<float>(PitchDeg);
				I.Scale = FVector3f(static_cast<float>(ScaleX), 1.f, static_cast<float>(ScaleZ));
				X.B.VenueInstances.Add(I);
			}

			/** A model of a prop kind (data/carla/props.json: "venue_*", or the "yard_*" set) standing on the ground at P, its front toward Front. */
			bool Prop(const TCHAR* Kind, const FVector2d& P, const FVector2d& Front, uint32 Hash, double CullM = 0.0) const
			{
				if (CVarDress.GetValueOnAnyThread() == 0 || !Here(P)) return false;
				const int32 Entry = OsdsStreetProps::EntryFor(Kind, Hash);
				if (Entry == INDEX_NONE) return false;
				const FOsdsCarlaEntry& E = OsdsCarlaCatalog::Entries()[Entry];
				if (!Free(P, FMath::Max(0.45, E.RadiusM), SolidClearM)) return false;
				FOsdsPropInstance I;
				I.Entry = Entry;
				I.LocationCm = FVector(P.X * 100.0, P.Y * 100.0, Ground(P) * 100.0 + OsdsStreetProps::BaseOffsetCm(Entry));
				I.YawDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(Front.Y, Front.X)) + E.YawDeg);
				I.CullM = static_cast<float>(CullM);
				X.B.PropInstances.Add(I);
				++Out.Props;
				return true;
			}
			void Dressing();
			void PaddockThings(int32 Placed);

			void Stand(const TArray<FVector2d>& Ring, double HeightM, uint32 Seed);
			void SweptStand(const TArray<FVector2d>& Ring, double HeightM, uint32 Seed);
			void StandRun(FStandRun Run, double HeightM, uint32 Seed);
			void Stands();
			void Garage(const TArray<FVector2d>& Ring, double HeightM, uint32 Seed);
			void Garages();
			void Walls();
			void RuleRails();
			void Fences();
			void Vehicles();
			void Paddock();
			void Rail(const FVector2d& A, const FVector2d& B);
			/** Za and Zb: the height of its foot at A and B. */
			void Wall(const FVector2d& A, const FVector2d& B, double Za, double Zb, double HighM, double HalfM);
		};

		void FBuilder::Stand(const TArray<FVector2d>& Ring, double HeightM, uint32 Seed)
		{
			TArray<FVector2d> Points;
			const TArray<FVector2d>* Track = &V.Course;
			if (V.Course.IsEmpty())
			{
				for (const FOsdsRibbon& R : X.B.Roads.Ribbons) if (R.bTrack && !R.bPit) for (const FOsdsRibbonStation& S : R.St) Points.Add(S.C);
				Track = &Points;
			}
			const TArray<FStandColumn> Columns = PlanStand(Ring, *Track, !V.Course.IsEmpty(), V.HalfWidthM, VM::BlockWideM);
			if (Columns.IsEmpty()) return;
			double Deepest = 0.0;
			for (const FStandColumn& C : Columns) Deepest = FMath::Max(Deepest, C.DepthM);
			const int32 N = Columns.Num();
			const bool bLarge = Deepest >= 14.0 && N >= 8;
			const double WalkM = bLarge ? 1.4 : 0.4, FrontUp = bLarge ? 2.4 : 0.7;
			// The outline's height is the top of everything: the box or roof above the rows takes its part.
			const double OverM = bLarge ? 5.5 : 0.0;
			int32 MaxBlocks = HeightM > 6.0 ? FMath::Max(1, FMath::FloorToInt((HeightM - FrontUp - OverM) / VM::BlockUpM)) : 16; // 16: 64 rows (estimate)
			MaxBlocks = FMath::Min(MaxBlocks, 24);
			const bool bRoof = bLarge && !V.bOval; // a roof over a road course's main stand, a press box over an oval's (estimate)
			const FLinearColor Grey = VM::Rgb(146, 145, 141), Dark = VM::Rgb(82, 84, 87), White = VM::Rgb(206, 206, 202), Steel = VM::Rgb(150, 154, 157), Glass = VM::Rgb(28, 34, 38);
			Seen.Seed = Solid.Seed = static_cast<float>(VM::Unit(Seed));
			const double Fill = FMath::Clamp(static_cast<double>(CVarCrowd.GetValueOnAnyThread()), 0.0, 1.0);
			const double pFull = FMath::Pow(Fill, 1.5), pHalf = FMath::Min(1.0, pFull + 1.5 * Fill * (1.0 - Fill));

			for (int32 i = 0; i < N; ++i)
			{
				FStandColumn C = Columns[i];
				// The mapped outline may reach nearer the racing than a wall and a walkway allow: the stand begins behind them.
				for (int32 k = 0; k < 3; ++k)
				{
					const double Short = StandClearM - RacingEdgeM(X.B.Roads, C.Front, StandClearM + 1.0);
					if (Short <= 0.05) break;
					C.Front += C.Away * (Short + 0.05);
					C.DepthM -= Short + 0.05;
				}
				if (!Here(C.Front + C.Away * FMath::Min(1.0, C.DepthM))) continue; // its own tile draws it
				const bool bBox = bLarge && !bRoof && FMath::Abs(i - 0.5 * (N - 1)) < 0.24 * N;
				const double BackM = bBox ? 7.5 : 1.2;
				const int32 Blocks = FMath::Min(MaxBlocks, FMath::FloorToInt((C.DepthM - WalkM - BackM) / VM::BlockDeepM + 0.2));
				if (Blocks < 1) continue;
				const double RowsM = Blocks * VM::BlockDeepM;
				bool bClear = true;
				for (double D = 0.0; D <= WalkM + RowsM && bClear; D += 4.0) bClear = !OnRoad(C.Front + C.Away * D, 0.8);
				if (!bClear || RacingEdgeM(X.B.Roads, C.Front, StandClearM) < StandClearM - 0.5) continue;

				const FVector2d Al(C.Away.Y, -C.Away.X); // the block's +x, with its +y away from the track
				const double HalfW = 0.5 * VM::BlockWideM + 0.06;
				const double Base = Ground(C.Front), Z0 = Base + FrontUp, TopZ = Z0 + Blocks * VM::BlockUpM;
				auto P = [&](double Side, double Deep, double Z) { return Pt(C.Front + Al * (Side * HalfW) + C.Away * Deep, Z); };
				auto Foot = [&](double Side, double Deep) { const FVector2d Q = C.Front + Al * (Side * HalfW) + C.Away * Deep; return Pt(Q, FMath::Min(Ground(Q), Base) - 0.4); };
				const FVector3d To(-C.Away.X, -C.Away.Y, 0.0), Back(C.Away.X, C.Away.Y, 0.0), End(Al.X, Al.Y, 0.0), Up(0, 0, 1);
				const double R0 = WalkM, R1 = WalkM + RowsM;

				// The seats and the people.
				for (int32 b = 0; b < Blocks; ++b)
				{
					const double Roll = VM::Unit(VM::Mix(VM::Mix(Seed, static_cast<uint32>(i)), static_cast<uint32>(b)));
					const uint32 Which = VM::Mix(Seed + static_cast<uint32>(b), static_cast<uint32>(i) + 77u) % 3u;
					const EOsdsVenueMesh Kind = Roll < pFull ? static_cast<EOsdsVenueMesh>(static_cast<uint8>(EOsdsVenueMesh::SeatsFullA) + Which)
						: Roll < pHalf ? EOsdsVenueMesh::SeatsHalf : EOsdsVenueMesh::SeatsEmpty;
					Instance(Kind, C.Front + C.Away * (R0 + b * VM::BlockDeepM), Z0 + b * VM::BlockUpM, Al);
					++Out.SeatBlocks;
				}
				// The front: a wall with a walkway behind it; the rake's underside; the top rail.
				Solid.Quad(Foot(-1, 0), Foot(1, 0), P(1, 0, Z0 + 0.9), P(-1, 0, Z0 + 0.9), To, bLarge ? White : Steel, VK::Trim);
				Seen.Quad(P(1, 0, Z0), P(-1, 0, Z0), P(-1, 0, Z0 + 0.9), P(1, 0, Z0 + 0.9), Back, Grey, VK::Trim);
				Seen.Quad(P(-1, 0, Z0), P(1, 0, Z0), P(1, R0, Z0), P(-1, R0, Z0), Up, Grey, VK::Trim);
				Seen.Quad(P(-1, R0, Z0 - 0.15), P(1, R0, Z0 - 0.15), P(1, R1, TopZ - 0.15), P(-1, R1, TopZ - 0.15), Back * VM::BlockUpM - Up * VM::BlockDeepM, Dark, VK::Trim);
				Seen.Quad(P(1, R1, TopZ - 0.3), P(-1, R1, TopZ - 0.3), P(-1, R1, TopZ + 1.1), P(1, R1, TopZ + 1.1), Back, bLarge ? White : Steel, VK::Trim);
				Seen.Quad(P(-1, R1, TopZ), P(1, R1, TopZ), P(1, R1, TopZ + 1.1), P(-1, R1, TopZ + 1.1), To, Grey, VK::Trim);
				// The back: a concourse storey of solid wall under a large stand, and the frame that carries the rows.
				if (bLarge)
				{
					const double WallZ = FMath::Min(Base + 4.4, TopZ - 0.4);
					Solid.Quad(Foot(1, R1), Foot(-1, R1), P(-1, R1, WallZ), P(1, R1, WallZ), Back, Grey, VK::Trim);
					const FVector2d Door = C.Front + C.Away * (R1 + 0.02);
					if (i % 3 == 1) Seen.Box(Pt(Door, Ground(Door) - 0.1), Al, 1.5, 0.02, 2.9, VM::Rgb(34, 36, 38), VK::Trim, 2u);
					Seen.Box(Pt(C.Front + C.Away * R1, WallZ), Al, HalfW, 0.18, 0.4, Steel, VK::Metal, 51u);
				}
				for (double Deep = R1; Deep > R0 + 2.0; Deep -= bLarge ? 8.0 : 5.0)
				{
					const FVector2d Q = C.Front - Al * HalfW + C.Away * Deep;
					const double Under = Z0 + (Deep - R0) * VM::BlockUpM / VM::BlockDeepM - 0.2, Low = Ground(Q) - 0.3;
					if (Under - Low < 0.8) break;
					Seen.Box(Pt(Q, Low), Al, bLarge ? 0.2 : 0.06, bLarge ? 0.25 : 0.06, Under - Low, Steel, VK::Metal, 15u);
				}
				// The open ends are closed with a wall on a large stand.
				for (const double Side : { -1.0, 1.0 })
				{
					if (!(Side < 0.0 ? C.bFirst : C.bLast) && !(V.Course.IsEmpty() && (i == 0 || i == N - 1))) continue;
					if (bLarge) Seen.Quad(Foot(Side, R0), Foot(Side, R1), P(Side, R1, TopZ + 1.1), P(Side, R0, Z0 + 0.9), End * Side, Grey, VK::Trim);
					Seen.Quad(P(Side, R0, Z0 + 0.1), P(Side, R1, TopZ + 0.1), P(Side, R1, TopZ + 1.1), P(Side, R0, Z0 + 1.1), End * Side, Steel, VK::Trim);
					Seen.Quad(P(Side, R0, Z0 + 0.1), P(Side, R1, TopZ + 0.1), P(Side, R1, TopZ + 1.1), P(Side, R0, Z0 + 1.1), End * -Side, Steel, VK::Trim);
				}
				if (bBox)
				{
					// The press box and suites: glass toward the track under a deep white eave.
					const double B0 = R1 + 0.1, B1 = R1 + 7.0, Lo = TopZ, Hi = TopZ + 5.0;
					Seen.Quad(P(-1, B0, Lo), P(1, B0, Lo), P(1, B0, Lo + 1.5), P(-1, B0, Lo + 1.5), To, White, VK::Trim);
					Seen.Quad(P(-1, B0, Lo + 1.5), P(1, B0, Lo + 1.5), P(1, B0, Hi - 0.7), P(-1, B0, Hi - 0.7), To, Glass, VK::Railing);
					Seen.Box(Pt(C.Front - Al * HalfW + C.Away * (B0 - 0.05), Lo + 1.5), Al, 0.07, 0.06, Hi - Lo - 2.2, White, VK::Trim, 13u);
					Seen.Quad(P(-1, B0 - 1.6, Hi - 0.7), P(1, B0 - 1.6, Hi - 0.7), P(1, B0 - 1.6, Hi), P(-1, B0 - 1.6, Hi), To, White, VK::Trim);
					Seen.Quad(P(-1, B0 - 1.6, Hi - 0.7), P(1, B0 - 1.6, Hi - 0.7), P(1, B0, Hi - 0.7), P(-1, B0, Hi - 0.7), -Up, White, VK::Trim);
					Seen.Quad(P(-1, B0 - 1.6, Hi), P(1, B0 - 1.6, Hi), P(1, B1, Hi), P(-1, B1, Hi), Up, White, VK::Trim);
					Seen.Quad(P(1, B1, Lo - 0.6), P(-1, B1, Lo - 0.6), P(-1, B1, Hi), P(1, B1, Hi), Back, White, VK::Trim);
					Seen.Quad(P(-1, B0, Lo - 0.6), P(1, B0, Lo - 0.6), P(1, B1, Lo - 0.6), P(-1, B1, Lo - 0.6), -Up, Dark, VK::Trim);
					const FVector2d Leg = C.Front - Al * HalfW + C.Away * (B1 - 0.4);
					Seen.Box(Pt(Leg, Ground(Leg) - 0.3), Al, 0.3, 0.3, Lo - 0.6 - Ground(Leg) + 0.3, Steel, VK::Metal, 15u);
					for (const double Side : { -1.0, 1.0 })
					{
						if (FMath::Abs(i + Side - 0.5 * (N - 1)) < 0.24 * N && !(Side < 0.0 ? C.bFirst : C.bLast)) continue;
						Seen.Quad(P(Side, B0, Lo - 0.6), P(Side, B1, Lo - 0.6), P(Side, B1, Hi), P(Side, B0, Hi), End * Side, White, VK::Trim);
					}
				}
				else if (bRoof)
				{
					// A thin roof out over the upper rows, carried by posts behind.
					const double F0 = FMath::Max(R0, R1 - FMath::Min(0.6 * RowsM, 14.0)), Zb = TopZ + 4.2, Zf = TopZ + 5.0;
					Seen.Quad(P(-1, F0, Zf), P(1, F0, Zf), P(1, R1 + 0.8, Zb), P(-1, R1 + 0.8, Zb), Up, White, VK::Trim);
					Seen.Quad(P(-1, F0, Zf - 0.25), P(1, F0, Zf - 0.25), P(1, R1 + 0.8, Zb - 0.25), P(-1, R1 + 0.8, Zb - 0.25), -Up, Grey, VK::Trim);
					Seen.Quad(P(-1, F0, Zf - 0.25), P(1, F0, Zf - 0.25), P(1, F0, Zf), P(-1, F0, Zf), To, White, VK::Trim);
					if (i % 2 == 0) Seen.Box(Pt(C.Front - Al * HalfW + C.Away * R1, TopZ - 0.2), Al, 0.14, 0.14, Zb - TopZ, Steel, VK::Metal, 15u);
				}
				// Trees and shrubs keep out of it.
				auto Flat = [&](double Side, double Deep) { return C.Front + Al * (Side * HalfW) + C.Away * Deep; };
				X.B.AddBuildingFootprint({ Flat(-1, 0), Flat(1, 0), Flat(1, R1), Flat(-1, R1) }, Base - 0.5, TopZ + OverM);
				++Out.StandColumns;
			}
		}

		void FBuilder::SweptStand(const TArray<FVector2d>& Ring, double HeightM, uint32 Seed)
		{
			TArray<FVector2d> Points;
			const TArray<FVector2d>* Track = &V.Course;
			if (V.Course.IsEmpty())
			{
				for (const FOsdsRibbon& R : X.B.Roads.Ribbons) if (R.bTrack && !R.bPit) for (const FOsdsRibbonStation& S : R.St) Points.Add(S.C);
				Track = &Points;
			}
			TArray<FStandRun> Runs = PlanStandRuns(Ring, *Track, !V.Course.IsEmpty(), V.HalfWidthM, StandStepM);
			for (int32 r = 0; r < Runs.Num(); ++r) StandRun(MoveTemp(Runs[r]), HeightM, VM::Mix(Seed, static_cast<uint32>(r)));
		}

		void FBuilder::StandRun(FStandRun Run, double HeightM, uint32 Seed)
		{
			TArray<FStandStation>& G = Run.Stations;
			// A plain outline (a bleacher by a road course) may reach nearer the racing than a wall and a walkway allow.
			if (!Run.bCourse)
			{
				for (FStandStation& St : G)
				{
					for (int32 k = 0; k < 3; ++k)
					{
						const double Short = StandClearM - RacingEdgeM(X.B.Roads, St.Front, StandClearM + 1.0);
						if (Short <= 0.05) break;
						St.Front += St.Away * (Short + 0.05);
						St.DepthM -= Short + 0.05;
					}
				}
			}
			const int32 N = G.Num();
			if (N < 2) return;
			const bool bClosed = Run.bClosed;
			TArray<double> Sorted;
			for (const FStandStation& St : G) Sorted.Add(St.DepthM);
			Sorted.Sort();
			const double Deep = FMath::Min(Sorted[FMath::FloorToInt(0.25 * (N - 1))], MaxStandDepthM);
			const double Length = Run.LengthM();
			if (Deep < VM::BlockDeepM) return;
			const bool bLarge = Deep >= 14.0 && Length >= 40.0;
			// The card's height is the top of the stand; without one, about half its depth (estimate).
			const double High = HeightM > 6.0 ? FMath::Min(HeightM, 60.0) : bLarge ? FMath::Clamp(0.5 * Deep, 9.0, 24.0) : FMath::Clamp(0.45 * Deep, 1.8, 7.0);
			const FStandProfile Pr = MakeProfile(Deep, High, bLarge);
			const int32 Bands = Pr.BandRows.Num();

			// Every station's share of the profile (short ones at the ends shrink it), its rear and its arcs: all from the run
			// alone, so a tile and its neighbour agree on every point they share.
			auto Wrap = [&](int32 i) { return bClosed ? (i % N + N) % N : FMath::Clamp(i, 0, N - 1); };
			TArray<double> Sc, Rear, Arc;
			TArray<double> BandArc[3];
			Sc.SetNum(N); Rear.SetNum(N); Arc.SetNum(N);
			for (int32 i = 0; i < N; ++i)
			{
				double S = 0.0, R = 0.0;
				for (int32 o = -3; o <= 3; ++o) S += FMath::Clamp(G[Wrap(i + o)].DepthM / Deep, 0.0, 1.0) / 7.0;
				for (int32 o = -2; o <= 2; ++o) R += G[Wrap(i + o)].DepthM / 5.0;
				Sc[i] = S;
				Rear[i] = FMath::Clamp(R, Pr.TopA * S + (bLarge ? 1.0 : 0.3), MaxStandDepthM + 2.0);
			}
			for (int32 b = 0; b < Bands; ++b) BandArc[b].SetNum(N);
			Arc[0] = 0.0;
			for (int32 b = 0; b < Bands; ++b) BandArc[b][0] = 0.0;
			for (int32 i = 1; i < N; ++i)
			{
				Arc[i] = Arc[i - 1] + FVector2d::Distance(G[i - 1].Front, G[i].Front);
				for (int32 b = 0; b < Bands; ++b)
				{
					const double Mid = 0.5 * (Pr.BandA0[b] + Pr.BandA1[b]);
					BandArc[b][i] = BandArc[b][i - 1] + FVector2d::Distance(G[i - 1].Front + G[i - 1].Away * Mid * Sc[i - 1], G[i].Front + G[i].Away * Mid * Sc[i]);
				}
			}
			double BandClose[3] = { 0.0, 0.0, 0.0 };
			for (int32 b = 0; b < Bands; ++b)
			{
				const double Mid = 0.5 * (Pr.BandA0[b] + Pr.BandA1[b]);
				BandClose[b] = BandArc[b][N - 1] + FVector2d::Distance(G[N - 1].Front + G[N - 1].Away * Mid * Sc[N - 1], G[0].Front + G[0].Away * Mid * Sc[0]);
			}
			const int32 Spans = bClosed ? N : N - 1;
			auto Present = [&](int32 k) { return (bClosed || (k >= 0 && k < Spans)) && Sc[Wrap(k)] >= 0.35 && Sc[Wrap(k + 1)] >= 0.35; };

			// A station somewhere on a span: the closing span of a closed run carries its arcs on past the lap.
			struct FSt { FVector2d F, D, T; double Sc = 1.0, Rear = 0.0, Arc = 0.0, Z = 0.0; double BandArc[3] = { 0.0, 0.0, 0.0 }; };
			auto At = [&](int32 k, double T)
			{
				const int32 i = Wrap(k), j = Wrap(k + 1);
				const double Lap = (bClosed && j == 0) ? Length : 0.0;
				FSt S;
				S.F = FMath::Lerp(G[i].Front, G[j].Front, T);
				S.D = FMath::Lerp(G[i].Away, G[j].Away, T).GetSafeNormal();
				S.T = (G[j].Front - G[i].Front).GetSafeNormal();
				S.Sc = FMath::Lerp(Sc[i], Sc[j], T);
				S.Rear = FMath::Lerp(Rear[i], Rear[j], T);
				S.Arc = FMath::Lerp(Arc[i], Arc[j] + Lap, T);
				for (int32 b = 0; b < Bands; ++b)
				{
					S.BandArc[b] = FMath::Lerp(BandArc[b][i], (bClosed && j == 0) ? BandClose[b] : BandArc[b][j], T);
				}
				// The card's width is the racing surface's; where the mapped surface is wider (an apron, a wide pit
				// exit: Bristol, Martinsville) the stand begins behind the wall and walkway all the same.
				for (int32 Try = 0; Try < 3; ++Try)
				{
					const double Short = StandClearM - RacingEdgeM(X.B.Roads, S.F, StandClearM + 1.0);
					if (Short <= 0.05) break;
					S.F += S.D * (Short + 0.05);
					S.Rear = FMath::Max(S.Rear - (Short + 0.05), Pr.TopA * S.Sc + 0.3);
				}
				// On this tile (a cut at its edge lies on the edge both tiles share).
				S.Z = X.B.TerrainN > 0 ? StandBaseM(X.B, S.F) : Ground(S.F);
				return S;
			};

			// The spans on this tile, cut at its edges, in pieces that share their vertices.
			struct FPiece { TArray<FSt> St; bool bStartCap = false, bEndCap = false; };
			TArray<FPiece> Pieces;
			int32 LastSpan = INDEX_NONE;
			bool bLastWhole = false;
			for (int32 k = 0; k < Spans; ++k)
			{
				if (!Present(k)) { LastSpan = INDEX_NONE; continue; }
				double T0 = 0.0, T1 = 1.0;
				const FVector2d A = G[Wrap(k)].Front, B = G[Wrap(k + 1)].Front;
				if (!OsdsTrackDetail::ClipToSquare(A, B, X.Side, T0, T1) || T1 - T0 < 1e-9) { LastSpan = INDEX_NONE; continue; }
				const bool bJoins = LastSpan == k - 1 && bLastWhole && T0 <= 1e-9;
				if (!bJoins)
				{
					FPiece& P = Pieces.AddDefaulted_GetRef();
					P.St.Add(At(k, T0));
					P.bStartCap = T0 <= 1e-9 && !Present(k - 1);
				}
				FPiece& P = Pieces.Last();
				P.St.Add(At(k, T1));
				P.bEndCap = T1 >= 1.0 - 1e-9 && !Present(k + 1);
				LastSpan = k;
				bLastWhole = T1 >= 1.0 - 1e-9;
			}
			if (Pieces.IsEmpty()) return;

			const FLinearColor Grey = VM::Rgb(150, 149, 145), Dark = VM::Rgb(40, 42, 46), White = VM::Rgb(210, 210, 206), Steel = VM::Rgb(150, 154, 157), Glass = VM::Rgb(28, 34, 40);
			static const FColor SeatColours[4] = { FColor(40, 58, 96), FColor(72, 74, 78), FColor(116, 38, 36), FColor(52, 86, 140) };
			const FLinearColor Seat = FLinearColor::FromSRGBColor(SeatColours[VM::Mix(Seed, 5u) % 4u]);
			const float SeedF = static_cast<float>(VM::Unit(Seed));
			const float Fill = FMath::Clamp(CVarCrowd.GetValueOnAnyThread(), 0.f, 1.f);
			Seen.Seed = Solid.Seed = SeedF;
			FOsdsMeshData& Crowd = X.B.Layer(EOsdsTileLayer::Crowd);
			const FVector2D Off(FOsdsMeshData::AcrossOffRoad, 0.0);

			auto Point = [&](const FProfilePt& Pt, const FSt& S, double& OutA)
			{
				OutA = Pt.bRear ? S.Rear : Pt.A * S.Sc;
				const FVector2d Q = S.F + S.D * OutA;
				const double Z = Pt.bGround ? FMath::Min(Ground(Q), S.Z) - 0.6 : S.Z + Pt.Z * S.Sc;
				return FVector3d(Q.X, Q.Y, Z);
			};
			auto Look = [&](ESurf Surf, FLinearColor& C, float& Kind)
			{
				Kind = VK::Trim;
				switch (Surf)
				{
				case ESurf::Front: C = bLarge ? White : Steel; Kind = bLarge ? VK::Trim : VK::Metal; break;
				case ESurf::Fascia: C = bLarge ? White : Steel; Kind = bLarge ? VK::Trim : VK::Metal; break;
				case ESurf::Recess: C = Dark; break;
				case ESurf::Glass: C = Glass; Kind = VK::Railing; break;
				case ESurf::Back: C = bLarge ? Grey : Steel; Kind = bLarge ? VK::Trim : VK::Metal; break;
				default: C = Grey; break;
				}
			};
			auto Vertex = [&](FOsdsMeshData& M, const FVector3d& P, const FVector3d& Nrm, const FLinearColor& C, const FVector2D& Uv0, const FVector2D& Uv1, const FVector2D& Uv2)
			{
				while (M.UV2.Num() < M.Positions.Num()) M.UV2.Add(Off);
				const int32 I = M.Add(FVector(P * 100.0), FVector(Nrm), C, Uv0, Uv1);
				M.UV2.Add(Uv2);
				return I;
			};

			for (const FPiece& Piece : Pieces)
			{
				const int32 M = Piece.St.Num();
				for (int32 k = 0; k + 1 < Pr.P.Num(); ++k)
				{
					const ESurf Surf = Pr.Surf[k];
					const int32 Band = Pr.Band[k];
					FOsdsMeshData& Mesh = Surf == ESurf::Rake ? Crowd : Surf == ESurf::Front ? Solid.M : Seen.M;
					FLinearColor C = Seat;
					float Kind = VK::Trim;
					if (Surf != ESurf::Rake) Look(Surf, C, Kind);
					TArray<int32> I0, I1;
					TArray<FVector3d> Facing; // per station: a stand that wraps round the track faces every way in one piece
					for (const FSt& S : Piece.St)
					{
						double A0 = 0.0, A1 = 0.0;
						const FVector3d P0 = Point(Pr.P[k], S, A0), P1 = Point(Pr.P[k + 1], S, A1);
						const double Da = A1 - A0, Dz = P1.Z - P0.Z;
						const FVector2d N2 = FVector2d(-Dz, Da).GetSafeNormal();
						const FVector3d Nrm(S.D.X * N2.X, S.D.Y * N2.X, N2.Y);
						Facing.Add(Nrm);
						if (Surf == ESurf::Rake)
						{
							const double Rows = Pr.BandRows[Band], Span = FMath::Max(Pr.BandA1[Band] - Pr.BandA0[Band], 0.1);
							const double U = S.BandArc[Band] / OsdsVenueMeshes::SeatM;
							const FVector2D Uv1(SeedF, Fill), Uv2(Band, Rows);
							I0.Add(Vertex(Mesh, P0, Nrm, C, FVector2D(U, (Pr.P[k].A - Pr.BandA0[Band]) / Span * Rows), Uv1, Uv2));
							I1.Add(Vertex(Mesh, P1, Nrm, C, FVector2D(U, (Pr.P[k + 1].A - Pr.BandA0[Band]) / Span * Rows), Uv1, Uv2));
						}
						else
						{
							// The building material's coordinates: metres along, and 2 m plus metres round the section.
							const FVector2D Uv1(Kind, SeedF);
							I0.Add(Vertex(Mesh, P0, Nrm, C, FVector2D(S.Arc, 2.0 + A0 + P0.Z - S.Z), Uv1, Off));
							I1.Add(Vertex(Mesh, P1, Nrm, C, FVector2D(S.Arc, 2.0 + A1 + P1.Z - S.Z), Uv1, Off));
						}
					}
					for (int32 s = 0; s + 1 < M; ++s) Mesh.Quad(I0[s], I0[s + 1], I1[s + 1], I1[s], FVector(Facing[s] + Facing[s + 1]));
					if (Surf == ESurf::Rake && M > 1)
					{
						Out.Seats += FMath::RoundToInt((Piece.St.Last().BandArc[Band] - Piece.St[0].BandArc[Band]) / OsdsVenueMeshes::SeatM * Pr.BandRows[Band] * 22.0 / 24.0);
					}
				}
				// The physical ends: the section down to the ground, face by face.
				for (const int32 End : { 0, 1 })
				{
					if (!(End == 0 ? Piece.bStartCap : Piece.bEndCap)) continue;
					const FSt& S = End == 0 ? Piece.St[0] : Piece.St.Last();
					const FVector3d Out3 = FVector3d(S.T.X, S.T.Y, 0.0) * (End == 0 ? -1.0 : 1.0);
					for (int32 k = 0; k + 1 < Pr.P.Num(); ++k)
					{
						double A0 = 0.0, A1 = 0.0;
						const FVector3d P0 = Point(Pr.P[k], S, A0), P1 = Point(Pr.P[k + 1], S, A1);
						if (A1 - A0 < 0.05) continue;
						auto Down = [&](const FVector3d& P) { return FVector3d(P.X, P.Y, FMath::Min(Ground(FVector2d(P.X, P.Y)), S.Z) - 0.6); };
						Seen.Quad(P0, P1, Down(P1), Down(P0), Out3, bLarge ? Grey : Steel, bLarge ? VK::Trim : VK::Metal);
					}
				}
				// Trees and shrubs keep out of it.
				for (int32 s = 0; s + 1 < M; ++s)
				{
					const FSt &A = Piece.St[s], &B = Piece.St[s + 1];
					X.B.AddBuildingFootprint({ A.F, B.F, B.F + B.D * B.Rear, A.F + A.D * A.Rear }, FMath::Min(A.Z, B.Z) - 0.5, FMath::Max(A.Z, B.Z) + Pr.TopZ);
				}
			}
			// People who stand up in front of the painted crowd: on the walkway and the first rows of the lowest band, a body's
			// width apart and facing the track (how many: estimates; the emptier the stand, the fewer).
			const int32 Rake = Pr.Surf.IndexOfByKey(ESurf::Rake);
			if (Rake != INDEX_NONE && Pr.P.IsValidIndex(Rake + 1) && Fill > 0.f)
			{
				constexpr double AcrossM = 1.1;
				const FProfilePt& R0 = Pr.P[Rake];
				const FProfilePt& R1 = Pr.P[Rake + 1];
				for (const FPiece& Piece : Pieces)
				for (int32 s = 0; s + 1 < Piece.St.Num(); ++s)
				{
					const FSt &A = Piece.St[s], &B = Piece.St[s + 1];
					const double Along = FVector2d::Distance(A.F, B.F);
					const int32 Count = FMath::FloorToInt(Along / AcrossM);
					for (int32 k = 0; k < Count; ++k)
					for (int32 Row = -1; Row < 4; ++Row)
					{
						const uint32 H = VM::Mix(VM::Mix(Seed, 9000u + static_cast<uint32>(FMath::RoundToInt(A.Arc * 10.0))), static_cast<uint32>(k * 8 + Row + 1));
						if (VM::Unit(H) > (Row < 0 ? 0.25 : 0.5) * Fill || PeopleSpots >= OsdsPeople::MaxVenueSpots) continue;
						// On the walkway in front of the band there must be room to stand.
						if (Row < 0 && R0.A < 1.0) continue;
						const double Depth = Row < 0 ? R0.A - 0.5 : R0.A + (Row + 0.5) * StandRowM;
						if (Depth > R1.A - 0.3) continue;
						const double T = (k + 0.3 + 0.4 * VM::Unit(VM::Mix(H, 1u))) / Count, Sc2 = FMath::Lerp(A.Sc, B.Sc, T);
						const double Up = Row < 0 ? R0.Z : FMath::Lerp(R0.Z, R1.Z, (Depth - R0.A) / FMath::Max(R1.A - R0.A, 0.1));
						const FVector2d D = FMath::Lerp(A.D, B.D, T).GetSafeNormal(), P = FMath::Lerp(A.F, B.F, T) + D * (Depth * Sc2);
						if (Here(P)) Person(P, FMath::Lerp(A.Z, B.Z, T) + Up * Sc2, -D, H, true);
					}
				}
			}
			// Group portable toilets on the spectator side of a mapped stand, away from roads and the track.
			if (V.Card.IsValid())
			{
				for (const FPiece& Piece : Pieces)
				{
					for (int32 s = 1; s < Piece.St.Num(); ++s)
					{
						const FSt &A = Piece.St[s - 1], &S = Piece.St[s];
						if (FMath::FloorToInt(A.Arc / 45.0) == FMath::FloorToInt(S.Arc / 45.0)) continue;
						const uint32 H = VM::Mix(Seed, 7000u + static_cast<uint32>(S.Arc / 45.0));
						if (VM::Unit(H) >= 0.4) continue;
						const FVector2d Along = (S.F - A.F).GetSafeNormal();
						const FVector2d Back = S.F + S.D * (S.Rear + 3.0);
						const int32 Count = 2 + static_cast<int32>(VM::Unit(VM::Mix(H, 3u)) * 4.99);
						if (!Free(Back, 0.625 * Count, SolidClearM)) continue;
						for (int32 k = 0; k < Count; ++k)
						{
							const FVector2d P = Back + Along * ((k - 0.5 * (Count - 1)) * 1.25);
							Prop(TEXT("venue_toilet"), P, -S.D, VM::Mix(H, 10u + k));
						}
					}
				}
			}
			++Out.StandRuns;
		}

		void FBuilder::Stands()
		{
			const int32 Mode = CVarStands.GetValueOnAnyThread();
			if (Mode == 0) return;
			auto Build = [&](const TArray<FVector2d>& Ring, double HeightM, uint32 Seed) { if (Mode == 2) Stand(Ring, HeightM, Seed); else SweptStand(Ring, HeightM, Seed); };
			for (const FOsdsVenueShape& S : V.Stands) Build(S.P, S.Feature->HeightM, TextHash(S.Feature->Id));
			// The rows of the tile's own data that say grandstand where no card has them.
			for (const TPair<int32, FOsdsVenueTile::ETake>& T : V.Taken)
			{
				if (T.Value != FOsdsVenueTile::ETake::Stand) continue;
				const FOsdsBuildingRow& Row = X.Data.Buildings[T.Key];
				TArray<FVector2d> Ring;
				FVector2d Mid = FVector2d::ZeroVector;
				for (const FVector2d& P : Row.Ring) { Ring.Add(P * X.Side); Mid += P * X.Side / Row.Ring.Num(); }
				const FBox2d Box(Ring);
				if (V.Stands.ContainsByPredicate([&](const FOsdsVenueShape& S) { return S.Box.Intersect(Box) && (InRing(S.P, Mid) || S.Box.Min.Equals(Box.Min, 6.0)); })) continue;
				Build(Ring, Row.bHeightMeasured ? Row.HeightM : 0.0, VM::Mix(GetTypeHash(X.Data.Id), static_cast<uint32>(T.Key)));
			}
		}

		void FBuilder::Garage(const TArray<FVector2d>& Ring, double HeightM, uint32 Seed)
		{
			FVector2d Middle, Along, Half;
			if (FitRectangle(Ring, Middle, Along, Half) <= 0.0) return;
			double Low = 1e9, High = -1e9;
			for (const FVector2d& P : Ring) { const double Z = Ground(P); Low = FMath::Min(Low, Z); High = FMath::Max(High, Z); }
			const double Tall = FMath::Clamp(HeightM, 4.2, 12.0), Top = High + Tall;
			const FLinearColor Walls[4] = { VM::Rgb(196, 196, 190), VM::Rgb(176, 178, 178), VM::Rgb(188, 180, 164), VM::Rgb(158, 164, 170) };
			const FLinearColor Doors[3] = { VM::Rgb(218, 218, 214), VM::Rgb(120, 126, 132), VM::Rgb(64, 78, 104) };
			const FLinearColor Wall = Walls[VM::Mix(Seed, 1u) % 4u], Door = Doors[VM::Mix(Seed, 2u) % 3u], Open = VM::Rgb(30, 31, 33), Glass = VM::Rgb(28, 34, 38), Trim = VM::Rgb(92, 96, 100);
			Solid.Seed = Seen.Seed = static_cast<float>(VM::Unit(Seed));
			constexpr int32 MaxWallLamps = 8; // a garage
			int32 Lamps = 0;
			double Twice = 0.0;
			for (int32 i = 0, j = Ring.Num() - 1; i < Ring.Num(); j = i++) Twice += Ring[j].X * Ring[i].Y - Ring[i].X * Ring[j].Y;
			for (int32 i = 0; i < Ring.Num(); ++i)
			{
				const FVector2d A = Ring[i], B = Ring[(i + 1) % Ring.Num()], T = (B - A).GetSafeNormal();
				const double Len = FVector2d::Distance(A, B);
				if (Len < 0.2) continue;
				const FVector2d N2 = Twice > 0.0 ? FVector2d(T.Y, -T.X) : FVector2d(-T.Y, T.X);
				const FVector3d N(N2.X, N2.Y, 0.0);
				Solid.Quad(Pt(A, Low - 0.4), Pt(B, Low - 0.4), Pt(B, Top), Pt(A, Top), N, Wall, VK::Trim);
				auto Panel = [&](double S, double Wide, double Z, double Up, double Proud, const FLinearColor& C, float Kind)
				{
					const FVector2d M = A + T * S + N2 * Proud;
					Seen.Quad(Pt(M - T * (0.5 * Wide), Z), Pt(M + T * (0.5 * Wide), Z), Pt(M + T * (0.5 * Wide), Z + Up), Pt(M - T * (0.5 * Wide), Z + Up), N, C, Kind);
				};
				Panel(0.5 * Len, Len, Top - 0.45, 0.45, 0.04, Trim, VK::Trim);
				// Doors along the long sides only: one to every 5 m (a garage stall about 16 ft wide; estimate).
				if (Len < 9.0 || FMath::Abs(FVector2d::DotProduct(T, Along)) < 0.9) continue;
				const int32 Bays = FMath::FloorToInt((Len - 1.0) / 5.0);
				const double Pitch = Len / Bays;
				for (int32 k = 0; k < Bays; ++k)
				{
					const double S = (k + 0.5) * Pitch;
					const double Z = Ground(A + T * S + N2 * 0.5), Up = FMath::Min(3.3, Tall - 0.9);
					const bool bOpen = VM::Unit(VM::Mix(Seed, 31u + static_cast<uint32>(i * 97 + k))) < 0.25; // estimate
					Panel(S, 4.0, Z - 0.1, Up + 0.22, 0.03, Trim, VK::Trim);
					Panel(S, 3.75, Z - 0.1, Up + 0.1, 0.05, bOpen ? Open : Door, VK::Trim);
					if (!bOpen) for (int32 l = 1; l < 5; ++l) Panel(S, 3.75, Z + l * Up / 5.0, 0.035, 0.06, Door * 0.6f, VK::Trim);
					// A work light over every third door, its back on the wall (world-props.json).
					const int32 Lamp = k % 3 == 1 && Lamps < MaxWallLamps ? OsdsStreetProps::EntryFor(TEXT("venue_flood_wall"), Seed) : INDEX_NONE;
					if (Lamp != INDEX_NONE && Here(A + T * S))
					{
						const FVector2d L = A + T * S + N2 * 0.03;
						FOsdsPropInstance I;
						I.Entry = Lamp;
						I.LocationCm = FVector(L.X * 100.0, L.Y * 100.0, (Z + Up + 0.16) * 100.0);
						I.YawDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Atan2(N2.Y, N2.X)) + OsdsCarlaCatalog::Entries()[Lamp].YawDeg);
						X.B.PropInstances.Add(I);
						++Lamps;
					}
					if (Tall >= 7.0) Panel(S, Pitch - 0.5, Z + Up + 1.2, FMath::Min(1.7, Tall - Up - 2.0), 0.05, Glass, VK::Railing);
				}
			}
			// A low roof with an eave all round (the outline is near enough a rectangle, so the roof is one).
			Seen.Box(Pt(Middle, Top), Along, Half.X + 0.5, Half.Y + 0.5, 0.3, VM::Rgb(168, 170, 168), VK::Trim, 63u);
			++Out.Garages;
		}

		void FBuilder::Garages()
		{
			for (const TPair<int32, FOsdsVenueTile::ETake>& T : V.Taken)
			{
				if (T.Value != FOsdsVenueTile::ETake::Garage) continue;
				const FOsdsBuildingRow& Row = X.Data.Buildings[T.Key];
				TArray<FVector2d> Ring;
				FVector2d Mid = FVector2d::ZeroVector;
				for (const FVector2d& P : Row.Ring) { Ring.Add(P * X.Side); Mid += P * X.Side / Row.Ring.Num(); }
				if (OnRoad(Mid, 0.0) || OsdsTileDetail::TrackEdgeDistance(X.B.Roads, Ring) < OsdsTileDetail::TrackClearM) continue;
				Garage(Ring, Row.HeightM, VM::Mix(GetTypeHash(X.Data.Id), static_cast<uint32>(T.Key)));
			}
		}

		void FBuilder::Wall(const FVector2d& A, const FVector2d& B, double Za, double Zb, double HighM, double HalfM)
		{
			FOsdsMeshData& M = X.B.Layer(EOsdsTileLayer::Concrete);
			const FVector2d T = (B - A).GetSafeNormal(), N2(-T.Y, T.X);
			const double Under = 0.5 + OsdsTrackDetail::FootDropM(A, B, Za, Zb, HalfM, [&](const FVector2d& P) { return Ground(P); });
			auto Quad = [&](const FVector3d& P0, const FVector3d& P1, const FVector3d& P2, const FVector3d& P3, const FVector3d& Facing)
			{
				const FVector N = Facing.GetSafeNormal();
				const int32 I0 = M.Add(FVector(P0 * 100.0), N), I1 = M.Add(FVector(P1 * 100.0), N), I2 = M.Add(FVector(P2 * 100.0), N), I3 = M.Add(FVector(P3 * 100.0), N);
				M.Quad(I0, I1, I2, I3, N);
			};
			for (const double S : { -1.0, 1.0 })
			{
				const FVector2d O = N2 * (S * HalfM);
				Quad(Pt(A + O, Za - Under), Pt(B + O, Zb - Under), Pt(B + O, Zb + HighM), Pt(A + O, Za + HighM), FVector3d(O.X, O.Y, 0.0));
			}
			const FVector2d O = N2 * HalfM;
			Quad(Pt(A - O, Za + HighM), Pt(B - O, Zb + HighM), Pt(B + O, Zb + HighM), Pt(A + O, Za + HighM), FVector3d(0, 0, 1));
			++Out.Walls;
		}

		void FBuilder::Rail(const FVector2d& A, const FVector2d& B)
		{
			const FVector2d T = (B - A).GetSafeNormal(), N2(-T.Y, T.X);
			const double Len = FVector2d::Distance(A, B), Za = Ground(A), Zb = Ground(B);
			const FLinearColor Steel = VM::Rgb(162, 166, 168);
			Solid.Seed = 0.4f;
			// Two beams of 0.31 m (12 in, the W-beam) one over the other, as race tracks fit them (estimate).
			for (const double Z : { 0.28, 0.68 }) for (const double S : { -1.0, 1.0 })
			{
				const FVector2d O = N2 * (S * 0.05);
				const FVector3d N(O.X, O.Y, 0.0), H(0, 0, 0.31);
				Solid.Quad(Pt(A + O, Za + Z), Pt(B + O, Zb + Z), Pt(B + O, Zb + Z) + H, Pt(A + O, Za + Z) + H, N, Steel, VK::Metal);
			}
			for (double S = 1.0; S < Len; S += 2.0)
			{
				const FVector2d P = A + T * S;
				Solid.Box(Pt(P, FMath::Lerp(Za, Zb, S / Len) - 0.3), T, 0.05, 0.045, 1.32, Steel * 0.8f, VK::Metal, 31u);
			}
			++Out.Walls;
		}

		/** Steps along a line inside the tile, each piece at most StepM long and clear of Blocked: Fn(A, B). */
		template <typename F>
		void Along(const TArray<FVector2d>& Line, bool bClosed, double SideM, double StepM, TFunctionRef<bool(const FVector2d&)> Blocked, F&& Fn)
		{
			for (int32 i = 0; i + (bClosed ? 0 : 1) < Line.Num(); ++i)
			{
				const FVector2d A = Line[i], B = Line[(i + 1) % Line.Num()];
				const double Len = FVector2d::Distance(A, B);
				double T0 = 0.0, T1 = 1.0;
				if (Len < 0.3 || !OsdsTrackDetail::ClipToSquare(A, B, SideM, T0, T1)) continue;
				for (const FVector2d& Span : OsdsTrackDetail::ClearSpans(T0, T1, Len, [&](double T) { return Blocked(FMath::Lerp(A, B, T)); }))
				{
					const int32 Pieces = FMath::Max(1, FMath::CeilToInt((Span.Y - Span.X) * Len / StepM));
					for (int32 k = 0; k < Pieces; ++k)
					{
						const FVector2d P = FMath::Lerp(A, B, FMath::Lerp(Span.X, Span.Y, static_cast<double>(k) / Pieces)), Q = FMath::Lerp(A, B, FMath::Lerp(Span.X, Span.Y, (k + 1.0) / Pieces));
						if (FVector2d::Distance(P, Q) > 0.25) Fn(P, Q);
					}
				}
			}
		}

		/** Whether another of the mapped lines begins or ends at P: the wall goes on there. */
		bool MeetsAnother(const TArray<FOsdsVenueShape>& Shapes, const FOsdsVenueShape& Own, const FVector2d& P)
		{
			return Shapes.ContainsByPredicate([&](const FOsdsVenueShape& S)
			{
				return &S != &Own && S.P.Num() > 1 && (FVector2d::Distance(S.P[0], P) < 0.5 || FVector2d::Distance(S.P.Last(), P) < 0.5);
			});
		}

		/** Along, without the short remnants that Blocked leaves of a longer mapped line (Daytona's pit entry). Meets: another line goes on at a point. */
		template <typename F>
		void AlongRuns(const TArray<FVector2d>& Line, bool bClosed, double SideM, double StepM, TFunctionRef<bool(const FVector2d&)> Blocked, TFunctionRef<bool(const FVector2d&)> Meets, F&& Fn)
		{
			constexpr double StubM = 8.0; // as the oval's own wall (OsdsTrackDetail WallLeastM): less is no wall, and one post alone no fence (estimate)
			double Mapped = 0.0;
			for (int32 i = 0; i + (bClosed ? 0 : 1) < Line.Num(); ++i) Mapped += FVector2d::Distance(Line[i], Line[(i + 1) % Line.Num()]);
			TArray<TPair<FVector2d, FVector2d>> Pieces;
			Along(Line, bClosed, SideM, StepM, Blocked, [&](const FVector2d& A, const FVector2d& B) { Pieces.Emplace(A, B); });
			// It goes on in the next tile, or a closed line's end goes on in its start.
			const bool bRound = bClosed && Pieces.Num() > 1 && FVector2d::Distance(Pieces.Last().Value, Pieces[0].Key) < 0.5;
			auto GoesOn = [&](const FVector2d& P)
			{
				return P.X < 0.5 || P.Y < 0.5 || P.X > SideM - 0.5 || P.Y > SideM - 0.5 || (bRound && (P == Pieces[0].Key || P == Pieces.Last().Value)) || Meets(P);
			};
			// A wall mapped that short is one.
			const TArray<bool> Keep = OsdsTrackDetail::KeepLongRuns(Pieces, FMath::Min(StubM, 0.9 * Mapped), GoesOn);
			for (int32 i = 0; i < Pieces.Num(); ++i) if (Keep[i]) Fn(Pieces[i].Key, Pieces[i].Value);
		}

		void FBuilder::Walls()
		{
			// The oval's outside wall and the pit wall are OsdsTrackDetail's: a mapped line that traces one of
			// them is left out, or the car would meet two walls a metre apart.
			TArray<FVector2d> PitPoints;
			if (V.bOval) for (const FOsdsRibbon& R : X.B.Roads.Ribbons) if (R.bPit) for (const FOsdsRibbonStation& S : R.St) PitPoints.Add(S.C);
			auto Blocked = [&](const FVector2d& P)
			{
				if (OnRoad(P, 0.35)) return true;
				if (!V.bOval) return false;
				if (RacingEdgeM(X.B.Roads, P, 5.0) < 4.5 || ByTrackOverhang(P, 4.5, 9.0)) return true;
				for (const FVector2d& Q : PitPoints) if (FVector2d::DistSquared(P, Q) < 81.0) return true;
				return false;
			};
			for (const FOsdsVenueShape& S : V.Walls)
			{
				const FString& Kind = S.Feature->Barrier;
				auto Meets = [&](const FVector2d& P) { return MeetsAnother(V.Walls, S, P); };
				const bool bClosed = S.Feature->Shape == FOsdsCardFeature::EShape::Area;
				if (Kind == TEXT("guard_rail")) AlongRuns(S.P, bClosed, X.Side, 8.0, Blocked, Meets, [&](const FVector2d& A, const FVector2d& B) { Rail(A, B); });
				else if (Kind == TEXT("tyres"))
				{
					AlongRuns(S.P, bClosed, X.Side, VM::TyreWallM, Blocked, Meets, [&](const FVector2d& A, const FVector2d& B)
					{
						const double L = FVector2d::Distance(A, B);
						Instance(EOsdsVenueMesh::TyreWall, 0.5 * (A + B), FMath::Min(Ground(A), Ground(B)) - 0.03, (B - A) / L, L / VM::TyreWallM);
						++Out.Walls;
					});
				}
				else
				{
					// 32 in for a Jersey barrier (FHWA); 1.07 m (42 in) for a track's concrete wall (estimate).
					const double High = Kind == TEXT("jersey_barrier") || Kind == TEXT("block") ? 0.81 : 1.07;
					const bool bFeet = CVarWallFeet.GetValueOnAnyThread() != 0;
					// Shorter pieces with it (10 ft, a barrier's own length): the wall then follows the ground more closely.
					TArray<TPair<FVector2d, FVector2d>> Kept;
					AlongRuns(S.P, bClosed, X.Side, bFeet ? 3.05 : 6.0, Blocked, Meets, [&](const FVector2d& A, const FVector2d& B) { Kept.Emplace(A, B); });
					TArray<FVector2d> Feet;
					if (bFeet) Feet = OsdsTrackDetail::WallFeet(Kept, [&](const FVector2d& P) { return Ground(P); },
						[&](const FVector2d& P) { return P.X < 0.01 || P.Y < 0.01 || P.X > X.Side - 0.01 || P.Y > X.Side - 0.01; });
					for (int32 i = 0; i < Kept.Num(); ++i)
					{
						const FVector2d &A = Kept[i].Key, &B = Kept[i].Value;
						Wall(A, B, bFeet ? Feet[i].X : Ground(A), bFeet ? Feet[i].Y : Ground(B), High, 0.15);
					}
				}
			}
		}

		void FBuilder::RuleRails()
		{
			// Where the map has no walls beside the course: a double guard rail each side, further out in a corner
			// (estimates: 13 m on a straight, 27 m outside a corner, behind the run-off).
			if (V.bOval) return;
			const double Known = V.Card.IsValid() ? FMath::Max(V.Card->BarriersBeside, V.Card->Of(TEXT("barriers")).Num() > 8 ? 0.5 : 0.0) : 0.0;
			if (Known >= 0.35) return;
			for (const FOsdsRibbon& R : X.B.Roads.Ribbons)
			{
				const int32 NS = R.St.Num();
				if (!R.bTrack || R.bPit || NS < 4) continue;
				for (const double Side : { -1.0, 1.0 })
				{
					TArray<FVector2d> Line;
					for (int32 i = 0; i < NS; ++i)
					{
						// The sharpest turn away from this side within about 40 m sets the distance, so it eases out.
						double Out1 = 0.0;
						for (int32 k = FMath::Max(i - 8, 1); k < FMath::Min(i + 8, NS - 1); ++k)
						{
							const double Ds = FMath::Max(R.St[k + 1].S - R.St[k - 1].S, 1.0);
							const double K = (R.St[k - 1].T.X * R.St[k + 1].T.Y - R.St[k - 1].T.Y * R.St[k + 1].T.X) / Ds;
							const double Near = 1.0 - FMath::Abs(k - i) / 9.0;
							Out1 = FMath::Max(Out1, FMath::Clamp(-K * Side * 110.0, 0.0, 1.0) * FMath::Min(1.0, 1.6 * Near));
						}
						const FVector2d P = R.St[i].C + R.St[i].R * (Side * (R.St[i].HalfW + FMath::Lerp(13.0, 27.0, Out1)));
						if (Line.Num() == 0 || FVector2d::Distance(Line.Last(), P) > 3.0) Line.Add(P);
					}
					auto Blocked = [&](const FVector2d& P)
					{
						return OnRoad(P, 1.0) || RacingEdgeM(X.B.Roads, P, 11.5) < 11.0 || Plan->Walls().Contains(P) || InStand(P) || (X.IsWater && X.IsWater(P));
					};
					AlongRuns(Line, false, X.Side, 8.0, Blocked, [](const FVector2d&) { return false; }, [&](const FVector2d& A, const FVector2d& B) { Rail(A, B); });
				}
			}
		}

		void FBuilder::Fences()
		{
			auto Blocked = [&](const FVector2d& P) { return OnRoad(P, 0.5) || RacingEdgeM(X.B.Roads, P, 4.0) < 3.0; };
			for (const FOsdsVenueShape& S : V.Fences)
			{
				auto Meets = [&](const FVector2d& P) { return MeetsAnother(V.Fences, S, P); };
				AlongRuns(S.P, S.Feature->Shape == FOsdsCardFeature::EShape::Area, X.Side, VM::LowFencePanelM, Blocked, Meets, [&](const FVector2d& A, const FVector2d& B)
				{
					const double L = FVector2d::Distance(A, B), Za = Ground(A), Zb = Ground(B);
					Instance(EOsdsVenueMesh::LowFence, 0.5 * (A + B), 0.5 * (Za + Zb), (B - A) / L, L / VM::LowFencePanelM, FMath::RadiansToDegrees(FMath::Atan2(Zb - Za, L)));
					++Out.Fences;
					// Some watch from behind the fence, in loose groups, where the track is in sight (estimates).
					const FVector2d M = 0.5 * (A + B), N2 = FVector2d(-(B - A).Y, (B - A).X) / L;
					const double Edge = RacingEdgeM(X.B.Roads, M, 46.0);
					if (Edge < 45.0 && L > 1.0)
					{
						const FVector2d Away = RacingEdgeM(X.B.Roads, M + N2, 48.0) >= RacingEdgeM(X.B.Roads, M - N2, 48.0) ? N2 : -N2;
						const uint32 Group = VM::Mix(static_cast<uint32>(FMath::FloorToInt(M.X / 14.0)) * 73856093u, static_cast<uint32>(FMath::FloorToInt(M.Y / 14.0)));
						const uint32 H = VM::Mix(Group, static_cast<uint32>(FMath::RoundToInt(M.X * 10.0)) * 31u + static_cast<uint32>(FMath::RoundToInt(M.Y * 10.0)));
						const FVector2d P = M + Away * (0.8 + 0.5 * VM::Unit(VM::Mix(H, 1u)));
						if (VM::Unit(Group) < 0.45 && VM::Unit(H) < 0.6 && PeopleSpots < OsdsPeople::MaxVenueSpots && Free(P, 0.45, PersonClearM)) Person(P, Ground(P), -Away, H, false);
					}
				});
			}
		}

		void FBuilder::Dressing()
		{
			if (CVarDress.GetValueOnAnyThread() == 0) return;
			// By the campers on the mapped camping ground: some keep a table set (or two chairs) out on their door side;
			// a bank of three portable toilets to about every 25 campers (estimate: race-weekend camping, track-reality.md D5).
			int32 Campers = 0;
			const int32 Placed = X.B.VenueInstances.Num();
			for (int32 i = 0; i < Placed; ++i)
			{
				const FOsdsVenueInstance I = X.B.VenueInstances[i];
				if (I.Kind != EOsdsVenueMesh::MotorhomeWhite && I.Kind != EOsdsVenueMesh::MotorhomeTan && I.Kind != EOsdsVenueMesh::TravelTrailer) continue;
				const FVector2d C(I.LocationCm.X / 100.0, I.LocationCm.Y / 100.0);
				const FOsdsVenueShape* Camp = V.Camping.FindByPredicate(
					[&](const FOsdsVenueShape& S) { return S.Box.IsInside(C) && InRing(S.P, C); });
				if (!Camp) continue;
				const auto InCamp = [&](const FVector2d& P) { return Camp->Box.IsInside(P) && InRing(Camp->P, P); };
				const double Yaw = FMath::DegreesToRadians(I.YawDeg);
				const FVector2d Along(FMath::Cos(Yaw), FMath::Sin(Yaw)), Side(-Along.Y, Along.X);
				const uint32 H = VM::Mix(GetTypeHash(X.Data.Id), static_cast<uint32>(i) * 31u + 5u);
				const FVector2d Spot = C + Side * 3.6;
				// Leave room for a tow pickup and a table set, about 4.5 m from centre to centre (estimate).
				if (VM::Unit(H) < 0.45 && InCamp(Spot) && !X.B.VenueInstances.ContainsByPredicate([&](const FOsdsVenueInstance& Other)
				{
					if (Other.Kind != EOsdsVenueMesh::PickupWhite && Other.Kind != EOsdsVenueMesh::PickupDark) return false;
					const FVector2d Truck(Other.LocationCm.X / 100.0, Other.LocationCm.Y / 100.0);
					return FVector2d::DistSquared(Truck, Spot) < FMath::Square(4.5);
				}))
				{
					if (!Prop(TEXT("yard_table_set"), Spot, Along, H, 120.0))
					{
						if (InCamp(Spot + Along * 0.6)) Prop(TEXT("yard_plastic_chair"), Spot + Along * 0.6, -Side, VM::Mix(H, 1u), 120.0);
						if (InCamp(Spot - Along * 0.6)) Prop(TEXT("yard_plastic_chair"), Spot - Along * 0.6, -Side, VM::Mix(H, 2u), 120.0);
					}
				}
				if (++Campers % 25 == 0)
				{
					const FVector2d T = C - Side * 6.0;
					for (int32 k = 0; k < 3; ++k)
					{
						const FVector2d P = T + Along * (1.25 * (k - 1));
						if (InCamp(P)) Prop(TEXT("venue_toilet"), P, Side, VM::Mix(H, 20u + k));
					}
				}
			}
			if (OsdsCarlaCatalog::MoreOn()) PaddockThings(Placed);
		}

		/**
		 * Behind the team trucks: a line of crowd barriers that closes the paddock, tyres set out by the tailgate, a table for the crew
		 * and now and then a bank of toilets (how many: estimates). Only what the trucks' own spots allow: Prop keeps 18 m off the racing
		 * surface and out of roads and stands, and nothing goes where a vehicle of the first Placed instances is parked.
		 */
		void FBuilder::PaddockThings(int32 Placed)
		{
			auto IsTruck = [](EOsdsVenueMesh K) { return K == EOsdsVenueMesh::HaulerWhite || K == EOsdsVenueMesh::HaulerBlue || K == EOsdsVenueMesh::HaulerDark || K == EOsdsVenueMesh::HaulerRed; };
			TArray<FVector2d> Trucks, Tails, Others;
			for (int32 i = 0; i < Placed; ++i)
			{
				const FOsdsVenueInstance I = X.B.VenueInstances[i];
				const FVector2d C(I.LocationCm.X / 100.0, I.LocationCm.Y / 100.0);
				const double Yaw = FMath::DegreesToRadians(I.YawDeg);
				if (IsTruck(I.Kind)) { Trucks.Add(C); Tails.Emplace(FMath::Cos(Yaw), FMath::Sin(Yaw)); }
				else if (I.Kind == EOsdsVenueMesh::MotorhomeWhite || I.Kind == EOsdsVenueMesh::MotorhomeTan || I.Kind == EOsdsVenueMesh::TravelTrailer
					|| I.Kind == EOsdsVenueMesh::PickupWhite || I.Kind == EOsdsVenueMesh::PickupDark || I.Kind == EOsdsVenueMesh::CarWhite || I.Kind == EOsdsVenueMesh::CarBlack
					|| I.Kind == EOsdsVenueMesh::CarGrey || I.Kind == EOsdsVenueMesh::CarRed || I.Kind == EOsdsVenueMesh::CarBlue) Others.Add(C);
			}
			for (int32 t = 0; t < Trucks.Num(); ++t)
			{
				const FVector2d C = Trucks[t], Tail = Tails[t], Side(-Tail.Y, Tail.X);
				const uint32 H = VM::Mix(GetTypeHash(X.Data.Id), static_cast<uint32>(t) * 53u + 11u);
				// A truck reaches 10.5 m back from its middle (Paddock) and stands 4.6 m from the next.
				auto Put = [&](const TCHAR* Kind, double Back, double Across, const FVector2d& Front, uint32 Salt)
				{
					const FVector2d P = C + Tail * Back + Side * Across;
					if (Others.ContainsByPredicate([&](const FVector2d& Q) { return FVector2d::DistSquared(P, Q) < FMath::Square(4.5); })) return;
					for (int32 o = 0; o < Trucks.Num(); ++o)
					{
						if (o == t) continue;
						const FVector2d D = P - Trucks[o];
						if (FMath::Abs(FVector2d::DotProduct(D, Tails[o])) < 11.0 && FMath::Abs(FVector2d::CrossProduct(D, Tails[o])) < 1.8) return;
					}
					Prop(Kind, P, Front, VM::Mix(H, Salt), 150.0);
				};
				if (VM::Unit(VM::Mix(H, 1u)) < 0.8) for (const double Across : { -1.15, 1.15 }) Put(TEXT("venue_crowd_barrier"), 14.0, Across, Side, 2u);
				if (VM::Unit(VM::Mix(H, 3u)) < 0.5) for (int32 k = 0; k < 5; ++k) Put(TEXT("yard_tire"), 11.5, 0.5 + 0.2 * k, Side, 4u);
				if (VM::Unit(VM::Mix(H, 5u)) < 0.3) Put(TEXT("yard_table_set"), 12.2, -1.0, Side, 6u);
				// The crew's tools and lights by the tailgate (world-props.json; how many: estimates), for the first trucks of a tile.
				constexpr int32 MaxToolTrucks = 16;
				if (t < MaxToolTrucks)
				{
					if (VM::Unit(VM::Mix(H, 8u)) < 0.5)
					{
						Put(TEXT("venue_generator"), 11.4, -1.9, -Side, 9u);
						Put(TEXT("venue_jerrycan"), 11.3, -1.2, Tail, 10u);
					}
					if (VM::Unit(VM::Mix(H, 12u)) < 0.6) Put(TEXT("venue_tool_cart"), 12.7, 1.8, -Side, 13u);
					if (VM::Unit(VM::Mix(H, 14u)) < 0.4) Put(TEXT("venue_tool_chest"), 12.7, 0.8, Tail, 15u);
					if (VM::Unit(VM::Mix(H, 16u)) < 0.3) Put(TEXT("venue_hand_truck"), 11.3, 2.0, Tail, 17u);
					if (VM::Unit(VM::Mix(H, 18u)) < 0.35) Put(TEXT("venue_flood_stand"), 13.3, 0.2, -Tail, 19u);
					else if (VM::Unit(VM::Mix(H, 20u)) < 0.3) Put(TEXT("venue_flood_floor"), 11.3, -0.4, Tail, 21u);
				}
				if (t % 12 == 5) for (int32 k = 0; k < 3; ++k) Put(TEXT("venue_toilet"), 16.5, 1.4 * (k - 1), -Tail, 7u);
			}
		}

		void FBuilder::Vehicles()
		{
			if (CVarParking.GetValueOnAnyThread() != 0)
			{
				// Two rows nose to nose and an aisle: 60 ft (18.3 m) a module, stalls 2.7 m wide (the usual US layout).
				for (const FOsdsVenueShape& S : V.Parking)
				{
					if (AreaOf(S.P) < 250.0) continue;
					for (const FPlace& Q : FillRows(S.P, { 2.8, 8.3 }, 18.3, 2.7, 1.5, TextHash(S.Feature->Id)))
					{
						if (Out.Cars >= MaxCarsPerTile) break;
						if (!Here(Q.P) || VM::Unit(Q.Hash) > 0.55 || !Free(Q.P, 2.4, SolidClearM)) continue; // how full: estimate
						const uint32 Pick = VM::Mix(Q.Hash, 5u) % 100u;
						// US car colours: white, black and grey are most of them, pickups about a sixth of the cars (estimate).
						const EOsdsVenueMesh Kind = Pick < 24 ? EOsdsVenueMesh::CarWhite : Pick < 43 ? EOsdsVenueMesh::CarBlack : Pick < 64 ? EOsdsVenueMesh::CarGrey : Pick < 73 ? EOsdsVenueMesh::CarRed
							: Pick < 83 ? EOsdsVenueMesh::CarBlue : Pick < 92 ? EOsdsVenueMesh::PickupWhite : EOsdsVenueMesh::PickupDark;
						const double Off = (VM::Unit(VM::Mix(Q.Hash, 6u)) - 0.5) * 0.5;
						const FVector2d Nose = (VM::Unit(VM::Mix(Q.Hash, 7u)) < 0.2 ? -1.0 : 1.0) * Q.Nose; // a car's nose is its -x
						Instance(Kind, Q.P + Q.Nose * Off, Ground(Q.P), -Nose);
						++Out.Cars;
					}
				}
			}
			if (CVarCamping.GetValueOnAnyThread() != 0)
			{
				for (const FOsdsVenueShape& S : V.Camping)
				{
					// Places of about 8 x 14 m, two rows to a lane (estimate).
					for (const FPlace& Q : FillRows(S.P, { 6.5, 19.5 }, 32.0, 8.0, 4.5, TextHash(S.Feature->Id)))
					{
						if (Out.Campers >= MaxCampersPerTile) break;
						const double Roll = VM::Unit(Q.Hash);
						if (!Here(Q.P) || Roll > 0.72 || !Free(Q.P, 4.0, SolidClearM)) continue;
						const FVector2d Along = -Q.Nose, Across(-Along.Y, Along.X);
						const double Z = Ground(Q.P);
						const bool bHome = Roll < 0.42;
						Instance(bHome ? (VM::Mix(Q.Hash, 3u) % 3u ? EOsdsVenueMesh::MotorhomeWhite : EOsdsVenueMesh::MotorhomeTan) : EOsdsVenueMesh::TravelTrailer, Q.P, Z, Along);
						++Out.Campers;
						const FVector2d Tent = Q.P - Across * 3.4 - Along * 4.4;
						if (VM::Unit(VM::Mix(Q.Hash, 4u)) < 0.3 && Free(Tent, 1.5, SolidClearM)) Instance(EOsdsVenueMesh::Canopy, Tent, Ground(Tent), Along);
						const FVector2d Truck = Q.P + Across * 3.3 + Along * 2.0;
						if (!bHome && Free(Truck, 2.4, SolidClearM)) Instance(VM::Mix(Q.Hash, 8u) % 2u ? EOsdsVenueMesh::PickupWhite : EOsdsVenueMesh::PickupDark, Truck, Ground(Truck), Along);
					}
				}
			}
		}

		void FBuilder::Paddock()
		{
			// A row of team trucks side by side: behind the mapped garages on the side away from the pit lane, else
			// along the pit lane's far side near the start (how many and how close: estimates).
			const EOsdsVenueMesh Kinds[6] = { EOsdsVenueMesh::HaulerWhite, EOsdsVenueMesh::HaulerBlue, EOsdsVenueMesh::HaulerWhite, EOsdsVenueMesh::HaulerDark, EOsdsVenueMesh::HaulerRed, EOsdsVenueMesh::HaulerWhite };
			constexpr double PitchM = 4.6;
			TArray<FVector2d> Parked;
			auto Put = [&](const FVector2d& P, const FVector2d& Nose, uint32 H)
			{
				if (Out.Trucks >= MaxTrucksPerTile || !Here(P) || VM::Unit(H) < 0.12) return;
				for (const double S : { -9.5, -5.0, 0.0, 5.0, 10.5 }) if (!Free(P - Nose * S, 1.5, SolidClearM)) return;
				if (Parked.ContainsByPredicate([&](const FVector2d& Q) { return FVector2d::DistSquared(P, Q) < 19.0; })) return;
				Instance(Kinds[VM::Mix(H, 9u) % 6u], P, Ground(P), -Nose);
				Parked.Add(P);
				++Out.Trucks;
			};
			bool bMapped = false;
			for (const FOsdsVenueShape& S : V.Garages)
			{
				if (S.Feature->Use != TEXT("garage") && S.Feature->Use != TEXT("garages")) continue;
				bMapped = true;
				FVector2d M, U, H;
				if (FitRectangle(S.P, M, U, H) <= 0.0 || H.X < 14.0) continue;
				const FVector2d W(-U.Y, U.X);
				// Away from the racing surface nearest it: the paddock is behind.
				const double Da = RacingEdgeM(X.B.Roads, M + W * (H.Y + 16.0), 200.0), Db = RacingEdgeM(X.B.Roads, M - W * (H.Y + 16.0), 200.0);
				const FVector2d Out2 = Da >= Db ? W : -W;
				const int32 Count = FMath::Min(FMath::FloorToInt(2.0 * H.X / PitchM), 44);
				for (int32 i = 0; i < Count; ++i) Put(M + U * ((i - 0.5 * (Count - 1)) * PitchM) + Out2 * (H.Y + 21.0), -Out2, VM::Mix(TextHash(S.Feature->Id), static_cast<uint32>(i)));
			}
			if (bMapped || MappedOnly() || !V.Track || !V.Track->IsRaceway()) return;
			const FVector2d StartM = (OsdsGeo::LonLatToTile(V.Track->StartLon, V.Track->StartLat) - FVector2d(X.Data.Id.X, X.Data.Id.Y)) * X.Side;
			for (const FOsdsRibbon& R : X.B.Roads.Ribbons)
			{
				if (!R.bPit) continue;
				for (int32 i = 0; i + 1 < R.St.Num(); ++i)
				{
					const FOsdsRibbonStation& A = R.St[i];
					const double Len = R.St[i + 1].S - A.S;
					if (FVector2d::Distance(A.C, StartM) > 110.0) continue; // up to about 48 trucks, a full field (estimate)
					const double Da = RacingEdgeM(X.B.Roads, A.C + A.R * (A.HalfW + 30.0), 200.0), Db = RacingEdgeM(X.B.Roads, A.C - A.R * (A.HalfW + 30.0), 200.0);
					const FVector2d Out2 = A.R * (Da >= Db ? 1.0 : -1.0);
					for (double S = FMath::CeilToDouble(A.S / PitchM) * PitchM; S < A.S + Len; S += PitchM)
					{
						const FVector2d P = FMath::Lerp(A.C, R.St[i + 1].C, (S - A.S) / FMath::Max(Len, 1e-6)) + Out2 * (A.HalfW + 34.0);
						Put(P, -Out2, VM::Mix(TextHash(V.Track->Id), static_cast<uint32>(FMath::RoundToInt(S / PitchM))));
					}
				}
			}
		}
	}

	FCounts BuildStandRun(const OsdsTileDetail::FContext& X, const FStandRun& Run, double HeightM)
	{
		FCounts Out;
		const FOsdsVenueTile Nowhere = FOsdsVenueTile();
		FBuilder B(X, X.B.Venue.IsValid() ? *X.B.Venue : Nowhere, Out);
		B.StandRun(Run, HeightM, 1u);
		return Out;
	}

	FCounts Build(const OsdsTileDetail::FContext& X)
	{
		FCounts Out;
		if (!X.B.Venue.IsValid()) return Out;
		FBuilder B(X, *X.B.Venue, Out);
		B.Stands();
		B.Garages();
		const int32 Walls = CVarWalls.GetValueOnAnyThread();
		if (Walls != 0) B.Walls();
		if (Walls == 1 && !MappedOnly()) B.RuleRails();
		if (CVarFences.GetValueOnAnyThread() != 0) B.Fences();
		if (CVarPaddock.GetValueOnAnyThread() != 0) B.Paddock();
		B.Vehicles();
		B.Dressing();
		B.ClearPeople();
		return Out;
	}
}

bool FOsdsVenueTile::InInfield(const FVector2d& P) const
{
	if (!bOval || Course.Num() < 8) return false;
	bool bIn = false;
	// Every fourth point (8 m) is enough for a lawn's edge under a track 12 m wide or more.
	const int32 N = Course.Num() / 4;
	for (int32 i = 0, j = N - 1; i < N; j = i++)
	{
		const FVector2d A = Course[i * 4], B = Course[j * 4];
		if ((A.Y > P.Y) != (B.Y > P.Y) && P.X < (B.X - A.X) * (P.Y - A.Y) / (B.Y - A.Y) + A.X) bIn = !bIn;
	}
	return bIn;
}

bool FOsdsVenueTile::OnLawn(const FVector2d& P) const
{
	return Grass.ContainsByPredicate([&](const FOsdsVenueShape& S) { return S.Box.IsInside(P) && OsdsTrackVenue::InRing(S.P, P); });
}

bool FOsdsTrackLine::At(const FVector2d& TileUnits, const FVector2d& Along, const FVector2d& Right, double HalfWidthM, FHit& Out) const
{
	if (!Line.IsValid()) return false;
	const FVector2d D = (TileUnits - StartTile) * SideM;
	const FVector2d P(D.X, -D.Y);
	double Best = FMath::Square(HalfWidthM + 6.0);
	int32 At = INDEX_NONE;
	for (int32 i = 0; i < Line.Centre.Num(); ++i)
	{
		const double D2 = FVector2d::DistSquared(Line.Centre[i], P);
		if (D2 >= Best) continue;
		// Not a part of the course that crosses here (a bridge, a figure of eight).
		const FVector2d T(Line.Left[i].Y, -Line.Left[i].X);
		if (FMath::Abs(T.X * Along.X - T.Y * Along.Y) < 0.8) continue;
		Best = D2; At = i;
	}
	if (At == INDEX_NONE) return false;
	// Where the line crosses this station's own section: the nearer of the two pieces beside the point.
	const FVector2d A(Along.X, -Along.Y), R(Right.X, -Right.Y);
	for (const int32 Step : { -1, 1 })
	{
		const int32 j = Line.Wrap(At + Step);
		const double S0 = FVector2d::DotProduct(Line.Line[At] - P, A), S1 = FVector2d::DotProduct(Line.Line[j] - P, A);
		if (S0 * S1 > 0.0 && Step < 0) continue;
		const double T = FMath::Clamp(FMath::Abs(S0 - S1) > 1e-6 ? S0 / (S0 - S1) : 0.0, 0.0, 1.0);
		Out.OffsetM = FMath::Clamp(FVector2d::DotProduct(FMath::Lerp(Line.Line[At], Line.Line[j], T) - P, R), -HalfWidthM + 1.0, HalfWidthM - 1.0);
		Out.Rubber = FMath::Lerp(Rubber[At], Rubber[j], T);
		Out.Brake = FMath::Lerp(Brake[At], Brake[j], T);
		break;
	}
	return true;
}

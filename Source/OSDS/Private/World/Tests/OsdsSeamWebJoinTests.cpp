// Copyright OSDS contributors. All Rights Reserved.

#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "Vehicle/OsdsSurfaces.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadCheck.h"
#include "World/OsdsSeamWeb.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTracks.h"

#if WITH_DEV_AUTOMATION_TESTS

/**
 * Whole Tiles built from map rows where ways meet (a crossing, a T, two ways at a bend, a ramp's merge,
 * a lot's aisles and a stub), with the Seam Web off and on. Every way is walked along its centre and
 * along two wheel lines, every 5 cm, and round every node two ways share:
 *   gap      the longest run with no road face under a way (pieces that the map connects): <= 5 cm
 *   overlap  road faces lying over each other on one level: none (under 0.01 m^2 in all)
 *   step     a height jump between neighbouring samples, or between two faces at one point: <= 2 cm
 *   collision the start pick's road faces (the same faces the collision is made from) against the drawn mesh: <= 0.5 cm
 */
namespace OsdsWebJoinTest
{
	using ELayer = EOsdsTileLayer;
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	constexpr double TileM = 200.0;
	double Cross(FVector2d A, FVector2d B) { return A.X * B.Y - A.Y * B.X; }

	struct FTop
	{
		const FOsdsMeshData& M;
		TMap<FIntPoint, TArray<int32>> Bins;
		static constexpr double BinCm = 200.0;
		explicit FTop(const FOsdsMeshData& InM) : M(InM)
		{
			for (int32 I = 0; I < M.Indices.Num(); I += 3)
			{
				FBox2d Box(ForceInit);
				for (int32 K = 0; K < 3; ++K) Box += FVector2d(M.Positions[M.Indices[I + K]]);
				for (int32 Y = FMath::FloorToInt(Box.Min.Y / BinCm); Y <= FMath::FloorToInt(Box.Max.Y / BinCm); ++Y)
				for (int32 X = FMath::FloorToInt(Box.Min.X / BinCm); X <= FMath::FloorToInt(Box.Max.X / BinCm); ++X)
					Bins.FindOrAdd(FIntPoint(X, Y)).Add(I);
			}
		}
		/** Heights (cm) of every upward road face at P (cm). */
		void At(FVector2d P, TArray<double>& Out) const
		{
			Out.Reset();
			const TArray<int32>* List = Bins.Find(FIntPoint(FMath::FloorToInt(P.X / BinCm), FMath::FloorToInt(P.Y / BinCm)));
			if (!List) return;
			for (int32 I : *List)
			{
				const FVector A = M.Positions[M.Indices[I]], B = M.Positions[M.Indices[I + 1]], C = M.Positions[M.Indices[I + 2]];
				const double D = Cross(FVector2d(B - A), FVector2d(C - A));
				if (D > -1.e-6) continue; // not looking up
				const double U = Cross(P - FVector2d(A), FVector2d(C - A)) / D, V = Cross(FVector2d(B - A), P - FVector2d(A)) / D;
				if (U < -1.e-6 || V < -1.e-6 || U + V > 1.0 + 1.e-6) continue;
				Out.Add(A.Z + U * (B.Z - A.Z) + V * (C.Z - A.Z));
			}
		}
	};

	struct FMetrics { double GapCm = 0.0, OverlapM2 = 0.0, StepCm = 0.0, CollisionCm = 0.0; int32 Samples = 0; FString Where; };

	double ConvexOverlap(TArray<FVector2d> Subject, const FVector2d* Clip)
	{
		// Sutherland-Hodgman of a triangle by another (both made counter-clockwise first).
		for (int32 E = 0; E < 3 && Subject.Num() >= 3; ++E)
		{
			const FVector2d A = Clip[E], B = Clip[(E + 1) % 3];
			TArray<FVector2d> In;
			for (int32 I = 0; I < Subject.Num(); ++I)
			{
				const FVector2d P = Subject[I], Q = Subject[(I + 1) % Subject.Num()];
				const double Dp = Cross(B - A, P - A), Dq = Cross(B - A, Q - A);
				if (Dp >= 0.0) In.Add(P);
				if ((Dp >= 0.0) != (Dq >= 0.0)) In.Add(P + (Q - P) * (Dp / (Dp - Dq)));
			}
			Subject = MoveTemp(In);
		}
		double Area = 0.0;
		for (int32 I = 0; I < Subject.Num(); ++I) Area += Cross(Subject[I], Subject[(I + 1) % Subject.Num()]);
		return 0.5 * FMath::Abs(Area);
	}

	FMetrics Measure(const FOsdsTileBuild& B, const FOsdsTileData& Data)
	{
		FMetrics R;
		const FOsdsMeshData& M = B.Layer(ELayer::Asphalt);
		const FTop Top(M);
		TArray<double> Hs;
		const double Side = TileM * 100.0;
		// Which row ends are shared (a node of two ways) and which are free.
		auto Shared = [&](const FVector2d& P, int32 Self)
		{
			for (int32 J = 0; J < Data.Roads.Num(); ++J)
			{
				if (J == Self) continue;
				for (const FVector2d& Q : Data.Roads[J].Points) if (FVector2d::Distance(P, Q) < 1.e-6) return true;
			}
			return false;
		};
		auto Walk = [&](FVector2d From, FVector2d To, double Offset, const FString& Name)
		{
			const FVector2d D = (To - From).GetSafeNormal(), N(-D.Y, D.X);
			const double Len = FVector2d::Distance(From, To);
			double Run = 0.0, Prev = TNumericLimits<double>::Max();
			for (double S = 0.0; S <= Len; S += 5.0)
			{
				const FVector2d P = From + D * S + N * Offset;
				if (FMath::Min(P.X, P.Y) < 300.0 || FMath::Max(P.X, P.Y) > Side - 300.0) { Prev = TNumericLimits<double>::Max(); Run = 0.0; continue; }
				++R.Samples;
				Top.At(P, Hs);
				if (Hs.IsEmpty())
				{
					Run += 5.0;
					if (Run > R.GapCm) { R.GapCm = Run; R.Where = FString::Printf(TEXT("%s gap at (%.1f, %.1f) m"), *Name, P.X / 100.0, P.Y / 100.0); }
					Prev = TNumericLimits<double>::Max();
					continue;
				}
				Run = 0.0;
				Hs.Sort();
				// One level: the faces within 1 m of the lowest (a bridge above is another level).
				double Lo = Hs[0], Hi = Hs[0];
				for (double H : Hs) if (H - Lo < 100.0) Hi = H;
				R.StepCm = FMath::Max(R.StepCm, Hi - Lo);
				if (Prev != TNumericLimits<double>::Max() && FMath::Abs(Hi - Prev) < 100.0) R.StepCm = FMath::Max(R.StepCm, FMath::Abs(Hi - Prev));
				Prev = Hi;
				double Pick;
				if (B.RoadTops && B.RoadTops->Top(P / 100.0, Pick)) R.CollisionCm = FMath::Max(R.CollisionCm, FMath::Abs(Pick * 100.0 - Hs.Last()));
			}
		};
		for (int32 J = 0; J < Data.Roads.Num(); ++J)
		{
			const TArray<FVector2d>& Pts = Data.Roads[J].Points;
			for (int32 K = 0; K + 1 < Pts.Num(); ++K)
			{
				FVector2d A = Pts[K] * Side, C = Pts[K + 1] * Side;
				const FVector2d D = (C - A).GetSafeNormal();
				// A free end is where the way stops (the ribbon may end a little short): skip its last 3 m.
				if (K == 0 && !Shared(Pts[K], J)) A += D * 300.0;
				if (K + 2 == Pts.Num() && !Shared(Pts[K + 1], J)) C -= D * 300.0;
				for (double Offset : { 0.0, -150.0, 150.0 }) Walk(A, C, Offset, Data.Roads[J].Class);
			}
		}
		// Overlap of the road layer's own faces, on one level.
		for (const TPair<FIntPoint, TArray<int32>>& Bin : Top.Bins)
		{
			const TArray<int32>& L = Bin.Value;
			for (int32 X = 0; X < L.Num(); ++X)
			for (int32 Y = X + 1; Y < L.Num(); ++Y)
			{
				FVector2d T1[3], T2[3];
				double Z1 = 0.0, Z2 = 0.0;
				for (int32 K = 0; K < 3; ++K)
				{
					T1[K] = FVector2d(M.Positions[M.Indices[L[X] + K]]); Z1 += M.Positions[M.Indices[L[X] + K]].Z / 3.0;
					T2[K] = FVector2d(M.Positions[M.Indices[L[Y] + K]]); Z2 += M.Positions[M.Indices[L[Y] + K]].Z / 3.0;
				}
				if (Cross(T1[1] - T1[0], T1[2] - T1[0]) > -1.e-6 || Cross(T2[1] - T2[0], T2[2] - T2[0]) > -1.e-6 || FMath::Abs(Z1 - Z2) > 100.0) continue;
				// Count a pair once: in the bin holding the overlap's first corner.
				const FVector2d Corner(FMath::Max(FMath::Min3(T1[0].X, T1[1].X, T1[2].X), FMath::Min3(T2[0].X, T2[1].X, T2[2].X)),
					FMath::Max(FMath::Min3(T1[0].Y, T1[1].Y, T1[2].Y), FMath::Min3(T2[0].Y, T2[1].Y, T2[2].Y)));
				if (FIntPoint(FMath::FloorToInt(Corner.X / FTop::BinCm), FMath::FloorToInt(Corner.Y / FTop::BinCm)) != Bin.Key) continue;
				Swap(T1[1], T1[2]); Swap(T2[1], T2[2]); // counter-clockwise
				R.OverlapM2 += ConvexOverlap({ T1[0], T1[1], T1[2] }, T2) * 1.e-4;
			}
		}
		return R;
	}

	// Class is the map data's own word (FOsdsRoadNetwork::IsDrivableClass): a residential street is "minor".
	struct FWay { FString Class; TArray<FVector2d> Points; double WidthM = 8.0; int32 OneWay = 0; FString Surface; };

	FOsdsTileData Place(const TArray<FWay>& Ways)
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(18000, 26000);
		Data.Grid = 8;
		// A plane rising 3 m across the Tile and 1.5 m down it: every junction is on a grade.
		for (int32 Y = 0; Y <= Data.Grid; ++Y)
		for (int32 X = 0; X <= Data.Grid; ++X) Data.Heights.Add(20.f + 3.f * X / Data.Grid + 1.5f * Y / Data.Grid);
		for (const auto& W : Ways)
		{
			FOsdsRoadRow& R = Data.Roads.AddDefaulted_GetRef();
			R.Class = W.Class;
			R.Points = W.Points;
			R.WidthM = W.WidthM;
			R.OneWay = W.OneWay;
			R.Surface = W.Surface;
		}
		return Data;
	}

	struct FSwitches
	{
		TArray<TPair<IConsoleVariable*, int32>> Saved;
		explicit FSwitches(int32 Web)
		{
			for (const TCHAR* Name : { TEXT("osds.World.SeamWeb"), TEXT("osds.World.SeamWeb.Pave"), TEXT("osds.World.SeamWeb.Ground"), TEXT("osds.World.SeamWeb.Paint"), TEXT("osds.World.SeamWeb.Mesh") })
			{
				if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name))
				{
					Saved.Emplace(V, V->GetInt());
					V->Set(FCString::Strcmp(Name, TEXT("osds.World.SeamWeb")) == 0 ? Web : 1, ECVF_SetByCode);
				}
			}
		}
		~FSwitches() { for (const auto& P : Saved) P.Key->Set(P.Value, ECVF_SetByCode); }
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebJoins, "OSDS.World.SeamWeb.Joins", OsdsWebJoinTest::Flags)
bool FOsdsWebJoins::RunTest(const FString& Parameters)
{
	using namespace OsdsWebJoinTest;
	struct FCase { const TCHAR* Name; TArray<FWay> Ways; };
	const TArray<FCase> Cases = {
		{ TEXT("crossing"), {
			FWay{ TEXT("primary"), { FVector2d(0.05, 0.5), FVector2d(0.95, 0.5) }, 12.0, 0 },
			FWay{ TEXT("minor"), { FVector2d(0.5, 0.05), FVector2d(0.5, 0.5) }, 8.0, 0 },
			FWay{ TEXT("minor"), { FVector2d(0.5, 0.5), FVector2d(0.5, 0.95) }, 8.0, 0 } } },
		{ TEXT("tee"), {
			FWay{ TEXT("secondary"), { FVector2d(0.05, 0.4), FVector2d(0.95, 0.6) }, 10.0, 0 },
			FWay{ TEXT("minor"), { FVector2d(0.5, 0.5), FVector2d(0.45, 0.95) }, 7.0, 0 } } },
		{ TEXT("bend"), {
			FWay{ TEXT("tertiary"), { FVector2d(0.05, 0.3), FVector2d(0.5, 0.5) }, 9.0, 0 },
			FWay{ TEXT("tertiary"), { FVector2d(0.5, 0.5), FVector2d(0.95, 0.35) }, 9.0, 0 } } },
		{ TEXT("merge"), {
			FWay{ TEXT("motorway"), { FVector2d(0.05, 0.5), FVector2d(0.95, 0.5) }, 11.0, 1 },
			FWay{ TEXT("motorway"), { FVector2d(0.05, 0.62), FVector2d(0.55, 0.5) }, 5.0, 1 } } },
		{ TEXT("lot"), {
			FWay{ TEXT("minor"), { FVector2d(0.5, 0.05), FVector2d(0.5, 0.3), FVector2d(0.5, 0.45), FVector2d(0.5, 0.6), FVector2d(0.5, 0.75), FVector2d(0.5, 0.95) }, 8.0, 0 },
			FWay{ TEXT("service"), { FVector2d(0.15, 0.45), FVector2d(0.5, 0.45) }, 6.0, 0 },
			FWay{ TEXT("service"), { FVector2d(0.15, 0.6), FVector2d(0.5, 0.6) }, 6.0, 0 },
			FWay{ TEXT("service"), { FVector2d(0.15, 0.45), FVector2d(0.15, 0.6) }, 6.0, 0 },
			FWay{ TEXT("service"), { FVector2d(0.5, 0.75), FVector2d(0.52, 0.75) }, 4.0, 0 },
			FWay{ TEXT("minor"), { FVector2d(0.5, 0.3), FVector2d(0.8, 0.12) }, 7.0, 0 } } },
	};
	for (const FCase& Case : Cases)
	{
		const FOsdsTileData Data = Place(Case.Ways);
		FMetrics Off, On;
		{
			FSwitches S(0);
			Off = Measure(*OsdsTileBuilder::Build(Data, TileM), Data);
		}
		{
			FSwitches S(1);
			const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, TileM);
			On = Measure(*B, Data);
			const OsdsSeamWeb::FAudit Joints = OsdsSeamWeb::Audit(*B);
			AddInfo(FString::Printf(TEXT("%s: Seam Web %.2f ms of a %.2f ms tile build; %s"), Case.Name, B->SeamWebMs, B->BuildMs, *Joints.ToString()));
			// The wheel's own measure (OsdsRoadCheck::FindSteps, 2 cm in 10 cm): the merge had 2.3 cm.
			TestEqual(FString::Printf(TEXT("%s: jolts over 2 cm on a wheel line (worst %.1f cm)"), Case.Name, Joints.WorstStepCm), Joints.Steps, 0);
			TestTrue(FString::Printf(TEXT("%s: every way was built"), Case.Name), B->Roads.Ribbons.Num() > 0 && !Case.Ways.ContainsByPredicate([](const FWay& W) { return !FOsdsRoadNetwork::IsDrivableClass(W.Class); }));
			// Two ways of one street that meet at a bend are chained into one ribbon: nothing to join.
			if (B->Roads.Ribbons.Num() > 1) TestTrue(FString::Printf(TEXT("%s: a region was made"), Case.Name), B->SeamWebRegions > 0);
			else TestEqual(FString::Printf(TEXT("%s: only the bend is one ribbon"), Case.Name), FString(Case.Name), FString(TEXT("bend")));
			TestEqual(FString::Printf(TEXT("%s: no region failed (%s)"), Case.Name, *FString::Join(B->SeamWebFailures, TEXT("; "))), B->SeamWebFailures.Num(), 0);
		}
		AddInfo(FString::Printf(TEXT("%s off: gap %.0f cm, overlap %.2f m2, step %.1f cm, collision %.2f cm (%s)"), Case.Name, Off.GapCm, Off.OverlapM2, Off.StepCm, Off.CollisionCm, *Off.Where));
		AddInfo(FString::Printf(TEXT("%s on: gap %.0f cm, overlap %.2f m2, step %.1f cm, collision %.2f cm, %d samples (%s)"), Case.Name, On.GapCm, On.OverlapM2, On.StepCm, On.CollisionCm, On.Samples, *On.Where));
		TestTrue(FString::Printf(TEXT("%s: no gap over 5 cm where the map joins the ways (%s)"), Case.Name, *On.Where), On.GapCm <= 5.0);
		TestTrue(FString::Printf(TEXT("%s: no road faces over each other (%.3f m2)"), Case.Name, On.OverlapM2), On.OverlapM2 <= 0.01);
		TestTrue(FString::Printf(TEXT("%s: no step over 2 cm (%.2f cm)"), Case.Name, On.StepCm), On.StepCm <= 2.0);
		TestTrue(FString::Printf(TEXT("%s: collision faces are the drawn faces (%.2f cm)"), Case.Name, On.CollisionCm), On.CollisionCm <= 0.5);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebJoinSurface, "OSDS.World.SeamWeb.JoinSurface", OsdsWebJoinTest::Flags)
bool FOsdsWebJoinSurface::RunTest(const FString& Parameters)
{
	using namespace OsdsWebJoinTest;
	// A gravel street ends on a paved road: after the join each face is still what its own road is.
	const FOsdsTileData Data = Place({
		FWay{ TEXT("primary"), { FVector2d(0.05, 0.5), FVector2d(0.95, 0.5) }, 12.0, 0 },
		FWay{ TEXT("minor"), { FVector2d(0.5, 0.5), FVector2d(0.5, 0.95) }, 8.0, 0, TEXT("unpaved") } });
	FSwitches S(1);
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, TileM);
	const FOsdsMeshData& M = B->Layer(ELayer::Asphalt);
	TestTrue(TEXT("the join was meshed"), B->SeamWebRegions > 0);
	TestEqual(TEXT("one type for every concrete face"), B->ConcreteSurface.Num(), B->Layer(ELayer::Concrete).Indices.Num() / 3);
	if (!TestEqual(TEXT("one type for every road face"), B->AsphaltSurface.Num(), M.Indices.Num() / 3)) return false;
	auto TypeAt = [&](FVector2d P)
	{
		for (int32 F = 0; F < B->AsphaltSurface.Num(); ++F)
		{
			const FVector2d A(M.Positions[M.Indices[3 * F]]), C(M.Positions[M.Indices[3 * F + 1]]), D(M.Positions[M.Indices[3 * F + 2]]);
			const double Det = Cross(C - A, D - A);
			if (Det > -1.e-6) continue;
			const double U = Cross(P - A, D - A) / Det, V = Cross(C - A, P - A) / Det;
			if (U >= 0.0 && V >= 0.0 && U + V <= 1.0) return static_cast<EOsdsSurfaceType>(B->AsphaltSurface[F]);
		}
		return EOsdsSurfaceType::Unknown;
	};
	// In the crossing, 6 m past the main road's edge (still in the joined mesh or beside it), and far up the street.
	TestTrue(TEXT("paved in the crossing"), TypeAt(FVector2d(10003.0, 10307.0)) != EOsdsSurfaceType::Gravel && TypeAt(FVector2d(10003.0, 10307.0)) != EOsdsSurfaceType::Unknown);
	TestTrue(TEXT("gravel 6 m past the main road's edge"), TypeAt(FVector2d(10003.0, 11213.0)) == EOsdsSurfaceType::Gravel);
	TestTrue(TEXT("gravel up the street"), TypeAt(FVector2d(10003.0, 15011.0)) == EOsdsSurfaceType::Gravel);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebTimeLimit, "OSDS.World.SeamWeb.TimeLimit", OsdsWebJoinTest::Flags)
bool FOsdsWebTimeLimit::RunTest(const FString& Parameters)
{
	using namespace OsdsWebJoinTest;
	IConsoleVariable* Limit = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.SeamWeb.LimitMs"));
	if (!TestNotNull(TEXT("the time limit's console variable"), Limit)) return false;
	const FOsdsTileData Data = Place({
		FWay{ TEXT("primary"), { FVector2d(0.05, 0.5), FVector2d(0.95, 0.5) }, 12.0, 0 },
		FWay{ TEXT("minor"), { FVector2d(0.5, 0.05), FVector2d(0.5, 0.95) }, 8.0, 0 } });
	AddExpectedMessagePlain(TEXT("a paved region keeps its old pieces"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 0);
	FSwitches S(1);
	const float Was = Limit->GetFloat();
	Limit->Set(0.00001f, ECVF_SetByCode);
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, TileM);
	Limit->Set(Was, ECVF_SetByCode);
	TestEqual(TEXT("no region was made"), B->SeamWebRegions, 0);
	if (!TestTrue(TEXT("the failure is kept"), B->SeamWebFailures.Num() > 0)) return false;
	AddInfo(B->SeamWebFailures[0]);
	TestTrue(TEXT("it says why and where"), B->SeamWebFailures[0].Contains(TEXT("time limit")) && B->SeamWebFailures[0].Contains(TEXT("primary")));
	TestTrue(TEXT("the old road is still there"), !B->Layer(ELayer::Asphalt).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebOval, "OSDS.World.SeamWeb.Oval", OsdsWebJoinTest::Flags)
bool FOsdsWebOval::RunTest(const FString& Parameters)
{
	using namespace OsdsWebJoinTest;
	// The start tile of three banked tracks, each with its lap, and beside it what such places have: a pit road 6 m inside
	// the bottom edge, a link from it onto the lap, and a street that the map runs from the infield across the track.
	// Flat ground near the track's own height; everything else is the rule, the same at every oval.
	IConsoleVariable* TracksVar = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.SeamWeb.Tracks"));
	if (!TestNotNull(TEXT("the tracks' switch"), TracksVar)) return false;
	const int32 TracksWas = TracksVar->GetInt();
	FSwitches S(1);
	TracksVar->Set(1, ECVF_SetByCode);
	for (const TCHAR* TrackId : { TEXT("bristol"), TEXT("daytona"), TEXT("kansas") })
	{
		const FOsdsTrack* Track = OsdsTracks::Find(TrackId);
		if (!TestNotNull(FString::Printf(TEXT("%s: curated"), TrackId), Track)) continue;
		const FVector2d TileF = OsdsGeo::LonLatToTile(Track->StartLon, Track->StartLat);
		FOsdsTileData Data;
		Data.Id = FIntPoint(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
		const double SideM = OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Data.Id.Y));
		FOsdsTrackFrame Frame;
		if (!TestTrue(FString::Printf(TEXT("%s: a frame"), TrackId), OsdsTracks::MakeFrame(*Track, Data.Id, SideM, Frame))) continue;
		const TSharedPtr<const FOsdsTrackSurface> Surface = OsdsTracks::SurfaceFor(Frame);
		if (!TestTrue(FString::Printf(TEXT("%s: bundled heights"), TrackId), Surface.IsValid())) continue;

		// Nearest steps over the far side of the lap and still answers as if it had looked at all of it.
		{
			FOsdsTrackFrame Slow = Frame;
			Slow.MaxSegmentM = 0.0;
			int32 Wrong = 0;
			for (int32 K = 0; K < 2000; ++K)
			{
				const FVector2d P(SideM * (-1.0 + 3.0 * FMath::Frac(K * 0.6180339887)), SideM * (-1.0 + 3.0 * FMath::Frac(K * 0.7548776662)));
				double D0 = 0.0, D1 = 0.0, T0 = 0.0, T1 = 0.0;
				int32 V0 = 0, V1 = 0;
				FVector2d N0, N1;
				Frame.Nearest(P, D0, N0, nullptr, &V0, &T0);
				Slow.Nearest(P, D1, N1, nullptr, &V1, &T1);
				Wrong += V0 != V1 || D0 != D1 || T0 != T1;
			}
			TestEqual(FString::Printf(TEXT("%s: the quick nearest point is the nearest point"), TrackId), Wrong, 0);
		}

		const int32 N = Frame.Loop.Num() - 1;
		const double Half = 0.5 * FMath::Max(Track->WidthM, 1.0);
		// In: metres in from the bottom edge.
		auto At = [&](int32 K, double In) { K = (K % N + N) % N; return Frame.Loop[K] + Frame.Out[K] * (Frame.MappedOut[K] - Half - In); };
		auto Inside = [&](const FVector2d& P, double Margin) { return FMath::Min(P.X, P.Y) > Margin && FMath::Max(P.X, P.Y) < SideM - Margin; };
		// The longest run of the lap inside the tile.
		int32 First = 0, Count = 0;
		for (int32 K = 0; K < N; ++K)
		{
			int32 L = 0;
			while (L < N && Inside(At(K + L, -Half), 2.0) && Inside(At(K + L, 12.0), 2.0)) ++L;
			if (L > Count) { First = K; Count = L; }
		}
		if (!TestTrue(FString::Printf(TEXT("%s: 100 m of lap in the tile"), TrackId), Count > 20)) continue;
		double GroundZ = 0.0;
		for (int32 L = 0; L < Count; ++L)
		{
			double Z = 0.0, W = 0.0;
			OsdsTracks::SurfaceAt(Frame, *Surface, At(First + L, 6.0), Z, W);
			GroundZ += Z / Count;
		}
		Data.Grid = 32;
		Data.Heights.Init(static_cast<float>(GroundZ - 0.2), (Data.Grid + 1) * (Data.Grid + 1));
		auto Row = [&](const FString& Class, const TCHAR* Name, double WidthM) -> FOsdsRoadRow&
		{
			FOsdsRoadRow& R = Data.Roads.AddDefaulted_GetRef();
			R.Class = Class; R.Name = Name; R.WidthM = WidthM;
			return R;
		};
		{
			FOsdsRoadRow& Lap = Row(OsdsTracks::RacewayClass, TEXT(""), Track->WidthM);
			for (int32 L = 0; L < Count; ++L) Lap.Points.Add(At(First + L, -Half) / SideM);
		}
		{
			FOsdsRoadRow& Pit = Row(OsdsTracks::RacewayClass, TEXT("Pit Road"), 8.0);
			for (int32 L = 2; L < Count - 2; ++L) Pit.Points.Add(At(First + L, 6.0) / SideM);
		}
		{
			FOsdsRoadRow& Link = Row(OsdsTracks::RacewayClass, TEXT("Pit Link"), 6.0);
			for (int32 L = 0; L <= 8; ++L) Link.Points.Add(At(First + Count / 3 + L, FMath::Lerp(6.0, -4.0, L / 8.0)) / SideM);
		}
		const int32 Mid = First + 2 * Count / 3;
		{
			FOsdsRoadRow& Street = Row(TEXT("minor"), TEXT("Infield Street"), 7.0);
			for (double In = 60.0; In >= -2.0 * Half + 1.0; In -= 5.0) if (Inside(At(Mid, In), 1.0)) Street.Points.Add(At(Mid, In) / SideM);
			if (!TestTrue(FString::Printf(TEXT("%s: a street onto the track"), TrackId), Street.Points.Num() >= 4)) continue;
		}
		const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
		TestTrue(FString::Printf(TEXT("%s: one ground"), TrackId), B->Roads.bOneGround);

		// The same tile without the street: the only paint the street could add is what differs on the racing surface.
		FOsdsTileData NoStreet = Data;
		NoStreet.Roads.Pop();
		const TSharedRef<FOsdsTileBuild> Bare = OsdsTileBuilder::Build(NoStreet, SideM);
		auto PaintOnTrack = [&](const FOsdsTileBuild& Built)
		{
			const FOsdsMeshData& M = Built.Layer(ELayer::Paint);
			double M2 = 0.0;
			for (int32 I = 0; I + 2 < M.Indices.Num(); I += 3)
			{
				const FVector A = M.Positions[M.Indices[I]], C = M.Positions[M.Indices[I + 1]], D = M.Positions[M.Indices[I + 2]];
				const double In = OsdsTracks::InFromBottomEdge(Frame, FVector2d(A + C + D) / 300.0);
				if (In < 0.0 && In > -2.0 * Half) M2 += 0.5e-4 * FMath::Abs(Cross(FVector2d(C - A), FVector2d(D - A)));
			}
			return M2;
		};
		const double StreetPaintM2 = PaintOnTrack(*B) - PaintOnTrack(*Bare);

		const FTop Road(B->Layer(ELayer::Asphalt)), Ground(B->Layer(ELayer::Terrain));
		TArray<double> Hs, Gs;
		int32 Samples = 0, Holes = 0, Buried = 0;
		double OffLapCm = 0.0, OffPitCm = 0.0, SplitCm = 0.0, JumpCm = 0.0, GroundJumpCm = 0.0;
		FString WorstAt;
		for (int32 L = 3; L < Count - 3; ++L)
		{
			double PrevOff = TNumericLimits<double>::Max();
			bool bPrevRoad = false;
			for (double In = -2.0 * Half + 1.0; In <= 9.0; In += 0.05)
			{
				const FVector2d P = At(First + L, In);
				double Z = 0.0, W = 0.0;
				if (!OsdsTracks::SurfaceAt(Frame, *Surface, P, Z, W) || W < 0.999) { PrevOff = TNumericLimits<double>::Max(); continue; }
				Road.At(P * 100.0, Hs);
				Ground.At(P * 100.0, Gs);
				++Samples;
				const bool bRoad = !Hs.IsEmpty();
				if (!bRoad && Gs.IsEmpty()) { ++Holes; PrevOff = TNumericLimits<double>::Max(); continue; }
				double Top = TNumericLimits<double>::Lowest(), Low = TNumericLimits<double>::Max();
				for (double H : Hs) { Top = FMath::Max(Top, H); Low = FMath::Min(Low, H); }
				double GroundTop = TNumericLimits<double>::Lowest();
				for (double H : Gs) GroundTop = FMath::Max(GroundTop, H);
				if (bRoad)
				{
					SplitCm = FMath::Max(SplitCm, Top - Low);
					if (GroundTop > Top + 0.5) ++Buried;
				}
				const double Off = FMath::Max(Top, GroundTop) - Z * 100.0;
				if (bRoad) (In < -0.5 ? OffLapCm : OffPitCm) = FMath::Max(In < -0.5 ? OffLapCm : OffPitCm, FMath::Abs(Off));
				if (PrevOff < 1.e9)
				{
					double& Jump = bRoad && bPrevRoad ? JumpCm : GroundJumpCm;
					if (FMath::Abs(Off - PrevOff) > Jump)
					{
						Jump = FMath::Abs(Off - PrevOff);
						WorstAt = FString::Printf(TEXT("(%.1f, %.1f) m, %.2f m in from the bottom edge"), P.X, P.Y, In);
					}
				}
				PrevOff = Off;
				bPrevRoad = bRoad;
			}
		}
		const OsdsSeamWeb::FAudit A = OsdsSeamWeb::Audit(*B);
		AddInfo(FString::Printf(TEXT("%s: %d samples; off the oval's surface: lap %.2f cm, pit road and links %.2f cm; step on paving %.2f cm, to the ground %.2f cm (%s); two faces at a point %.2f cm; ground over paving %d; holes %d; street paint on the track %.3f m2; web %.1f ms of %.1f; %s"),
			TrackId, Samples, OffLapCm, OffPitCm, JumpCm, GroundJumpCm, *WorstAt, SplitCm, Buried, Holes, StreetPaintM2, B->SeamWebMs, B->BuildMs, *A.ToString()));
		TestTrue(FString::Printf(TEXT("%s: samples"), TrackId), Samples > 1000);
		TestTrue(FString::Printf(TEXT("%s: the lap is the oval's surface (%.2f cm)"), TrackId, OffLapCm), OffLapCm <= 2.0);
		// Chords over the 4 m where the bank rounds off: 1.5 m between columns at Bristol's 24 degrees is 3 cm.
		TestTrue(FString::Printf(TEXT("%s: the pit road and the link lie on it too (%.2f cm)"), TrackId, OffPitCm), OffPitCm <= 5.0);
		TestTrue(FString::Printf(TEXT("%s: no step over 2 cm between paved pieces (%.2f cm)"), TrackId, JumpCm), JumpCm <= 2.0);
		TestTrue(FString::Printf(TEXT("%s: one face at a point (%.2f cm)"), TrackId, SplitCm), SplitCm <= 2.0);
		TestTrue(FString::Printf(TEXT("%s: no paving over paving (%.2f m2)"), TrackId, A.OverlapM2), A.OverlapM2 <= 0.05);
		TestEqual(FString::Printf(TEXT("%s: ground above the paving"), TrackId), Buried, 0);
		TestEqual(FString::Printf(TEXT("%s: holes"), TrackId), Holes, 0);
		TestTrue(FString::Printf(TEXT("%s: no street paint on the track (%.3f m2)"), TrackId, StreetPaintM2), StreetPaintM2 <= 0.01);
	}
	TracksVar->Set(TracksWas, ECVF_SetByCode);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebMedian, "OSDS.World.SeamWeb.Median", OsdsWebJoinTest::Flags)
bool FOsdsWebMedian::RunTest(const FString& Parameters)
{
	using namespace OsdsWebJoinTest;
	// Two carriageways of a divided road with a few metres of ground between them: the ground there runs from edge to
	// edge, not down into pits where the builder had held it under the paving.
	const FOsdsTileData Data = Place({
		FWay{ TEXT("primary"), { FVector2d(0.05, 0.47), FVector2d(0.95, 0.47) }, 8.0, 1 },
		FWay{ TEXT("primary"), { FVector2d(0.95, 0.53), FVector2d(0.05, 0.53) }, 8.0, 1 } });
	FSwitches S(1);
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, TileM);
	const FTop Road(B->Layer(ELayer::Asphalt)), Ground(B->Layer(ELayer::Terrain));
	TArray<double> Hs;
	int32 Strips = 0;
	double Pit = 0.0;
	for (double X = 4000.0; X <= 16000.0; X += 50.0)
	{
		double Before = 0.0, Lowest = TNumericLimits<double>::Max();
		bool bRoad = false, bGround = false;
		for (double Y = 9400.0; Y <= 10600.0; Y += 10.0)
		{
			Road.At(FVector2d(X, Y), Hs);
			if (!Hs.IsEmpty())
			{
				const double Z = FMath::Max(Hs);
				if (bGround && bRoad) { ++Strips; Pit = FMath::Max(Pit, FMath::Min(Before, Z) - Lowest); }
				Before = Z; bRoad = true; bGround = false; Lowest = TNumericLimits<double>::Max();
				continue;
			}
			Ground.At(FVector2d(X, Y), Hs);
			if (Hs.IsEmpty()) { AddError(FString::Printf(TEXT("a hole in the median at (%.1f, %.1f) m"), X / 100.0, Y / 100.0)); return false; }
			Lowest = FMath::Min(Lowest, FMath::Max(Hs));
			bGround = true;
		}
	}
	AddInfo(FString::Printf(TEXT("median: %d strips across, the deepest %.1f cm under its lower edge"), Strips, Pit));
	TestTrue(TEXT("there is ground between the carriageways"), Strips > 100);
	TestTrue(FString::Printf(TEXT("no pit over 15 cm between them (%.1f cm)"), Pit), Pit <= 15.0);
	return true;
}

#endif

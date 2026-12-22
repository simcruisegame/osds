// Copyright OSDS contributors. All Rights Reserved.

#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "Vehicle/OsdsSurfaces.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadCheck.h"
#include "World/OsdsSeamWeb.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTrackDetail.h"
#include "World/OsdsTracks.h"
#include "World/OsdsTransitions.h"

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

	/** Area (m^2) of a street's paving that looks up and whose middle bOn takes (Tile metres). A race track's own faces have
	 *  vertex alpha 0.5 or 0.25, a street's and every shoulder's 0.85 or 1 (OsdsTileBuilder), also where they are cut. */
	double StreetPavingM2(const FOsdsTileBuild& B, TFunctionRef<bool(const FVector2d&)> bOn)
	{
		const FOsdsMeshData& M = B.Layer(ELayer::Asphalt);
		double Cm2 = 0.0;
		for (int32 I = 0; I + 2 < M.Indices.Num(); I += 3)
		{
			const int32 V0 = M.Indices[I], V1 = M.Indices[I + 1], V2 = M.Indices[I + 2];
			if (FMath::Min3(M.Colors[V0].A, M.Colors[V1].A, M.Colors[V2].A) < 0.7f) continue;
			const FVector2d A(M.Positions[V0]), C(M.Positions[V1]), D(M.Positions[V2]);
			const double Twice = Cross(C - A, D - A);
			if (Twice < -1.e-3 && bOn((A + C + D) / 300.0)) Cm2 -= 0.5 * Twice;
		}
		return Cm2 * 1.e-4;
	}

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
	// the bottom edge (not along the first quarter: bare apron there), a link from it onto the lap, and a street that the map
	// runs from the infield across the track: square to it, and 30 and 45 degrees off.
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
			for (int32 L = Count / 4; L < Count - 2; ++L) Pit.Points.Add(At(First + L, 6.0) / SideM);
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
		// The finished tile's paint. The venue rule alone takes street paint off a track, so this does not show that the
		// street ends at the lap; the street's own checks (Street below) do.
		const double StreetPaintM2 = PaintOnTrack(*B) - PaintOnTrack(*Bare);

		// A street ends under the lap's edge: its ribbon goes no farther than its last corner needs (across the whole track
		// without the track rules), and none of its paving is left on the racing surface, over the lap or under it.
		auto Street = [&](const FOsdsTileBuild& Built, const TCHAR* Name, double OffDeg)
		{
			double Deepest = 0.0, HalfW = 0.0;
			for (const FOsdsRibbon& R : Built.Roads.Ribbons)
			{
				if (R.Name != Name) continue;
				for (const FOsdsRibbonStation& St : R.St)
				{
					Deepest = FMath::Min(Deepest, OsdsTracks::InFromBottomEdge(Frame, St.C));
					HalfW = FMath::Max(HalfW, St.HalfW);
				}
			}
			// 1.2 m past the edge at both corners (VenueUnderM), and 0.5 m for the lap's curve (estimate).
			const double Allowed = HalfW * FMath::Sin(FMath::DegreesToRadians(OffDeg)) + 1.2 + 0.5;
			// The lap is smoothed in plan: about 10 cm in Bristol's 75 m turns (sigma 4 m), so 30 cm up its surface counts (estimate).
			const double OnLapM2 = StreetPavingM2(Built, [&](const FVector2d& P)
			{
				const double In = OsdsTracks::InFromBottomEdge(Frame, P);
				return In < -0.3 && In > -2.0 * Half + 0.3;
			});
			AddInfo(FString::Printf(TEXT("%s, street %.0f deg off square: %.2f m under the lap (%.2f allowed), %.3f m2 of it left on the lap"), TrackId, OffDeg, -Deepest, Allowed, OnLapM2));
			TestTrue(FString::Printf(TEXT("%s, %.0f deg: the street was built"), TrackId, OffDeg), HalfW > 0.0);
			TestTrue(FString::Printf(TEXT("%s, %.0f deg: the street ends at the lap's edge (%.2f m past it)"), TrackId, OffDeg, -Deepest), -Deepest <= Allowed);
			TestTrue(FString::Printf(TEXT("%s, %.0f deg: no street paving on the racing surface (%.3f m2)"), TrackId, OffDeg, OnLapM2), OnLapM2 <= 0.05);
		};
		Street(*B, TEXT("Infield Street"), 0.0);

		// The same street at an angle: paved all the way across its width up to the lap, no wedge of ground at a corner.
		for (const double OffDeg : { 30.0, 45.0 })
		{
			const FVector2d Edge = At(Mid, 0.0), Outward = Frame.Out[(Mid % N + N) % N];
			const FVector2d Ahead = (At(Mid + 1, 0.0) - At(Mid - 1, 0.0)).GetSafeNormal();
			const double Turn = FMath::DegreesToRadians(OffDeg);
			const FVector2d Dir = (Outward * FMath::Cos(Turn) + Ahead * FMath::Sin(Turn)).GetSafeNormal(), Side(-Dir.Y, Dir.X);
			FOsdsTileData Angled = NoStreet;
			FOsdsRoadRow& Row2 = Angled.Roads.AddDefaulted_GetRef();
			Row2.Class = TEXT("minor"); Row2.Name = TEXT("Slanted Street"); Row2.WidthM = 7.0;
			for (double Run = -45.0; Run <= (2.0 * Half - 1.0) / FMath::Cos(Turn); Run += 5.0) if (Inside(Edge + Dir * Run, 1.0)) Row2.Points.Add((Edge + Dir * Run) / SideM);
			if (!TestTrue(FString::Printf(TEXT("%s, %.0f deg: a street onto the track"), TrackId, OffDeg), Row2.Points.Num() >= 4)) continue;
			const TSharedRef<FOsdsTileBuild> Slant = OsdsTileBuilder::Build(Angled, SideM);
			Street(*Slant, TEXT("Slanted Street"), OffDeg);
			const FTop Paved(Slant->Layer(ELayer::Asphalt));
			TArray<double> Zs;
			int32 Looked = 0, Raw = 0;
			double TwoCm = 0.0;
			FString RawAt;
			for (double Run = -14.0; Run <= 9.0; Run += 0.1)
			for (double Off = -3.4; Off <= 3.4 + 1.e-6; Off += 0.1)
			{
				const FVector2d P = Edge + Dir * Run + Side * Off;
				const double In = OsdsTracks::InFromBottomEdge(Frame, P);
				if (In > 5.0 || In < -2.5 || !Inside(P, 2.0)) continue;
				++Looked;
				Paved.At(P * 100.0, Zs);
				if (Zs.IsEmpty())
				{
					if (Raw++ == 0) RawAt = FString::Printf(TEXT("first at (%.1f, %.1f) m, %.2f m in from the bottom edge"), P.X, P.Y, In);
					continue;
				}
				TwoCm = FMath::Max(TwoCm, FMath::Max(Zs) - FMath::Min(Zs));
			}
			TestTrue(FString::Printf(TEXT("%s, %.0f deg: samples (%d)"), TrackId, OffDeg, Looked), Looked > 1000);
			TestEqual(FString::Printf(TEXT("%s, %.0f deg: raw ground between the street and the lap (%s)"), TrackId, OffDeg, *RawAt), Raw, 0);
			TestTrue(FString::Printf(TEXT("%s, %.0f deg: one face at a point (%.2f cm)"), TrackId, OffDeg, TwoCm), TwoCm <= 2.0);
		}

		const FTop Road(B->Layer(ELayer::Asphalt)), Ground(B->Layer(ELayer::Terrain));
		TArray<double> Hs, Gs;
		int32 Samples = 0, Holes = 0, Buried = 0, GroundSamples = 0;
		double OffGroundCm = 0.0;
		FString GroundAt, GroundJumpAt;
		// Bare ground takes the oval's height at its vertices. Between two of them, a cell's diagonal apart, it is a chord over
		// the 4 m in which the bank rounds off to level (ApronRoundM).
		const double DiagonalM = UE_DOUBLE_SQRT_2 * SideM / FMath::Max(1, B->TerrainN);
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
				// Up to 6.5 m in: the oval's hold ends at 8 m, and a triangle reaches a cell past the point.
				if (!bRoad && In >= 0.0 && In <= 6.5)
				{
					double Dist = 0.0, Deg = 0.0, Chord = 0.0;
					FVector2d OutN;
					if (In < 5.5 && Frame.Nearest(P, Dist, OutN, &Deg)) Chord = 100.0 * FMath::Tan(FMath::DegreesToRadians(FMath::Max(Deg, 0.0))) / 4.0 * DiagonalM * DiagonalM / 8.0;
					++GroundSamples;
					if (FMath::Abs(Off) - Chord > OffGroundCm)
					{
						OffGroundCm = FMath::Abs(Off) - Chord;
						GroundAt = FString::Printf(TEXT("(%.1f, %.1f) m, %.2f m in from the bottom edge"), P.X, P.Y, In);
					}
				}
				if (bRoad) (In < -0.5 ? OffLapCm : OffPitCm) = FMath::Max(In < -0.5 ? OffLapCm : OffPitCm, FMath::Abs(Off));
				if (PrevOff < 1.e9)
				{
					double& Jump = bRoad && bPrevRoad ? JumpCm : GroundJumpCm;
					if (FMath::Abs(Off - PrevOff) > Jump)
					{
						Jump = FMath::Abs(Off - PrevOff);
						(bRoad && bPrevRoad ? WorstAt : GroundJumpAt) = FString::Printf(TEXT("(%.1f, %.1f) m, %.2f m in from the bottom edge"), P.X, P.Y, In);
					}
				}
				PrevOff = Off;
				bPrevRoad = bRoad;
			}
		}
		const OsdsSeamWeb::FAudit A = OsdsSeamWeb::Audit(*B);
		AddInfo(FString::Printf(TEXT("%s: %d samples; off the oval's surface: lap %.2f cm, pit road and links %.2f cm; step on paving %.2f cm (%s), to the ground %.2f cm (%s); bare ground %.2f cm (%d samples, %s); two faces at a point %.2f cm; ground over paving %d; holes %d; street paint on the track %.3f m2; web %.1f ms of %.1f; %s"),
			TrackId, Samples, OffLapCm, OffPitCm, JumpCm, *WorstAt, GroundJumpCm, *GroundJumpAt, OffGroundCm, GroundSamples, *GroundAt, SplitCm, Buried, Holes, StreetPaintM2, B->SeamWebMs, B->BuildMs, *A.ToString()));
		TestTrue(FString::Printf(TEXT("%s: samples"), TrackId), Samples > 1000);
		TestTrue(FString::Printf(TEXT("%s: the lap is the oval's surface (%.2f cm)"), TrackId, OffLapCm), OffLapCm <= 2.0);
		// Chords over the 4 m where the bank rounds off: 1.5 m between columns at Bristol's 24 degrees is 3 cm.
		TestTrue(FString::Printf(TEXT("%s: the pit road and the link lie on it too (%.2f cm)"), TrackId, OffPitCm), OffPitCm <= 5.0);
		TestTrue(FString::Printf(TEXT("%s: no step over 2 cm between paved pieces (%.2f cm)"), TrackId, JumpCm), JumpCm <= 2.0);
		// The ground beside them is the oval's surface too, no trench: 1 cm the builder keeps it under, 3 cm for the fade that
		// starts at 8 m (estimate). SeamWeb.OvalGround puts the ground 40 cm low and shows what the rule does.
		TestTrue(FString::Printf(TEXT("%s: bare ground beside the lap (%d samples)"), TrackId, GroundSamples), GroundSamples > 100);
		TestTrue(FString::Printf(TEXT("%s: that ground is the oval's surface (%.2f cm, %s)"), TrackId, OffGroundCm, *GroundAt), OffGroundCm <= 4.0);
		// In 5 cm: the paving's 2 cm, and 1.25 cm of the 1:4 the ground may slope beside an edge (estimate).
		TestTrue(FString::Printf(TEXT("%s: no ledge between paving and ground (%.2f cm, %s)"), TrackId, GroundJumpCm, *GroundJumpAt), GroundJumpCm <= 3.25);
		TestTrue(FString::Printf(TEXT("%s: one face at a point (%.2f cm)"), TrackId, SplitCm), SplitCm <= 2.0);
		TestTrue(FString::Printf(TEXT("%s: no paving over paving (%.2f m2)"), TrackId, A.OverlapM2), A.OverlapM2 <= 0.05);
		TestEqual(FString::Printf(TEXT("%s: ground above the paving"), TrackId), Buried, 0);
		TestEqual(FString::Printf(TEXT("%s: holes"), TrackId), Holes, 0);
		TestTrue(FString::Printf(TEXT("%s: no street paint on the track (%.3f m2)"), TrackId, StreetPaintM2), StreetPaintM2 <= 0.01);
	}
	TracksVar->Set(TracksWas, ECVF_SetByCode);
	return true;
}

namespace OsdsWebJoinTest
{
	/** Adds a line (global Tile units) to a Tile's raceways, clipped to the Tile as the map's rows are. */
	void AddRaceway(FOsdsTileData& Data, const TCHAR* Name, double WidthM, const TArray<FVector2d>& Line)
	{
		const FVector2d Origin(Data.Id.X, Data.Id.Y);
		FOsdsRoadRow Row;
		Row.Class = OsdsTracks::RacewayClass;
		Row.Name = Name;
		Row.WidthM = WidthM;
		auto Flush = [&]()
		{
			if (Row.Points.Num() >= 2) Data.Roads.Add(Row);
			Row.Points.Reset();
		};
		for (int32 I = 0; I + 1 < Line.Num(); ++I)
		{
			const FVector2d A = Line[I] - Origin, C = Line[I + 1] - Origin;
			double T0 = 0.0, T1 = 1.0;
			if (!OsdsTrackDetail::ClipToSquare(A, C, 1.0, T0, T1)) { Flush(); continue; }
			if (T0 > 0.0 || Row.Points.IsEmpty()) { Flush(); Row.Points.Add(FMath::Lerp(A, C, T0)); }
			Row.Points.Add(FMath::Lerp(A, C, T1));
			if (T1 < 1.0) Flush();
		}
		Flush();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebOvalSeam, "OSDS.World.SeamWeb.OvalSeam", OsdsWebJoinTest::Flags)
bool FOsdsWebOvalSeam::RunTest(const FString& Parameters)
{
	using namespace OsdsWebJoinTest;
	// Every bundled oval, the two Tiles where its lap crosses their edge at the smallest angle: each draws the lap up to a line
	// square to it, so a long wedge of each Tile is the other one's lap. A road course comes from the infield onto the lap
	// there, as at Kansas (its lines, its shoulders and the ground lay across the banking, 2026-12-22). On the racing surface
	// only the lap: no ground at it or over it, no shoulder, no other road's paving, no line but its own at its edges.
	// Three ways: the lap on the curated line; the lap 1 m either side of it over 40 m, as the map's own line wanders
	// (Talladega 1.14 m within a wedge); and with the paved apron (osds.World.OvalApron) on.
	struct FCase { const TCHAR* Name; double WanderM; int32 Apron; };
	const FCase Cases[] = { { TEXT("on its line"), 0.0, 0 }, { TEXT("wandering"), 1.0, 0 }, { TEXT("with an apron"), 0.0, 1 } };
	constexpr double EdgeM = 1.6; // the lap's own edge lines (a double one ends 0.71 m in), and the 0.8 m its edge may lie off the curated one (estimate)
	IConsoleVariable* TracksVar = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.SeamWeb.Tracks"));
	IConsoleVariable* ApronVar = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.OvalApron"));
	if (!TestNotNull(TEXT("the tracks' switch"), TracksVar) || !TestNotNull(TEXT("the apron's switch"), ApronVar)) return false;
	const int32 TracksWas = TracksVar->GetInt(), ApronWas = ApronVar->GetInt();
	FSwitches S(1);
	TracksVar->Set(1, ECVF_SetByCode);
	int32 Ovals = 0;
	for (const FOsdsTrack& Track : OsdsTracks::All())
	{
		// A road course on an oval has the oval's own centre: the world lays the first of the two there.
		if (!Track.bBanked || OsdsTracks::Near(Track.CentreLon, Track.CentreLat) != &Track) continue;
		const FVector2d StartF = OsdsGeo::LonLatToTile(Track.StartLon, Track.StartLat);
		const FIntPoint Home(FMath::FloorToInt(StartF.X), FMath::FloorToInt(StartF.Y));
		const double SideM = OsdsGeo::TileSizeMetres(Track.StartLat);
		FOsdsTrackFrame HomeFrame;
		if (!TestTrue(Track.Id + TEXT(": a frame"), OsdsTracks::MakeFrame(Track, Home, SideM, HomeFrame))) continue;
		const int32 N = HomeFrame.Loop.Num() - 1;
		const double Half = 0.5 * FMath::Max(Track.WidthM, 1.0);
		auto Global = [&](int32 K, double OutM)
		{
			K = (K % N + N) % N;
			return FVector2d(Home.X, Home.Y) + (HomeFrame.Loop[K] + HomeFrame.Out[K] * (HomeFrame.MappedOut[K] + OutM)) / SideM;
		};
		auto TileOf = [](const FVector2d& G) { return FIntPoint(FMath::FloorToInt(G.X), FMath::FloorToInt(G.Y)); };
		// How many of the loop's 5 m steps from a crossing its line stays in the crossing's two Tiles, up to 41.
		auto Stay = [&](int32 K, int32 Step, const FIntPoint& One, const FIntPoint& Two)
		{
			int32 Count = 0;
			for (; Count <= 40; ++Count)
			{
				const FIntPoint At = TileOf(Global(K + Step * Count, 0.0));
				if (At != One && At != Two) break;
			}
			return Count;
		};
		int32 Crossing = INDEX_NONE, Before = 0, After = 0;
		double Least = 2.0;
		for (int32 K = 0; K < N; ++K)
		{
			const FVector2d A = Global(K, 0.0), C = Global(K + 1, 0.0);
			const FIntPoint D = TileOf(C) - TileOf(A);
			if (FMath::Abs(D.X) + FMath::Abs(D.Y) != 1) continue;
			const int32 Back = Stay(K, -1, TileOf(A), TileOf(C)), On = Stay(K, 1, TileOf(A), TileOf(C));
			if (FMath::Min(Back, On) < 12) continue; // a third Tile's lap would lie in what is looked at
			const FVector2d Way = (C - A).GetSafeNormal();
			const double Slant = FMath::Abs(D.X != 0 ? Way.X : Way.Y);
			if (Slant < Least) { Least = Slant; Crossing = K; Before = Back / 2; After = On / 2; }
		}
		if (Crossing == INDEX_NONE) { AddInfo(Track.Id + TEXT(": no crossing with 60 m of lap either side in its two Tiles")); continue; }
		++Ovals;
		const FIntPoint Ids[2] = { TileOf(Global(Crossing, 0.0)), TileOf(Global(Crossing + 1, 0.0)) };
		for (const FCase& Case : Cases)
		{
		ApronVar->Set(Case.Apron, ECVF_SetByCode);
		TArray<FVector2d> Lap, Course;
		// The loop's vertices lie 5 m apart: a wave of 80 m, nothing at the crossing, the lap's own line again 160 m from it.
		for (int32 K = 0; K <= N; ++K)
		{
			int32 From = ((K - Crossing) % N + N) % N;
			if (From > N / 2) From -= N;
			Lap.Add(Global(K, FMath::Abs(From) < 32 ? Case.WanderM * FMath::Sin(2.0 * UE_DOUBLE_PI * From / 16.0) : 0.0));
		}
		for (int32 O = -30; O <= 5; ++O) Course.Add(Global(Crossing + O, -FMath::Clamp((5 - O) / 25.0, 0.0, 1.0) * 14.0));
		TMap<FIntPoint, TSharedRef<FOsdsTileBuild>> Built;
		FOsdsTrackFrame Frames[2];
		for (int32 Which = 0; Which < 2; ++Which)
		{
			const bool bFrame = OsdsTracks::MakeFrame(Track, Ids[Which], SideM, Frames[Which]);
			const TSharedPtr<const FOsdsTrackSurface> Surface = bFrame ? OsdsTracks::SurfaceFor(Frames[Which]) : nullptr;
			if (!TestTrue(Track.Id + TEXT(": a Tile frame and bundled heights"), Surface.IsValid()))
			{
				ApronVar->Set(ApronWas, ECVF_SetByCode);
				TracksVar->Set(TracksWas, ECVF_SetByCode);
				return false;
			}
			double Low = 0.0, Weight = 0.0;
			OsdsTracks::SurfaceAt(Frames[Which], *Surface, (Global(Crossing, -Half) - FVector2d(Ids[Which].X, Ids[Which].Y)) * SideM, Low, Weight);
			FOsdsTileData Data;
			Data.Id = Ids[Which];
			Data.Grid = 32;
			Data.Heights.Init(static_cast<float>(Low - 0.2), (Data.Grid + 1) * (Data.Grid + 1));
			AddRaceway(Data, TEXT(""), Track.WidthM, Lap);
			AddRaceway(Data, TEXT("Road Course"), Track.WidthM, Course);
			const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(Ids[Which], SideM, [&Built](const FIntPoint& P) -> const FOsdsTileBuild*
			{
				const TSharedRef<FOsdsTileBuild>* Found = Built.Find(P);
				return Found ? &Found->Get() : nullptr;
			});
			Built.Add(Ids[Which], OsdsTileBuilder::Build(Data, SideM, Contracts));
		}

		// Lines and shoulders well inside the lap's edges, in either Tile's drawing (also what it draws past its own edge).
		double PaintM2 = 0.0, ShoulderM2 = 0.0;
		for (int32 Which = 0; Which < 2; ++Which)
		{
			const FOsdsTrackFrame& Frame = Frames[Which];
			auto OnLap = [&](const FVector2d& P)
			{
				if (FVector2d::Distance(P, Frame.StartM) < Half + 15.0) return false; // the start line and its boxes
				const double In = OsdsTracks::InFromBottomEdge(Frame, P);
				return In < -EdgeM - Case.WanderM && In > -2.0 * Half + EdgeM + Case.WanderM;
			};
			const FOsdsTileBuild& B = *Built[Ids[Which]];
			ShoulderM2 += StreetPavingM2(B, OnLap);
			const FOsdsMeshData& M = B.Layer(ELayer::Paint);
			for (int32 I = 0; I + 2 < M.Indices.Num(); I += 3)
			{
				const FVector2d A(M.Positions[M.Indices[I]]), C(M.Positions[M.Indices[I + 1]]), D(M.Positions[M.Indices[I + 2]]);
				if (OnLap((A + C + D) / 300.0)) PaintM2 += 0.5e-4 * FMath::Abs(Cross(C - A, D - A));
			}
		}

		// Both Tiles' faces together, up to 100 m either way of the crossing.
		const FTop Road0(Built[Ids[0]]->Layer(ELayer::Asphalt)), Road1(Built[Ids[1]]->Layer(ELayer::Asphalt));
		const FTop Ground0(Built[Ids[0]]->Layer(ELayer::Terrain)), Ground1(Built[Ids[1]]->Layer(ELayer::Terrain));
		// Is P (Tile metres) on the lap as this Tile draws it, from its ribbon's stations: InM or more inside its edges and up to PastM past its ends?
		auto OnDrawnLap = [&](int32 Which, const FVector2d& P, double InM, double PastM)
		{
			for (const FOsdsRibbon& R : Built[Ids[Which]]->Roads.Ribbons)
			{
				if (!R.bTrack || !R.Name.IsEmpty()) continue; // the road course has a name
				for (int32 I = 0; I + 1 < R.St.Num(); ++I)
				{
					const FOsdsRibbonStation& A = R.St[I];
					const FOsdsRibbonStation& C = R.St[I + 1];
					const FVector2d D = C.C - A.C;
					const double Len = D.Size();
					if (Len < 1.e-3 || FVector2d::DistSquared(P, A.C) > FMath::Square(Len + A.HalfW + C.HalfW + PastM)) continue;
					const double Along = FVector2d::DotProduct(P - A.C, D) / Len, T = FMath::Clamp(Along / Len, 0.0, 1.0);
					if (Along < (I == 0 ? -PastM : 0.0) || Along > Len + (I + 2 == R.St.Num() ? PastM : 0.0)) continue;
					if (FMath::Abs(Cross(D, P - A.C)) / Len <= FMath::Lerp(static_cast<double>(A.HalfW), static_cast<double>(C.HalfW), T) - InM) return true;
				}
			}
			return false;
		};
		TArray<double> Hs;
		int32 Samples = 0, Raw = 0, Over = 0, Foreign = 0;
		FString OverAt;
		for (int32 O = -Before; O <= After; ++O)
		for (double OutM = -Half - (Case.Apron ? 5.5 : Case.WanderM); OutM <= Half + Case.WanderM; OutM += 0.2)
		{
			const FVector2d G = Global(Crossing + O, OutM);
			const FIntPoint Id = TileOf(G);
			if (Id != Ids[0] && Id != Ids[1]) continue; // a corner's third Tile is not built here
			FVector2d At[2];
			for (int32 Which = 0; Which < 2; ++Which) At[Which] = (G - FVector2d(Ids[Which].X, Ids[Which].Y)) * SideM;
			// Up to 0.2 m from the edges it is drawn with; with the apron on, what is paved inside its bottom edge too, past the road course's end.
			const bool bOnLap = OnDrawnLap(0, At[0], 0.2, 0.0) || OnDrawnLap(1, At[1], 0.2, 0.0);
			if (!bOnLap && !(Case.Apron && OutM < -Half && O > 8)) continue;
			// Where only one Tile draws the lap the other has no paving (its own lap's end lies up to 0.3 m over it; estimate).
			for (int32 Which = 0; Which < 2; ++Which)
			{
				if (!OnDrawnLap(1 - Which, At[1 - Which], 0.5 + Case.WanderM, 0.0) || OnDrawnLap(Which, At[Which], -0.5, 0.3)) continue;
				(Which == 0 ? Road0 : Road1).At(At[Which] * 100.0, Hs);
				Foreign += Hs.Num();
			}
			double Lowest = TNumericLimits<double>::Max(), Ground = TNumericLimits<double>::Lowest();
			for (int32 Which = 0; Which < 2; ++Which)
			{
				const FVector2d P = At[Which] * 100.0;
				(Which == 0 ? Road0 : Road1).At(P, Hs);
				for (double H : Hs) Lowest = FMath::Min(Lowest, H);
				(Which == 0 ? Ground0 : Ground1).At(P, Hs);
				for (double H : Hs) Ground = FMath::Max(Ground, H);
			}
			++Samples;
			if (Lowest == TNumericLimits<double>::Max()) { Raw += bOnLap ? 1 : 0; continue; }
			if (Ground > Lowest - 2.0 && Over++ == 0) OverAt = FString::Printf(TEXT("Tile %d_%d, %.1f m out from the line, %.1f cm over"), Id.X, Id.Y, OutM, Ground - Lowest);
		}
		const FString What = FString::Printf(TEXT("%s, the lap %s, Tiles %d_%d and %d_%d, %.0f degrees: %d samples, ground at the lap or over it %d (%s), no paving %d, other paving %d; foreign lines %.3f m2, shoulders %.3f m2"), *Track.Id, Case.Name,
			Ids[0].X, Ids[0].Y, Ids[1].X, Ids[1].Y, FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(Least, 0.0, 1.0))), Samples, Over, *OverAt, Raw, Foreign, PaintM2, ShoulderM2);
		AddInfo(What);
		TestTrue(What, Samples > 200 && Over == 0 && Raw == 0 && Foreign == 0 && PaintM2 <= 0.01 && ShoulderM2 <= 0.05);
		}
	}
	TestTrue(FString::Printf(TEXT("ovals looked at (%d)"), Ovals), Ovals >= 15);
	ApronVar->Set(ApronWas, ECVF_SetByCode);
	TracksVar->Set(TracksWas, ECVF_SetByCode);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebOvalApron, "OSDS.World.SeamWeb.OvalApron", OsdsWebJoinTest::Flags)
bool FOsdsWebOvalApron::RunTest(const FString& Parameters)
{
	using namespace OsdsWebJoinTest;
	// osds.World.OvalApron 1: paved from the lap's bottom edge in, in the lap's own surface kind, level with it. 0: as before.
	IConsoleVariable* ApronVar = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.OvalApron"));
	IConsoleVariable* TracksVar = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.SeamWeb.Tracks"));
	if (!TestNotNull(TEXT("the apron's switch"), ApronVar) || !TestNotNull(TEXT("the tracks' switch"), TracksVar)) return false;
	const int32 ApronWas = ApronVar->GetInt(), TracksWas = TracksVar->GetInt();
	FSwitches S(1);
	int32 Measured = 0;
	TracksVar->Set(1, ECVF_SetByCode);
	for (const TCHAR* TrackId : { TEXT("bristol"), TEXT("daytona"), TEXT("kansas") })
	{
		const FOsdsTrack* Track = OsdsTracks::Find(TrackId);
		if (!TestNotNull(FString::Printf(TEXT("%s: curated"), TrackId), Track)) continue;
		const FVector2d TileF = OsdsGeo::LonLatToTile(Track->StartLon, Track->StartLat);
		FOsdsTileData Data;
		Data.Id = FIntPoint(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
		// The start line's Tile, or the one with the most lap in it where the start line's holds little (Kansas).
		TMap<FIntPoint, int32> LapIn;
		for (int32 i = 0; i < Track->CourseLonLat.Num(); ++i)
		{
			const FVector2d &P0 = Track->CourseLonLat[i], &P1 = Track->CourseLonLat[(i + 1) % Track->CourseLonLat.Num()];
			const FVector2d A = OsdsGeo::LonLatToTile(P0.X, P0.Y), B = OsdsGeo::LonLatToTile(P1.X, P1.Y);
			const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector2d::Distance(A, B) * 100.0));
			for (int32 k = 0; k < Steps; ++k)
			{
				const FVector2d P = FMath::Lerp(A, B, static_cast<double>(k) / Steps);
				++LapIn.FindOrAdd(FIntPoint(FMath::FloorToInt(P.X), FMath::FloorToInt(P.Y)));
			}
		}
		if (LapIn.FindRef(Data.Id) < 40) // under about 0.4 of a Tile's side
		{
			int32 Most = 0;
			for (const TPair<FIntPoint, int32>& In : LapIn) if (In.Value > Most) { Most = In.Value; Data.Id = In.Key; }
		}
		const double SideM = OsdsGeo::TileSizeMetres(Track->StartLat);
		FOsdsTrackFrame Frame;
		if (!TestTrue(FString::Printf(TEXT("%s: a frame"), TrackId), OsdsTracks::MakeFrame(*Track, Data.Id, SideM, Frame))) continue;
		const TSharedPtr<const FOsdsTrackSurface> Surface = OsdsTracks::SurfaceFor(Frame);
		if (!TestTrue(FString::Printf(TEXT("%s: bundled heights"), TrackId), Surface.IsValid())) continue;
		const int32 N = Frame.Loop.Num() - 1;
		const double Half = 0.5 * FMath::Max(Track->WidthM, 1.0);
		auto At = [&](int32 K, double In) { K = (K % N + N) % N; return Frame.Loop[K] + Frame.Out[K] * (Frame.MappedOut[K] - Half - In); };
		TArray<FVector2d> Lap;
		for (int32 K = 0; K <= N; ++K) Lap.Add(FVector2d(Data.Id.X, Data.Id.Y) + At(K, -Half) / SideM);
		double Low = 0.0, Weight = 0.0;
		OsdsTracks::SurfaceAt(Frame, *Surface, Frame.StartM, Low, Weight);
		Data.Grid = 32;
		Data.Heights.Init(static_cast<float>(Low - 3.0), (Data.Grid + 1) * (Data.Grid + 1));
		AddRaceway(Data, TEXT(""), Track->WidthM, Lap);
		for (const int32 On : { 0, 1 })
		{
			ApronVar->Set(On, ECVF_SetByCode);
			const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, SideM);
			TestEqual(FString::Printf(TEXT("%s, apron %d: one surface type per road face"), TrackId, On), B->AsphaltSurface.Num(), B->Layer(ELayer::Asphalt).Indices.Num() / 3);
			const FTop Road(B->Layer(ELayer::Asphalt)), Ground(B->Layer(ELayer::Terrain));
			TArray<double> Hs, Gs;
			int32 Samples = 0, Paved = 0, Buried = 0;
			double OffCm = 0.0;
			for (int32 K = 0; K < N; ++K)
			{
				const FVector2d Mid = At(K, -Half);
				if (FMath::Min(Mid.X, Mid.Y) < 40.0 || FMath::Max(Mid.X, Mid.Y) > SideM - 40.0) continue;
				for (double In = 3.5; In <= 4.5; In += 0.25) // past the lap's own 2.7 m of shoulder, short of the 6 m apron's end
				{
					double Z = 0.0, W = 0.0;
					const FVector2d P = At(K, In);
					if (!OsdsTracks::SurfaceAt(Frame, *Surface, P, Z, W) || W < 0.999) continue;
					++Samples;
					Road.At(P * 100.0, Hs);
					Ground.At(P * 100.0, Gs);
					if (Hs.IsEmpty()) continue;
					++Paved;
					OffCm = FMath::Max(OffCm, FMath::Abs(FMath::Max(Hs) - Z * 100.0));
					for (double H : Gs) Buried += H > FMath::Max(Hs) + 0.5 ? 1 : 0;
				}
			}
			const FString What = FString::Printf(TEXT("%s, apron %d: %d samples, %d paved, %.2f cm off the oval's surface, ground over it %d"), TrackId, On, Samples, Paved, OffCm, Buried);
			AddInfo(What);
			if (Samples == 0)
			{
				// Kansas (2026-12-22): no place beside the lap has the oval's full height, so nothing can be measured. The apron is off by default.
				AddInfo(FString::Printf(TEXT("%s, apron %d: NOT MEASURED"), TrackId, On));
				continue;
			}
			++Measured;
			TestTrue(What, Samples > 50 && (On ? Paved == Samples && OffCm <= 5.0 && Buried == 0 : Paved == 0));
		}
	}
	TestTrue(FString::Printf(TEXT("ovals measured with the apron off and on (%d)"), Measured), Measured >= 4);
	ApronVar->Set(ApronWas, ECVF_SetByCode);
	TracksVar->Set(TracksWas, ECVF_SetByCode);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebStreetCut, "OSDS.World.SeamWeb.StreetCut", OsdsWebJoinTest::Flags)
bool FOsdsWebStreetCut::RunTest(const FString& Parameters)
{
	using namespace OsdsWebJoinTest;
	// A street that the map runs right across a banked oval, square to it and 30 and 45 degrees off: where its two legs end.
	// osds.World.OvalRules alone: no corner within the gutter and venue_clear_m of the racing surface. With the Seam Web the
	// infield leg's last corner is 1.2 m under the lap (VenueUnderM), and the web cuts it at the edge (SeamWeb.Oval).
	IConsoleVariable* RulesVar = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.OvalRules"));
	IConsoleVariable* TracksVar = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.SeamWeb.Tracks"));
	if (!TestNotNull(TEXT("the oval rules' switch"), RulesVar) || !TestNotNull(TEXT("the tracks' switch"), TracksVar)) return false;
	const int32 RulesWas = RulesVar->GetInt(), TracksWas = TracksVar->GetInt();
	const double ClearM = OsdsRoadSection::GutterM + OsdsTransitions::PavedJoins().VenueClearM;
	for (const TCHAR* TrackId : { TEXT("bristol"), TEXT("daytona") })
	{
		const FOsdsTrack* Track = OsdsTracks::Find(TrackId);
		if (!TestNotNull(FString::Printf(TEXT("%s: curated"), TrackId), Track)) continue;
		const FVector2d TileF = OsdsGeo::LonLatToTile(Track->StartLon, Track->StartLat);
		FOsdsTileData Data;
		Data.Id = FIntPoint(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
		const double SideM = OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Data.Id.Y));
		Data.Grid = 32;
		Data.Heights.Init(100.f, (Data.Grid + 1) * (Data.Grid + 1));
		FOsdsTrackFrame Frame;
		if (!TestTrue(FString::Printf(TEXT("%s: a frame"), TrackId), OsdsTracks::MakeFrame(*Track, Data.Id, SideM, Frame))) continue;
		const double Half = 0.5 * FMath::Max(Track->WidthM, 1.0);
		const int32 N = Frame.Loop.Num() - 1;
		// The part of the lap farthest from the Tile's edges.
		int32 Mid = 0;
		double Best = TNumericLimits<double>::Lowest();
		for (int32 K = 0; K < N; ++K)
		{
			const FVector2d P = Frame.Loop[K];
			const double Room = FMath::Min(FMath::Min(P.X, P.Y), FMath::Min(SideM - P.X, SideM - P.Y));
			if (Room > Best) { Best = Room; Mid = K; }
		}
		if (!TestTrue(FString::Printf(TEXT("%s: room for a street (%.0f m)"), TrackId, Best), Best > 60.0)) continue;
		const FVector2d Outward = Frame.Out[Mid], Ahead(-Outward.Y, Outward.X);
		const FVector2d Centre = Frame.Loop[Mid] + Outward * Frame.MappedOut[Mid];
		for (const bool bWeb : { false, true })
		for (const double OffDeg : { 0.0, 30.0, 45.0 })
		{
			const double Turn = FMath::DegreesToRadians(OffDeg);
			const FVector2d Dir = Outward * FMath::Cos(Turn) + Ahead * FMath::Sin(Turn);
			FOsdsTileData Crossed = Data;
			FOsdsRoadRow& Row = Crossed.Roads.AddDefaulted_GetRef();
			Row.Class = TEXT("minor"); Row.Name = TEXT("Crossing Street"); Row.WidthM = 7.0;
			for (double Run = -50.0; Run <= 50.0; Run += 5.0) Row.Points.Add((Centre + Dir * Run) / SideM);
			FOsdsRoadNetwork Roads;
			{
				FSwitches S(bWeb ? 1 : 0);
				TracksVar->Set(1, ECVF_SetByCode);
				RulesVar->Set(bWeb ? 0 : 1, ECVF_SetByCode);
				Roads.Build(Crossed, SideM);
				TracksVar->Set(TracksWas, ECVF_SetByCode);
				RulesVar->Set(RulesWas, ECVF_SetByCode);
			}
			const FString What = FString::Printf(TEXT("%s, %.0f deg, %s"), TrackId, OffDeg, bWeb ? TEXT("web") : TEXT("oval rules"));
			// Per leg, over its stations: the nearest corner to the track and the last one to reach it.
			double InfieldFirst = TNumericLimits<double>::Max(), InfieldLast = TNumericLimits<double>::Max(), Outside = TNumericLimits<double>::Lowest();
			for (const FOsdsRibbon& R : Roads.Ribbons)
			{
				if (R.Name != TEXT("Crossing Street") || R.St.Num() < 2) continue;
				const bool bInfield = OsdsTracks::InFromBottomEdge(Frame, R.St[R.St.Num() / 2].C) > -Half;
				for (const FOsdsRibbonStation& St : R.St)
				{
					const double A = OsdsTracks::InFromBottomEdge(Frame, St.C + St.R * St.HalfW), B = OsdsTracks::InFromBottomEdge(Frame, St.C - St.R * St.HalfW);
					if (bInfield) { InfieldFirst = FMath::Min3(InfieldFirst, A, B); InfieldLast = FMath::Min(InfieldLast, FMath::Max(A, B)); }
					else Outside = FMath::Max3(Outside, A, B);
				}
			}
			AddInfo(FString::Printf(TEXT("%s: infield leg's corners end %.2f and %.2f m in from the bottom edge, the outside leg %.2f m past the top edge"), *What, InfieldFirst, InfieldLast, -2.0 * Half - Outside));
			// 10 cm: the cut is found to 1 cm, and the lap's edge curves between a street's middle and its corners (estimate).
			if (bWeb) TestTrue(FString::Printf(TEXT("%s: the last corner is 1.2 m under the lap, no more (%.2f m)"), *What, -InfieldLast), FMath::Abs(InfieldLast + 1.2) <= 0.1);
			else TestTrue(FString::Printf(TEXT("%s: the first corner stops %.2f m short of the lap (%.2f m)"), *What, ClearM, InfieldFirst), FMath::Abs(InfieldFirst - ClearM) <= 0.1);
			TestTrue(FString::Printf(TEXT("%s: outside, the first corner stops %.2f m short of the top edge (%.2f m)"), *What, ClearM, -2.0 * Half - Outside), FMath::Abs(-2.0 * Half - Outside - ClearM) <= 0.1);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebMedian, "OSDS.World.SeamWeb.Median", OsdsWebJoinTest::Flags)
bool FOsdsWebMedian::RunTest(const FString& Parameters)
{
	using namespace OsdsWebJoinTest;
	// Two carriageways of a divided road with a few metres of ground between them: the ground there runs from edge to
	// edge, not down into pits where the builder had held it under the paving. 9 m from carriageway to carriageway: their
	// graded shoulders take 2.7 m each. The source ground has a 3 m deep dip along the middle (SeamWeb.NarrowStrip: the rule alone).
	FOsdsTileData Data = Place({
		FWay{ TEXT("primary"), { FVector2d(0.05, 0.4575), FVector2d(0.95, 0.4575) }, 8.0, 1 },
		FWay{ TEXT("primary"), { FVector2d(0.95, 0.5425), FVector2d(0.05, 0.5425) }, 8.0, 1 } });
	for (int32 X = 0; X <= Data.Grid; ++X) Data.Heights[(Data.Grid / 2) * (Data.Grid + 1) + X] -= 3.f;
	FSwitches S(1);
	const TSharedRef<FOsdsTileBuild> B = OsdsTileBuilder::Build(Data, TileM);
	const FTop Road(B->Layer(ELayer::Asphalt)), Ground(B->Layer(ELayer::Terrain));
	TArray<double> Hs;
	int32 Strips = 0;
	double Pit = 0.0, PastRule = TNumericLimits<double>::Lowest();
	for (double X = 4000.0; X <= 16000.0; X += 50.0)
	{
		double Before = 0.0, BeforeY = 0.0, Lowest = TNumericLimits<double>::Max();
		bool bRoad = false, bGround = false;
		for (double Y = 9400.0; Y <= 10600.0; Y += 2.0) // fine: the shoulder slopes down to its edge
		{
			Road.At(FVector2d(X, Y), Hs);
			if (!Hs.IsEmpty())
			{
				const double Z = FMath::Max(Hs);
				if (bGround && bRoad)
				{
					++Strips;
					const double Deep = FMath::Min(Before, Z) - Lowest;
					Pit = FMath::Max(Pit, Deep);
					PastRule = FMath::Max(PastRule, Deep - 0.05 * 0.5 * (Y - BeforeY)); // the rule: 5 % of the way to the nearer edge
				}
				Before = Z; BeforeY = Y; bRoad = true; bGround = false; Lowest = TNumericLimits<double>::Max();
				continue;
			}
			Ground.At(FVector2d(X, Y), Hs);
			if (Hs.IsEmpty()) { AddError(FString::Printf(TEXT("a hole in the median at (%.1f, %.1f) m"), X / 100.0, Y / 100.0)); return false; }
			Lowest = FMath::Min(Lowest, FMath::Max(Hs));
			bGround = true;
		}
	}
	AddInfo(FString::Printf(TEXT("median: %d strips across, the deepest %.1f cm under its lower edge, %.1f cm past the 5 %% rule"), Strips, Pit, PastRule));
	TestTrue(TEXT("there is ground between the carriageways"), Strips > 100);
	TestTrue(FString::Printf(TEXT("no pit between them: 5 %% to the middle and 2 cm (%.1f cm past the 5 %%)"), PastRule), PastRule <= 2.0);
	return true;
}

#endif

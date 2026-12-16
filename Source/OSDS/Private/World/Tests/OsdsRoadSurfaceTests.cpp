// Copyright OSDS contributors. All Rights Reserved.
//
// The road surface holds together (ticket N6): steps over 2 cm on a wheel line where two tiles
// meet, where ribbons join or at junctions, and ground over a carriageway. Counted over the
// bundled Miami Beach tiles and every recorded place (Saved/StartPlaces), in two build orders.

#include "Algo/Reverse.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadCheck.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsWorldSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsRoadSurfaceTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	struct FCount
	{
		int32 Tiles = 0, Crossings = 0, SeamSteps = 0, SeamGaps = 0, Steps = 0, GroundOwn = 0, GroundNeighbour = 0;
		double WorstSeamCm = 0.0, WorstStepCm = 0.0, WorstGroundCm = 0.0, BuildMs = 0.0;
		void Add(const FCount& O)
		{
			Tiles += O.Tiles; Crossings += O.Crossings; SeamSteps += O.SeamSteps; SeamGaps += O.SeamGaps; Steps += O.Steps; GroundOwn += O.GroundOwn; GroundNeighbour += O.GroundNeighbour;
			WorstSeamCm = FMath::Max(WorstSeamCm, O.WorstSeamCm); WorstStepCm = FMath::Max(WorstStepCm, O.WorstStepCm); WorstGroundCm = FMath::Max(WorstGroundCm, O.WorstGroundCm); BuildMs += O.BuildMs;
		}
		FString Text() const
		{
			return FString::Printf(TEXT("%d tiles, %d seam crossings: %d seam steps (worst %.1f cm), %d seam gaps; %d steps inside tiles (worst %.1f cm); ground over the road at %d places (own ground) + %d (next tile's), worst %.1f cm; build %.1f ms a tile"),
				Tiles, Crossings, SeamSteps, WorstSeamCm, SeamGaps, Steps, WorstStepCm, GroundOwn, GroundNeighbour, WorstGroundCm, Tiles ? BuildMs / Tiles : 0.0);
		}
	};

	/** Both tiles' seam ends at a step, and each tile's surface along the road across it (cm from A's end), for the fault list. */
	FString SeamDetail(const FOsdsTileBuild& A, const FOsdsTileBuild& B, const FIntPoint& Step, const FOsdsSeamStep& S)
	{
		const FOsdsRibbon& R = A.Roads.Ribbons[S.Ribbon];
		const bool bStart = FVector2d::Distance(R.St[0].C, S.PositionM) < FVector2d::Distance(R.St.Last().C, S.PositionM);
		const FOsdsRibbonStation& E = bStart ? R.St[0] : R.St.Last();
		const FVector2d Shift(Step.X * A.TileSizeM, Step.Y * A.TileSizeM), Dir = bStart ? -E.T : E.T;
		const FOsdsSeamEnd* Near = nullptr;
		double Best = 1e9;
		for (const FOsdsSeamEnd& O : B.SeamEnds)
		{
			const double D = FVector2d::Distance(O.P + Shift, E.C);
			if (D < Best) { Best = D; Near = &O; }
		}
		FString Out = FString::Printf(TEXT("w%.1f z%.2f |"), 2.0 * E.HalfW, E.HC);
		if (Near) Out += FString::Printf(TEXT(" other end %.2f m dz %.1f cm w%.1f dot %.2f%s |"), Best, (Near->HC - E.HC) * 100.0, 2.0 * Near->HalfW,
			FMath::Abs(FVector2d::DotProduct(Near->T, E.T)), Near->bBridge ? TEXT(" deck") : TEXT(""));
		const FVector2d Q = E.C + E.R * (S.Lateral * E.HalfW);
		for (const double D : { -8.0, -4.0, -2.0, -1.0, -0.25, 0.25, 1.0, 2.0, 4.0, 8.0 })
		{
			const FVector2d P = Q + Dir * D;
			double Za = 0.0, Zb = 0.0;
			const bool bA = OsdsRoadCheck::TopSurface(A, P, Za), bB = OsdsRoadCheck::TopSurface(B, P - Shift, Zb);
			Out += FString::Printf(TEXT(" %g:%s/%s"), D, bA ? *FString::FromInt(FMath::RoundToInt((Za - E.HC) * 100.0)) : TEXT("-"),
				bB ? *FString::FromInt(FMath::RoundToInt((Zb - E.HC) * 100.0)) : TEXT("-"));
		}
		return Out;
	}

	/** Builds one place's tiles in Order, each with its built neighbours' contracts, and counts every fault; one CSV line each. */
	FCount Measure(const FString& Place, const TCHAR* OrderName, const TArray<FIntPoint>& Order, TFunctionRef<FString(const FIntPoint&)> PathOf, FString& Csv)
	{
		FCount N;
		double Side = 0.0;
		TMap<FIntPoint, TSharedRef<FOsdsTileBuild>> Built;
		for (const FIntPoint& Id : Order)
		{
			FOsdsTileData Data;
			FString Error;
			if (!OsdsTileData::LoadFile(PathOf(Id), Data, Error)) continue;
			if (Side <= 0.0)
			{
				double Lon = 0.0, Lat = 0.0;
				OsdsGeo::TileToLonLat(FVector2d(Order[0].X + 0.5, Order[0].Y + 0.5), Lon, Lat);
				Side = FOsdsWorldFrame::ForPlace(Lon, Lat).TileSizeM;
			}
			const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(Id, Side, [&Built](const FIntPoint& T) -> const FOsdsTileBuild* { const TSharedRef<FOsdsTileBuild>* F = Built.Find(T); return F ? &F->Get() : nullptr; });
			Built.Add(Id, OsdsTileBuilder::Build(Data, Side, Contracts));
			N.BuildMs += Built[Id]->BuildMs;
			++N.Tiles;
		}
		for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built)
		{
			const FOsdsTileBuild& B = *Pair.Value;
			auto Line = [&](const TCHAR* Kind, int32 Ribbon, double Cm, const FVector2d& P, const FString& Cause)
			{
				double Lon = 0.0, Lat = 0.0;
				OsdsGeo::TileToLonLat(FVector2d(Pair.Key.X, Pair.Key.Y) + P / Side, Lon, Lat);
				const FOsdsRibbon* R = B.Roads.Ribbons.IsValidIndex(Ribbon) ? &B.Roads.Ribbons[Ribbon] : nullptr;
				Csv += FString::Printf(TEXT("%s,%s,%s,%d_%d,%d,%s,%s,%.2f,%.2f,%.2f,%.6f,%.6f,%.1f,%s\n"), *Place, OrderName, Kind, Pair.Key.X, Pair.Key.Y, Ribbon,
					R ? *R->Class : TEXT("pad"), R ? *R->Name.Replace(TEXT(","), TEXT(" ")) : TEXT(""), Cm, P.X, P.Y, Lat, Lon,
					FMath::Min(FMath::Min(P.X, P.Y), FMath::Min(Side - P.X, Side - P.Y)), *Cause);
			};
			for (const FIntPoint Step : { FIntPoint(1, 0), FIntPoint(0, 1), FIntPoint(-1, 0), FIntPoint(0, -1) })
			{
				const TSharedRef<FOsdsTileBuild>* Other = Built.Find(Pair.Key + Step);
				if (!Other) continue;
				if (Step.X + Step.Y > 0)
				{
					for (const FOsdsSeamStep& S : OsdsRoadCheck::FindSeamSteps(B, **Other, Step, OsdsRoadCheck::DefaultThresholdCm, N.Crossings))
					{
						(S.bGap ? N.SeamGaps : N.SeamSteps)++;
						N.WorstSeamCm = FMath::Max(N.WorstSeamCm, S.JumpCm);
						Line(S.bGap ? TEXT("seamgap") : TEXT("seamstep"), S.Ribbon, S.JumpCm, S.PositionM, FString::Printf(TEXT("lane%+.1f %s"), S.Lateral, *SeamDetail(B, **Other, Step, S)));
					}
				}
				for (const FOsdsGroundOver& G : OsdsRoadCheck::FindGroundOverRoad(B, **Other, Step, 0.1))
				{
					++N.GroundNeighbour;
					N.WorstGroundCm = FMath::Max(N.WorstGroundCm, G.OverCm);
					Line(TEXT("groundnext"), G.Ribbon, G.OverCm, G.PositionM, G.bSeamCell ? TEXT("seamcell") : TEXT("inner"));
				}
			}
			for (const FOsdsGroundOver& G : OsdsRoadCheck::FindGroundOverRoad(B, B, FIntPoint::ZeroValue, 0.1))
			{
				++N.GroundOwn;
				N.WorstGroundCm = FMath::Max(N.WorstGroundCm, G.OverCm);
				const FOsdsRibbon* R = B.Roads.Ribbons.IsValidIndex(G.Ribbon) ? &B.Roads.Ribbons[G.Ribbon] : nullptr;
				Line(TEXT("ground"), G.Ribbon, G.OverCm, G.PositionM, FString::Printf(TEXT("%s%s%s"), G.bSeamCell ? TEXT("seamcell") : TEXT("inner"),
					R && R->St[G.Station].bBridge ? TEXT("+deck") : TEXT(""), R && (G.Station < 2 || G.Station + 3 > R->St.Num()) ? TEXT("+end") : TEXT("")));
			}
			const TArray<FOsdsRoadStep> Steps = OsdsRoadCheck::FindSteps(B);
			TArray<FVector> At;
			for (const FOsdsRoadStep& S : Steps)
			{
				const FOsdsRibbon& R = B.Roads.Ribbons[S.Ribbon];
				int32 I = 0;
				while (I + 2 < R.St.Num() && R.St[I + 1].S < S.S) ++I;
				const FVector2d Half = R.St[I].T * (0.5 * OsdsRoadCheck::SpacingM);
				At.Add(FVector(S.PositionM.X - Half.X, S.PositionM.Y - Half.Y, S.HeightBeforeM));
				At.Add(FVector(S.PositionM.X + Half.X, S.PositionM.Y + Half.Y, S.HeightAfterM));
			}
			TArray<int32> Owners;
			OsdsRoadCheck::FaceOwners(B, At, Owners);
			for (int32 k = 0; k < Steps.Num(); ++k)
			{
				++N.Steps;
				N.WorstStepCm = FMath::Max(N.WorstStepCm, Steps[k].JumpCm);
				auto Who = [&](int32 O) { return O == Steps[k].Ribbon ? FString(TEXT("own")) : O == -1 ? FString(TEXT("side")) : O <= -2 ? FString(TEXT("pad"))
					: FString::Printf(TEXT("r%d/%s%s"), O, *B.Roads.Ribbons[O].Class, B.Roads.Ribbons[O].St[0].bBridge ? TEXT("/deck") : TEXT("")); };
				Line(TEXT("step"), Steps[k].Ribbon, Steps[k].JumpCm, Steps[k].PositionM, FString::Printf(TEXT("%s>%s"), *Who(Owners[2 * k]), *Who(Owners[2 * k + 1])));
			}
		}
		return N;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadSurfaceTest, "OSDS.World.RoadSteps.AcrossSeams", OsdsRoadSurfaceTest::Flags)
bool FOsdsRoadSurfaceTest::RunTest(const FString& Parameters)
{
	using namespace OsdsRoadSurfaceTest;
	struct FPlace { FString Name; TArray<FIntPoint> Order; FString Dir; };
	TArray<FPlace> Places;
	auto IdOf = [](const FString& Text) { FString X, Y; Text.Split(TEXT("_"), &X, &Y); return FIntPoint(FCString::Atoi(*X), FCString::Atoi(*Y)); };
	{
		FPlace P{ TEXT("bundled") };
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data"), TEXT("tiles"), TEXT("*_*.json")), true, false);
		for (const FString& F : Files) if (FPaths::GetBaseFilename(F)[0] >= '0' && FPaths::GetBaseFilename(F)[0] <= '9') P.Order.Add(IdOf(FPaths::GetBaseFilename(F)));
		P.Order.Sort([](const FIntPoint& A, const FIntPoint& B) { return A.X != B.X ? A.X < B.X : A.Y < B.Y; });
		Places.Add(MoveTemp(P));
	}
	TArray<FString> Roots = { FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("StartPlaces")) };
	const FString Probe = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_PROBE_DIR"));
	if (!Probe.IsEmpty()) Roots.Add(Probe);
	for (const FString& Root : Roots)
	{
		TArray<FString> Dirs;
		IFileManager::Get().FindFiles(Dirs, *FPaths::Combine(Root, TEXT("*")), false, true);
		Dirs.Sort();
		for (const FString& D : Dirs)
		{
			TArray<FString> Lines;
			if (!FFileHelper::LoadFileToStringArray(Lines, *FPaths::Combine(Root, D, TEXT("place.txt")))) continue;
			FPlace P{ D };
			P.Dir = FPaths::Combine(Root, D);
			for (const FString& L : Lines)
			{
				TArray<FString> W;
				L.ParseIntoArrayWS(W);
				if (W.Num() >= 2 && W[0] == TEXT("order")) for (int32 k = 1; k < W.Num(); ++k) P.Order.Add(IdOf(W[k]));
			}
			if (P.Order.Num() > 0) Places.Add(MoveTemp(P));
		}
	}
	// OSDS_PLACES=us-detroit-mi,bundled: only those places, in the game's order (a quick look; the counts below then fail the check of 48 tiles).
	TArray<FString> Only;
	FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_PLACES")).ParseIntoArray(Only, TEXT(","), true);
	FString Csv = TEXT("place,order,kind,tile,ribbon,class,name,cm,x,y,lat,lon,edge_m,cause\n");
	FCount All, Bundled;
	for (const FPlace& P : Places)
	{
		if (Only.Num() > 0 && !Only.Contains(P.Name)) continue;
		for (const bool bReverse : { false, true })
		{
			if (bReverse && Only.Num() > 0) continue;
			TArray<FIntPoint> Order = P.Order;
			if (bReverse) Algo::Reverse(Order);
			const FCount N = Measure(P.Name, bReverse ? TEXT("reverse") : TEXT("game"), Order,
				[&P](const FIntPoint& Id) { return P.Dir.IsEmpty() ? OsdsTileData::BundledTilePath(Id) : FPaths::Combine(P.Dir, FString::Printf(TEXT("%d_%d.json"), Id.X, Id.Y)); }, Csv);
			AddInfo(FString::Printf(TEXT("ROADSURFACE %s %s: %s"), *P.Name, bReverse ? TEXT("reverse") : TEXT("game"), *N.Text()));
			All.Add(N);
			if (P.Dir.IsEmpty()) Bundled.Add(N);
		}
	}
	FFileHelper::SaveStringToFile(Csv, *FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("RoadSteps"), TEXT("faults.csv")));
	AddInfo(FString::Printf(TEXT("ROADSURFACE all: %s"), *All.Text()));
	TestEqual(TEXT("bundled tiles checked, both orders"), Bundled.Tiles, 48);
	// Ratchets on the bundled tiles (the same on every PC): they may only go down. 4.0.0 had 25 seam
	// steps, 313 steps inside tiles and 196 places with ground over the road.
	auto AtMost = [&](const TCHAR* What, int32 Count, int32 Max)
	{
		TestTrue(FString::Printf(TEXT("%s: %d, at most %d"), What, Count, Max), Count <= Max);
	};
	AtMost(TEXT("road steps over 2 cm across a seam"), Bundled.SeamSteps, 25);
	AtMost(TEXT("seam gaps"), Bundled.SeamGaps, 0);
	AtMost(TEXT("road steps over 2 cm inside tiles"), Bundled.Steps, 194);
	AtMost(TEXT("ground over a carriageway"), Bundled.GroundOwn + Bundled.GroundNeighbour, 196);
	return true;
}

#endif

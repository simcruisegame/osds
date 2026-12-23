// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsSeamWeb.h"
#include "Vehicle/OsdsSurfaces.h"
#include "World/OsdsPaveRegion.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "StaticMeshResources.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadCheck.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTracks.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsWebTest
{
	using namespace OsdsSeamWeb;
	using ELayer = EOsdsTileLayer;
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	// Every part of the pass on for the test, whatever the defaults; restored after.
	struct FAllParts
	{
		TArray<TPair<IConsoleVariable*, int32>> Saved;
		FAllParts()
		{
			for (const TCHAR* Name : { TEXT("osds.World.SeamWeb"), TEXT("osds.World.SeamWeb.Pave"), TEXT("osds.World.SeamWeb.Ground"), TEXT("osds.World.SeamWeb.EdgeBlend"),
				TEXT("osds.World.SeamWeb.Paint"), TEXT("osds.World.SeamWeb.Fair"), TEXT("osds.World.SeamWeb.Mask") })
			{
				if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(Name))
				{
					Saved.Emplace(V, V->GetInt());
					V->Set(1, ECVF_SetByCode);
				}
			}
		}
		~FAllParts() { for (const auto& P : Saved) P.Key->Set(P.Value, ECVF_SetByCode); }
	};

	// Synthetic dimensions in cm. A channel identifies the original surface, including at cuts.
	struct FWebFixture
	{
		FAllParts Parts;
		FOsdsTileBuild B;
		FInputs Web;

		FWebFixture()
		{
			B.Tile = FIntPoint(100, 100);
			B.TileSizeM = 100.0;
		}

		int32 Road(int32 Rank, bool bTrack = false, bool bPit = false)
		{
			const int32 Id = B.Roads.Ribbons.AddDefaulted();
			FOsdsRibbon& R = B.Roads.Ribbons[Id];
			R.Rank = Rank;
			R.bTrack = bTrack;
			R.bPit = bPit;
			return Id;
		}

		void Rect(int32 Id, double X0, double Y0, double X1, double Y1, double Z, float Tag,
			ELayer Layer = ELayer::Asphalt, double Bank = 0.0, double Grade = 0.0)
		{
			FOsdsMeshData& M = B.Layer(Layer);
			const int32 First = M.Indices.Num();
			const int32 V = M.Positions.Num();
			for (double X : { X0, X1 })
			for (double Y : { Y0, Y1 })
			{
				M.Add(FVector(X, Y, Z + Bank * (X - X0) + Grade * (Y - Y0)), FVector::UpVector,
					FLinearColor(Tag, 0.f, 0.f), FVector2D(X, -Y), FVector2D::ZeroVector);
				M.UV2.Add(FVector2D(X / 10000.0, 1.0));
			}
			M.Quad(V, V+1, V+3, V+2, FVector::UpVector);
			Web.Add({ Layer, First, M.Indices.Num(), Layer == ELayer::Paint ? EKind::Paint : EKind::Ribbon, Id });
		}

		/** The Tile's ground: N x N cells, Z (cm) at each vertex (cm). */
		void Terrain(int32 N, TFunctionRef<double(const FVector2d&)> Z)
		{
			FOsdsMeshData& M = B.Layer(ELayer::Terrain);
			const double Cell = B.TileSizeM * 100.0 / N;
			B.TerrainN = N;
			B.TerrainHeights.Reset();
			for (int32 Y = 0; Y <= N; ++Y)
			for (int32 X = 0; X <= N; ++X)
			{
				const FVector2d P(X * Cell, Y * Cell);
				const double H = Z(P);
				B.TerrainHeights.Add(static_cast<float>(H / 100.0));
				const int32 V = M.Add(FVector(P, H), FVector::UpVector);
				if (X && Y) M.Quad(V - N - 2, V - N - 1, V, V - 1, FVector::UpVector);
			}
		}

		void Run() { Apply(B, Web); }
		const FOsdsMeshData& RoadMesh() const { return B.Layer(ELayer::Asphalt); }
	};

	double Cross(FVector2d A, FVector2d B) { return A.X * B.Y - A.Y * B.X; }

	// Sum, not union, so a hidden slab fails even if a ray would always hit the owner first.
	double Area(const FOsdsMeshData& M, float Tag)
	{
		double Total = 0.0;
		for (int32 I = 0; I < M.Indices.Num(); I += 3)
		{
			if (!FMath::IsNearlyEqual(M.Colors[M.Indices[I]].R, Tag, 1.e-5f)) continue;
			const FVector A = M.Positions[M.Indices[I]];
			Total += 0.5 * FMath::Abs(Cross(FVector2d(M.Positions[M.Indices[I+1]] - A), FVector2d(M.Positions[M.Indices[I+2]] - A)));
		}
		return Total;
	}

	// Read every incident collision face, including both sides of a shared edge.
	bool Sample(const FOsdsMeshData& M, double X, double Y, double& Low, double& High, float Tag = -1.f)
	{
		Low = 1.e20;
		High = -1.e20;
		for (int32 I = 0; I < M.Indices.Num(); I += 3)
		{
			if (Tag >= 0.f && !FMath::IsNearlyEqual(M.Colors[M.Indices[I]].R, Tag, 1.e-5f)) continue;
			const FVector A = M.Positions[M.Indices[I]], AB = M.Positions[M.Indices[I+1]] - A, AC = M.Positions[M.Indices[I+2]] - A;
			const FVector2d AP(X - A.X, Y - A.Y);
			const double Det = Cross(FVector2d(AB), FVector2d(AC));
			if (FMath::Abs(Det) < 1.e-8) continue;
			const double U = Cross(AP, FVector2d(AC)) / Det, V = Cross(FVector2d(AB), AP) / Det;
			if (U < -1.e-7 || V < -1.e-7 || U+V > 1.0 + 1.e-7) continue;
			const double Z = A.Z + U * AB.Z + V * AC.Z;
			Low = FMath::Min(Low, Z);
			High = FMath::Max(High, Z);
		}
		return Low <= High;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebTrack, "OSDS.World.SeamWeb.TrackStreet", OsdsWebTest::Flags)
bool FOsdsWebTrack::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	FWebFixture T;
	const int32 Street = T.Road(7), Track = T.Road(1, true);
	for (double Y : { 10.0, 85.0 })
	{
		FOsdsRibbonStation& St = T.B.Roads.Ribbons[Track].St.AddDefaulted_GetRef();
		St.C = FVector2d(40.0, Y);
		St.HalfW = 10.0;
	}
	T.Rect(Street, 1000, 3000, 7000, 4000, 150, 1);
	T.Rect(Track, 3000, 1000, 5000, 8500, 100, 0);
	T.Rect(Street, 1200, 3490, 6900, 3510, 151, 1, ELayer::Paint);
	T.Rect(Track, 3100, 1200, 3110, 8000, 101, 0, ELayer::Paint);
	T.Run();
	const FOsdsMeshData& M = T.RoadMesh();
	TestEqual(TEXT("only the two outside approaches survive"), Area(M, 1), 4000000.0, 0.01);
	TestEqual(TEXT("the track keeps its full footprint"), Area(M, 0), 15000000.0, 0.01);
	const FOsdsMeshData& Paint = T.B.Layer(ELayer::Paint);
	TestEqual(TEXT("no street stripe anywhere in the venue"), Area(Paint, 1), 0.0, 0.01);
	TestEqual(TEXT("track paint survives"), Area(Paint, 0), 68000.0, 0.01);
	bool bChannels = M.UV2.Num() == M.Positions.Num() && M.UV0.Num() == M.Positions.Num() && M.UV1.Num() == M.Positions.Num();
	for (int32 I = 0; bChannels && I < M.Positions.Num(); ++I) bChannels &= M.UV0[I].Equals(FVector2d(M.Positions[I].X, -M.Positions[I].Y), 0.001);
	TestTrue(TEXT("cuts interpolate all mesh channels"), bChannels);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebPit, "OSDS.World.SeamWeb.BankedPit", OsdsWebTest::Flags)
bool FOsdsWebPit::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	FWebFixture T;
	const int32 Pit = T.Road(1, true, true), Track = T.Road(1, true);
	T.Rect(Pit, 1000, 2200, 4800, 4100, 107.5, 1);
	// Two banked sections with a grade break in the middle of the pit's long edge.
	T.Rect(Track, 4000, 1500, 6400, 3000, 100, 0, ELayer::Asphalt, 0.35, 0.01);
	T.Rect(Track, 4000, 3000, 6400, 5500, 115, 0, ELayer::Asphalt, 0.35, -0.01);
	T.Run();
	const FOsdsMeshData& M = T.RoadMesh();
	TestEqual(TEXT("no pit slab under or above the banking"), Area(M, 1), 5700000.0, 0.01);
	double Worst = 0.0;
	for (int32 Y = 2200; Y <= 4100; Y += 10)
	{
		double A, C, D, E;
		if (!Sample(M, 4000, Y, A, C, 0) || !Sample(M, 4000, Y, D, E, 1)) { AddError(TEXT("missing half of pit join")); return false; }
		Worst = FMath::Max(Worst, FMath::Max(C, E) - FMath::Min(A, D));
	}
	TestTrue(TEXT("every pit join sample within 2 cm"), Worst <= 2.0);
	double Low, High;
	TestTrue(TEXT("bank itself unchanged"), Sample(M, 4500, 3000, Low, High) && FMath::IsNearlyEqual(High, 290.0, 0.01));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebYield, "OSDS.World.SeamWeb.YieldsToLap", OsdsWebTest::Flags)
bool FOsdsWebYield::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	// An unnamed link on an oval (a raceway, but not the lap and not tagged a pit lane), built before the lap: it still
	// yields, whatever the order, and so do two streets that run onto it. (Streets made one mesh there: SeamWeb.Oval.)
	FWebFixture T;
	const int32 Link = T.Road(7, true), Track = T.Road(1, true), Street = T.Road(7), Other = T.Road(6);
	T.B.Roads.bOneGround = true;
	T.B.Roads.Ribbons[Link].bYieldsToOval = true;
	T.Rect(Link, 1000, 6000, 5000, 7000, 101, 1);
	T.Rect(Street, 1000, 2000, 4500, 3000, 103, 2);
	T.Rect(Other, 1000, 2950, 4500, 4000, 104, 3);
	T.Rect(Track, 4000, 1000, 6000, 8000, 100, 0);
	T.Run();
	const FOsdsMeshData& M = T.RoadMesh();
	TestEqual(TEXT("the lap keeps its full footprint"), Area(M, 0), 14000000.0, 1.0);
	TestEqual(TEXT("the link ends at the lap's edge"), Area(M, 1), 3000000.0, 1.0);
	double Low = 0.0, High = 0.0;
	double Worst = 0.0;
	for (int32 Y = 1100; Y < 8000; Y += 50)
	for (int32 X = 4050; X < 6000; X += 150)
	{
		if (!Sample(M, X, Y, Low, High)) { AddError(TEXT("a hole in the lap")); return false; }
		Worst = FMath::Max(Worst, FMath::Max(FMath::Abs(High - 100.0), FMath::Abs(Low - 100.0)));
	}
	TestTrue(TEXT("nothing over or under the lap"), Worst <= 0.01);
	TestTrue(TEXT("the streets reach the lap's edge level"), Sample(M, 3999, 2500, Low, High) && FMath::Abs(High - 100.0) <= 2.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebJunction, "OSDS.World.SeamWeb.StreetJunction", OsdsWebTest::Flags)
bool FOsdsWebJunction::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	FWebFixture T;
	const int32 Minor = T.Road(2), Primary = T.Road(5);
	T.Rect(Minor, 1000, 3300, 7500, 3900, 92.5, 1);
	T.Rect(Primary, 3100, 1500, 4200, 6000, 100, 0);
	T.Rect(Minor, 1100, 3590, 7400, 3610, 93.1, 1, ELayer::Paint);
	T.Run();
	const FOsdsMeshData& M = T.RoadMesh();
	TestEqual(TEXT("higher class owns the crossing"), Area(M, 1), 3240000.0, 0.01);
	TestEqual(TEXT("stripe clipped at both edges"), Area(T.B.Layer(ELayer::Paint), 1), 104000.0, 0.01);
	for (int32 X : { 3100, 4200 })
	for (int32 Y = 3300; Y <= 3900; Y += 10)
	{
		double Low, High;
		if (!Sample(M, X, Y, Low, High, 1) || FMath::Abs(Low - 100.0) > 2.0 || FMath::Abs(High - 100.0) > 2.0)
		{
			AddError(TEXT("the 7.5 cm step was not stitched across the junction"));
			return false;
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebGround, "OSDS.World.SeamWeb.TrackTerrain", OsdsWebTest::Flags)
bool FOsdsWebGround::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	FWebFixture T;
	T.Rect(T.Road(1, true), 4050, 1200, 6000, 8100, 30, 0);
	FOsdsMeshData& Ground = T.B.Layer(ELayer::Terrain);
	T.B.TerrainN = 50;
	T.B.TerrainHeights.Init(0.f, 51 * 51);
	for (int32 Y = 0; Y <= 50; ++Y)
	for (int32 X = 0; X <= 50; ++X)
	{
		const int32 V = Ground.Add(FVector(X * 200, Y * 200, 0), FVector::UpVector);
		if (X && Y) Ground.Quad(V-52, V-51, V, V-1, FVector::UpVector);
	}
	T.Run();
	double MaxGap = 0.0, MaxSlope = 0.0;
	for (int32 Y = 2250; Y < 7000; Y += 83)
	{
		double Prev = 30.0;
		for (int32 X = 4050; X >= 3450; X -= 10)
		{
			double Low, High;
			if (!Sample(Ground, X, Y, Low, High)) { AddError(TEXT("open ground along the run-off")); return false; }
			MaxGap = FMath::Max(MaxGap, High - Low);
			if (X == 4050) MaxGap = FMath::Max(MaxGap, FMath::Abs(Low - 30.0));
			else MaxSlope = FMath::Max(MaxSlope, FMath::Abs(High - Prev) / 10.0);
			Prev = High;
		}
	}
	TestTrue(TEXT("no gap over 5 cm"), MaxGap <= 5.0);
	TestTrue(TEXT("no cliff in the shoulder (1:3 limit, estimate)"), MaxSlope <= 1.0 / 3.0);
	double Low, High;
	TestFalse(TEXT("no terrain face left inside the bank"), Sample(Ground, 4200, 4000, Low, High));
	TestTrue(TEXT("installed height lookup retains the graded triangle"), Sample(Ground, 4030, 3320, Low, High)
		&& FMath::IsNearlyEqual(T.B.TerrainHeightAt(FVector2d(40.3, 33.2)) * 100.0, High, 0.01));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebStrip, "OSDS.World.SeamWeb.NarrowStrip", OsdsWebTest::Flags)
bool FOsdsWebStrip::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	// 4 m of ground between two carriageways, 80 cm under them, with a line of ground vertices along the middle. The rule
	// brings it to at most 5 % under the line from edge to edge: 10 cm in the middle. The 1:4 fill alone leaves over 30 cm.
	FWebFixture T;
	constexpr int32 N = 45;
	const double Cell = T.B.TileSizeM * 100.0 / N, Middle = 20.0 * Cell, Left = Middle - 200.0, Right = Middle + 200.0;
	T.Rect(T.Road(5), Left - 800.0, 1000, Left, 9000, 100, 0);
	T.Rect(T.Road(5), Right, 1000, Right + 800.0, 9000, 120, 1);
	T.Terrain(N, [](const FVector2d&) { return 20.0; });
	T.Run();
	const FOsdsMeshData& Ground = T.B.Layer(ELayer::Terrain);
	double Deepest = 0.0, Proud = 0.0;
	for (double Y = 2030.0; Y < 8000.0; Y += 97.0)
	for (double X = Left + 5.0; X < Right; X += 10.0)
	{
		double Low, High;
		if (!Sample(Ground, X, Y, Low, High)) { AddError(TEXT("a hole between the carriageways")); return false; }
		const double Line = FMath::Lerp(100.0, 120.0, (X - Left) / (Right - Left));
		Deepest = FMath::Max(Deepest, Line - Low);
		Proud = FMath::Max(Proud, High - Line);
	}
	TestTrue(FString::Printf(TEXT("5 %% to the middle and 2 cm (%.1f cm)"), Deepest), Deepest <= 12.0);
	TestTrue(FString::Printf(TEXT("never over the line between the edges (%.1f cm)"), Proud), Proud <= 0.5);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebVerge, "OSDS.World.SeamWeb.VergeToWalk", OsdsWebTest::Flags)
bool FOsdsWebVerge::RunTest(const FString&)
{
	// A road with a flush edge and its 1.5 m verge; 8 cm past the verge the back of another street's sidewalk, 21 cm over the
	// road's edge. The ground between them was a wall. Now the verge itself rises to the walk (OSDS.World.EdgeSteps.BundledTiles).
	using namespace OsdsWebTest;
	IConsoleVariable* Join = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.SeamWeb.VergeJoin"));
	if (!TestNotNull(TEXT("the switch"), Join)) return false;
	const int32 Was = Join->GetInt();
	// bOneGround is true on every real Tile, oval or not (it was not here, and the join was off in the game). The second paving is
	// a side road's flush edge, 3 cm past the verge.
	struct FScene { const TCHAR* Name; bool bOneGround; bool bWalk; };
	for (const FScene& Scene : { FScene{ TEXT("walk"), false, true }, FScene{ TEXT("walk, as in the game"), true, true }, FScene{ TEXT("side road, as in the game"), true, false } })
	{
		double Worst[2] = { 0.0, 0.0 }, Inner[2] = { 0.0, 0.0 };
		for (int32 On = 0; On < 2; ++On)
		{
			Join->Set(On, ECVF_SetByCode);
			FWebFixture F;
			F.B.Roads.bOneGround = Scene.bOneGround;
			const int32 Id = F.Road(30), Other = F.Road(30);
			F.Rect(Id, 1000, 4000, 9000, 4600, 100, 0.1f);
			F.Rect(Id, 1000, 4600, 9000, 4650, 100, 0.2f, ELayer::Asphalt, 0.0, -0.06);
			F.Web.Spans.Last().Kind = EKind::Side;
			const int32 First = F.B.Layer(ELayer::Asphalt).Positions.Num();
			F.Rect(Id, 1000, 4650, 9000, 4800, 97, 0.3f, ELayer::Asphalt, 0.0, -7.0 / 150.0);
			FSpan& Verge = F.Web.Spans.Last();
			Verge.Kind = EKind::Grade;
			Verge.FirstVertex = First;
			Verge.Columns = Verge.Rows = 2;
			Verge.GradedRows.Init(true, 2);
			if (Scene.bWalk) F.Rect(Id, 1000, 4808, 9000, 5000, 118, 0.4f, ELayer::Concrete);
			else F.Rect(Other, 1000, 4803, 9000, 5000, 107, 0.4f);
			F.Web.Spans.Last().Kind = EKind::Side;
			F.Terrain(50, [](const FVector2d&) { return 90.5; });
			F.Run();
			// The top of all that is there, across the verge and onto the walk.
			double Prev = 0.0;
			for (int32 K = 0; K <= 40; ++K)
			{
				const double Y = 4631.0 + 5.0 * K;
				double Top = -1.e20, Low = 0.0, High = 0.0;
				for (const ELayer L : { ELayer::Asphalt, ELayer::Concrete, ELayer::Terrain }) if (Sample(F.B.Layer(L), 5031.0, Y, Low, High)) Top = FMath::Max(Top, High);
				TestTrue(TEXT("no hole beside the verge"), Top > 0.0);
				if (K > 0) Worst[On] = FMath::Max(Worst[On], FMath::Abs(Top - Prev));
				Prev = Top;
			}
			double Low = 0.0;
			Sample(F.B.Layer(ELayer::Asphalt), 5031.0, 4650.0, Low, Inner[On]);
			if (On)
			{
				// Grass is planted at TerrainHeightAt: on the verge as it lies now, not on the ground from before the cut.
				double High = 0.0;
				Sample(F.B.Layer(ELayer::Asphalt), 5031.0, 4790.0, Low, High);
				const double Planted = 100.0 * F.B.TerrainHeightAt(FVector2d(50.31, 47.9));
				TestTrue(FString::Printf(TEXT("grass stands on the raised verge (%.1f, verge %.1f cm)"), Planted, High), High > 100.0 && FMath::Abs(Planted - High) < 0.5);
			}
		}
		TestTrue(FString::Printf(TEXT("%s, before: a wall beside the verge (%.1f cm in 5 cm)"), Scene.Name, Worst[0]), Worst[0] > 10.0);
		TestTrue(FString::Printf(TEXT("%s, now: no step over 2 cm (%.1f cm)"), Scene.Name, Worst[1]), Worst[1] < 2.0);
		TestTrue(FString::Printf(TEXT("%s: the road's own edge has not moved"), Scene.Name), FMath::IsNearlyEqual(Inner[0], 97.0, 0.01) && FMath::IsNearlyEqual(Inner[1], 97.0, 0.01));
	}
	Join->Set(Was, ECVF_SetByCode);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebWalkEnd, "OSDS.World.SeamWeb.WalkEndsAtAlley", OsdsWebTest::Flags)
bool FOsdsWebWalkEnd::RunTest(const FString&)
{
	// A sidewalk ends 5 cm inside an alley's flush edge, 19 cm over it. The edge climbed to the walk there: a ramp the car hits.
	using namespace OsdsWebTest;
	double Moved[2] = { 0.0, 0.0 }, Worst = 0.0;
	for (int32 On = 0; On < 2; ++On)
	{
		FWebFixture F;
		IConsoleVariable* Blend = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.SeamWeb.EdgeBlend"));
		if (!TestNotNull(TEXT("the switch"), Blend)) return false;
		Blend->Set(On, ECVF_SetByCode); // the fixture puts it back
		const int32 Street = F.Road(30), Alley = F.Road(1);
		F.Rect(Alley, 1000, 4000, 9000, 4600, 100, 0.1f);
		FOsdsMeshData& Walk = F.B.Layer(ELayer::Concrete);
		const int32 First = Walk.Positions.Num(), Begin = Walk.Indices.Num();
		for (const double Y : { 4645.0, 8000.0 })
		for (const double X : { 5000.0, 5200.0 }) Walk.Add(FVector(X, Y, 116.0), FVector::UpVector, FLinearColor(0.4f, 0.f, 0.f));
		Walk.Quad(First, First + 1, First + 3, First + 2, FVector::UpVector);
		FSpan Span{ ELayer::Concrete, Begin, Walk.Indices.Num(), EKind::Side, Street };
		Span.FirstVertex = First;
		Span.Columns = Span.Rows = 2;
		F.Web.Add(Span);
		F.Rect(Alley, 1000, 4600, 9000, 4650, 100, 0.2f, ELayer::Asphalt, 0.0, -0.06);
		F.Web.Spans.Last().Kind = EKind::Side;
		const int32 VergeFirst = F.B.Layer(ELayer::Asphalt).Positions.Num();
		F.Rect(Alley, 1000, 4650, 9000, 4800, 97, 0.3f, ELayer::Asphalt, 0.0, -7.0 / 150.0);
		FSpan& Verge = F.Web.Spans.Last();
		Verge.Kind = EKind::Grade; // the web asks a verge for its rows
		Verge.FirstVertex = VergeFirst;
		Verge.Columns = Verge.Rows = 2;
		Verge.GradedRows.Init(true, 2);
		F.Terrain(50, [](const FVector2d&) { return 85.0; });
		F.Run();
		for (double X = 4803.3; X < 5400.0; X += 4.1)
		{
			double Prev = 0.0;
			bool bPrev = false;
			for (double Y = 4602.0; Y < 4955.0; Y += 5.0)
			{
				double Low = 0.0, High = 0.0, Top = -1.e20;
				if (Sample(F.B.Layer(ELayer::Asphalt), X, Y, Low, High, 0.2f)) Moved[On] = FMath::Max(Moved[On], FMath::Abs(High - (100.0 - 0.06 * (Y - 4600.0))));
				if (Sample(Walk, X, Y, Low, High)) { bPrev = false; continue; }
				for (const ELayer L : { ELayer::Asphalt, ELayer::Terrain }) if (Sample(F.B.Layer(L), X, Y, Low, High)) Top = FMath::Max(Top, High);
				if (Top < 0.0) { AddError(FString::Printf(TEXT("a hole at %.1f, %.1f"), X, Y)); return false; }
				if (On && bPrev) Worst = FMath::Max(Worst, FMath::Abs(Top - Prev));
				Prev = Top;
				bPrev = true;
			}
		}
	}
	TestTrue(FString::Printf(TEXT("before: the alley's edge climbed to the walk (%.1f cm)"), Moved[0]), Moved[0] > 10.0);
	TestTrue(FString::Printf(TEXT("now: it stays where it was built (%.2f cm)"), Moved[1]), Moved[1] < 0.5);
	TestTrue(FString::Printf(TEXT("no step over 5 cm beside the walk's end (%.1f cm)"), Worst), Worst < 5.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebOvalGround, "OSDS.World.SeamWeb.OvalGround", OsdsWebTest::Flags)
bool FOsdsWebOvalGround::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	// Beside a pit road on a banked oval's apron the ground is the oval's surface, however low the builder held it: here
	// 40 cm under it. Without that rule the ground eases down at 1:4 from the pit road's edge, a trench along it.
	FWebFixture T;
	IConsoleVariable* TracksVar = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.SeamWeb.Tracks"));
	if (!TestNotNull(TEXT("the tracks' switch"), TracksVar)) return false;
	T.Parts.Saved.Emplace(TracksVar, TracksVar->GetInt());
	TracksVar->Set(1, ECVF_SetByCode);
	const FOsdsTrack* Track = OsdsTracks::Find(TEXT("bristol"));
	if (!TestNotNull(TEXT("bristol: curated"), Track)) return false;
	const FVector2d TileF = OsdsGeo::LonLatToTile(Track->StartLon, Track->StartLat);
	FOsdsTileData Data;
	Data.Id = FIntPoint(FMath::FloorToInt(TileF.X), FMath::FloorToInt(TileF.Y));
	Data.Grid = 4;
	Data.Heights.Init(0.f, 25);
	const double SideM = OsdsGeo::TileSizeMetres(OsdsGeo::TileRowLatitudeDeg(Data.Id.Y));
	T.B.Tile = Data.Id;
	T.B.TileSizeM = SideM;
	// No road rows: the network still knows the oval's ground.
	T.B.Roads.Build(Data, SideM);
	FOsdsTrackFrame Frame;
	if (!TestTrue(TEXT("a frame"), OsdsTracks::MakeFrame(*Track, Data.Id, SideM, Frame))) return false;
	const TSharedPtr<const FOsdsTrackSurface> Surface = OsdsTracks::SurfaceFor(Frame);
	if (!TestTrue(TEXT("bundled heights"), Surface.IsValid()) || !TestTrue(TEXT("one ground"), T.B.Roads.bOneGround)) return false;
	auto Oval = [&](const FVector2d& P) { double Z = 0.0, W = 0.0; OsdsTracks::SurfaceAt(Frame, *Surface, P, Z, W); return Z * 100.0; };
	const int32 N = Frame.Loop.Num() - 1;
	const double Half = 0.5 * FMath::Max(Track->WidthM, 1.0);
	auto At = [&](int32 K, double In) { K = (K % N + N) % N; return Frame.Loop[K] + Frame.Out[K] * (Frame.MappedOut[K] - Half - In); };
	// The pit road: 2 to 6 m in from the bottom edge, along at most 16 steps of the longest run of the lap in this tile.
	auto Inside = [&](int32 K) { const FVector2d P = At(K, 10.0), Q = At(K, 0.0); return FMath::Min(P.GetMin(), Q.GetMin()) > 5.0 && FMath::Max(P.GetMax(), Q.GetMax()) < SideM - 5.0; };
	int32 First = 0, Last = 0;
	for (int32 K = 0; K < N; ++K)
	{
		int32 End = K;
		while (End - K < 16 && Inside(End) && Inside(End + 1)) ++End;
		if (End - K > Last - First) { First = K; Last = End; }
	}
	if (!TestTrue(TEXT("a stretch of pit road in the tile"), Last - First >= 6)) return false;
	const int32 Pit = T.Road(1, true, true);
	{
		FOsdsMeshData& M = T.B.Layer(ELayer::Asphalt);
		for (int32 K = First; K <= Last; ++K)
		for (const double In : { 2.0, 4.0, 6.0 })
		{
			const FVector2d P = At(K, In);
			M.Add(FVector(P * 100.0, Oval(P)), FVector::UpVector, FLinearColor::Black, FVector2D::ZeroVector, FVector2D::ZeroVector);
			M.UV2.Add(FVector2D(0.5, 0.0));
		}
		for (int32 R = 0; R < Last - First; ++R)
		for (int32 C = 0; C < 2; ++C) M.Quad(3 * R + C, 3 * R + C + 1, 3 * R + C + 4, 3 * R + C + 3, FVector::UpVector);
		T.Web.Add({ ELayer::Asphalt, 0, M.Indices.Num(), EKind::Ribbon, Pit });
	}
	T.Terrain(FMath::RoundToInt(SideM / 2.2), [&](const FVector2d& P) { return Oval(P / 100.0) - 40.0; });
	T.Run();
	const FOsdsMeshData& Ground = T.B.Layer(ELayer::Terrain);
	// 6 to 7 m in: level across there, and a cell's diagonal (3.1 m) short of where the oval's hold has faded much.
	double Worst = 0.0;
	int32 Samples = 0;
	for (int32 K = First + 1; K < Last; ++K)
	for (double In = 6.05; In <= 7.0; In += 0.05)
	{
		const FVector2d P = At(K, In);
		double Low, High;
		if (!Sample(Ground, P.X * 100.0, P.Y * 100.0, Low, High)) { AddError(TEXT("a hole beside the pit road")); return false; }
		++Samples;
		Worst = FMath::Max(Worst, FMath::Max(FMath::Abs(High - Oval(P)), FMath::Abs(Low - Oval(P))));
	}
	TestTrue(TEXT("samples"), Samples >= 90);
	TestTrue(FString::Printf(TEXT("the ground beside the pit road is the oval's surface (%.2f cm)"), Worst), Worst <= 3.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebBoundary, "OSDS.World.SeamWeb.MaterialBoundary", OsdsWebTest::Flags)
bool FOsdsWebBoundary::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	FWebFixture T;
	const int32 Road = T.Road(3);
	// Two copies of one noisy asphalt / concrete boundary, with independent vertex buffers.
	for (ELayer Layer : { ELayer::Asphalt, ELayer::Concrete })
	{
		FOsdsMeshData& M = T.B.Layer(Layer);
		const bool bRoad = Layer == ELayer::Asphalt;
		for (int32 I = 0; I <= 12; ++I)
		{
			const double Y = 2500 + (I % 2 ? 12 : -12);
			const int32 V = M.Add(FVector(1200 + I * 200, bRoad ? 2000 : Y, 100), FVector::UpVector);
			M.Add(FVector(1200 + I * 200, bRoad ? Y : 2700, 100), FVector::UpVector);
			if (I) M.Quad(V-2, V, V+1, V-1, FVector::UpVector);
		}
		T.Web.Add({ Layer, 0, M.Indices.Num(), bRoad ? EKind::Ribbon : EKind::Side, Road, 0, 0, 2, 13 });
	}
	auto Roughness = [](const FOsdsMeshData& M)
	{
		double Sum = 0.0;
		for (int32 I = 3; I < 25; I += 2)
			Sum += FMath::Abs(M.Positions[I-2].Y - 2.0 * M.Positions[I].Y + M.Positions[I+2].Y);
		return Sum / 11.0;
	};
	const double Before = Roughness(T.RoadMesh());
	T.Run();
	const FOsdsMeshData& A = T.RoadMesh();
	const FOsdsMeshData& C = T.B.Layer(ELayer::Concrete);
	if (!TestTrue(TEXT("both sides retained"), A.Positions.Num() >= 26 && C.Positions.Num() >= 26)) return false;
	TestTrue(TEXT("mean absolute second difference falls by at least 75%"), Roughness(A) < 0.25 * Before);
	for (int32 I = 0; I < 26; I += 2)
		TestTrue(TEXT("shared boundary stays closed"), A.Positions[I+1].Equals(C.Positions[I], 0.001));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebDeck, "OSDS.World.SeamWeb.GradeSeparation", OsdsWebTest::Flags)
bool FOsdsWebDeck::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	FWebFixture T;
	T.Rect(T.Road(7), 3000, 1000, 4000, 7000, 650, 1);
	FSpan& Deck = T.Web.Spans.Last();
	Deck.FirstVertex = 0;
	Deck.Columns = Deck.Rows = 2;
	Deck.DeckRows.Init(true, 2);
	T.Rect(T.Road(2), 2000, 3000, 6500, 4000, 100, 0);
	T.Run();
	double Low, High;
	TestTrue(TEXT("bridge and road below remain separate"),
		Sample(T.RoadMesh(), 3500, 3500, Low, High) && FMath::IsNearlyEqual(Low, 100.0) && FMath::IsNearlyEqual(High, 650.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebOverpass, "OSDS.World.SeamWeb.UntaggedOverpass", OsdsWebTest::Flags)
bool FOsdsWebOverpass::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	// The map does not say that the upper road is a bridge: the heights do (2 m is another level, 1 m is not).
	for (const double Above : { 550.0, 200.0, 100.0 })
	{
		FWebFixture T;
		const int32 Upper = T.Road(7), Lower = T.Road(2);
		T.Rect(Upper, 3000, 1000, 4000, 7000, 100 + Above, 1);
		T.Rect(Lower, 2000, 3000, 6500, 4000, 100, 0);
		T.Rect(Lower, 2100, 3490, 6400, 3510, 100.6, 0, ELayer::Paint);
		T.Run();
		const bool bTwoLevels = Above > 150.0;
		TestEqual(*FString::Printf(TEXT("%.0f cm above: the upper road is whole"), Above), Area(T.RoadMesh(), 1), 6000000.0, 0.01);
		TestEqual(*FString::Printf(TEXT("%.0f cm above: the lower road"), Above), Area(T.RoadMesh(), 0), bTwoLevels ? 4500000.0 : 3500000.0, 0.01);
		TestEqual(*FString::Printf(TEXT("%.0f cm above: its stripe"), Above), Area(T.B.Layer(ELayer::Paint), 0), bTwoLevels ? 86000.0 : 66000.0, 0.01);
		double Low, High;
		if (bTwoLevels) TestTrue(TEXT("both keep their height"), Sample(T.RoadMesh(), 3500, 3500, Low, High)
			&& FMath::IsNearlyEqual(Low, 100.0, 0.01) && FMath::IsNearlyEqual(High, 100.0 + Above, 0.01));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebSurface, "OSDS.World.SeamWeb.SurfaceTypes", OsdsWebTest::Flags)
bool FOsdsWebSurface::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	FWebFixture T;
	const uint8 Gravel = static_cast<uint8>(EOsdsSurfaceType::Gravel), Track = static_cast<uint8>(EOsdsSurfaceType::TrackConcrete);
	T.Rect(T.Road(2), 1000, 3300, 7500, 3900, 95, 1);
	T.Rect(T.Road(5), 3100, 1500, 4200, 6000, 100, 0);
	T.B.AsphaltSurface = { Gravel, Gravel, Track, Track };
	T.B.VergeFaces = { FIntPoint(0, 6) }; // the gravel, as if it were a road's graded verge
	T.Run();
	const FOsdsMeshData& M = T.RoadMesh();
	TestTrue(TEXT("the crossing was cut"), M.Indices.Num() / 3 > 4);
	if (!TestEqual(TEXT("one type for every finished face"), T.B.AsphaltSurface.Num(), M.Indices.Num() / 3)) return false;
	int32 Wrong = 0;
	for (int32 F = 0; F < T.B.AsphaltSurface.Num(); ++F)
	{
		if (T.B.AsphaltSurface[F] != (M.Colors[M.Indices[3 * F]].R > 0.5f ? Gravel : Track)) ++Wrong;
	}
	TestEqual(TEXT("faces with another road's type"), Wrong, 0);
	// The verge's ranges follow the finished faces: in order, all of the gravel and nothing else.
	TBitArray<> Verge(false, M.Indices.Num() / 3);
	int32 End = 0;
	bool bInOrder = !T.B.VergeFaces.IsEmpty();
	for (const FIntPoint& Range : T.B.VergeFaces)
	{
		bInOrder = bInOrder && Range.X >= End && Range.Y > Range.X && Range.Y <= M.Indices.Num();
		if (!bInOrder) break;
		for (int32 I = Range.X; I < Range.Y; I += 3) Verge[I / 3] = true;
		End = Range.Y;
	}
	TestTrue(TEXT("the verge's ranges are in order"), bInOrder);
	int32 WrongVerge = 0;
	for (int32 F = 0; F < Verge.Num(); ++F)
	{
		const bool bVerge = Verge[F], bGravel = M.Colors[M.Indices[3 * F]].R > 0.5f;
		if (bVerge != bGravel) ++WrongVerge;
	}
	TestEqual(TEXT("faces wrongly in or out of the verge"), WrongVerge, 0);
	return true;
}

namespace OsdsWebTest
{
	/** A 40 m strip in 2 m rows, three points across: height Z(x, y) must be flat along each half row. */
	template<class F> void Strip(OsdsPaveRegion::FIn& In, int32 Piece, bool bAlongX, double HalfCm, F Z, double ShiftCm = 0.0)
	{
		const int32 First = In.Points.Num();
		constexpr int32 Rows = 21;
		for (int32 R = 0; R < Rows; ++R)
		for (int32 C = -1; C <= 1; ++C)
		{
			const double Along = ShiftCm - 2000.0 + 200.0 * R, Across = HalfCm * C;
			const FVector2d P = bAlongX ? FVector2d(Along, Across) : FVector2d(Across, Along);
			In.Points.Add(FVector(P, Z(P)));
			In.Hard.Add(R == 0 || R == Rows - 1);
		}
		for (int32 R = 0; R + 1 < Rows; ++R)
		for (int32 C = 0; C < 2; ++C)
		{
			const int32 A = First + 3 * R + C, B = A + 1, D = A + 3, E = D + 1;
			for (const FIntVector& V : { FIntVector(A, B, E), FIntVector(A, E, D) })
			{
				OsdsPaveRegion::FTri& T = In.Tris.AddDefaulted_GetRef();
				for (int32 K = 0; K < 3; ++K) T.P[K] = In.Points[V[K]];
				T.Owner = T.Piece = Piece;
				T.Score = 33;
			}
		}
	}
	double MainZ(FVector2d P) { return 100.0 + 0.03 * P.X - 0.02 * FMath::Abs(P.Y); }
	double SideZ(FVector2d P) { return 120.0 + 0.02 * P.Y - 0.02 * FMath::Abs(P.X); }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebOneOwner, "OSDS.World.SeamWeb.OneOwner", OsdsWebTest::Flags)
bool FOsdsWebOneOwner::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	// Two streets of one class cross, one 20 cm higher. The wider one owns the crossing whichever comes first.
	for (const bool bMainFirst : { true, false })
	{
		OsdsPaveRegion::FIn In;
		const int32 Main = bMainFirst ? 0 : 1, SideStreet = 1 - Main;
		if (bMainFirst) Strip(In, Main, true, 400.0, MainZ);
		Strip(In, SideStreet, false, 300.0, SideZ);
		if (!bMainFirst) Strip(In, Main, true, 400.0, MainZ);
		In.BlendCm = 900.0; // up to 36 cm at the edges, at 4 %
		In.LimitWork = 0;
		OsdsPaveRegion::FOut Out;
		if (!TestTrue(TEXT("the crossing is meshed"), OsdsPaveRegion::Build(In, Out))) { if (Out.Fail) AddError(Out.Fail); return false; }
		double MainMove = 0.0, SideEnd = 0.0;
		for (const FVector& V : Out.Verts)
		{
			if (FMath::Abs(V.Y) <= 400.0) MainMove = FMath::Max(MainMove, FMath::Abs(V.Z - MainZ(FVector2d(V))));
			else if (FMath::Abs(V.Y) > 1999.0) SideEnd = FMath::Max(SideEnd, FMath::Abs(V.Z - SideZ(FVector2d(V))));
		}
		TestTrue(*FString::Printf(TEXT("the main street keeps its crown and grade exactly (%.3f cm)"), MainMove), MainMove < 0.01);
		TestTrue(*FString::Printf(TEXT("the side street's far ends stay (%.3f cm)"), SideEnd), SideEnd < 0.01);
		TestTrue(*FString::Printf(TEXT("the side street takes up the step gently (%.1f %% at the worst)"), Out.WorstBend * 100.0), Out.WorstBend > 0.005 && Out.WorstBend < 0.10);
		TestTrue(TEXT("a source face for every face"), Out.FaceFrom.Num() == Out.Faces.Num() && Out.FaceOwner.Num() == Out.Faces.Num());
		int32 Wrong = 0;
		for (int32 F = 0; F < Out.Faces.Num() && F < Out.FaceOwner.Num(); ++F)
		{
			const FVector Mid = (Out.Verts[Out.Faces[F].X] + Out.Verts[Out.Faces[F].Y] + Out.Verts[Out.Faces[F].Z]) / 3.0;
			if (FMath::Abs(Mid.X) < 299.0 && FMath::Abs(Mid.Y) < 399.0 && Out.FaceOwner[F] != Main) ++Wrong;
		}
		TestEqual(TEXT("faces in the crossing that are not the main street's"), Wrong, 0);

		In.MaxBend = 0.001;
		TestFalse(TEXT("a join over the slope limit is refused"), OsdsPaveRegion::Build(In, Out));
		TestTrue(TEXT("and says so"), Out.Fail && FString(Out.Fail).Contains(TEXT("too steep")));
		In.MaxBend = 0.12;
		// The limit counts work, not time: just enough makes it, half of it gives it up, on any PC.
		TestTrue(TEXT("without a limit it is made"), OsdsPaveRegion::Build(In, Out));
		const int64 Work = Out.Work;
		In.LimitWork = Work;
		TestTrue(TEXT("a limit of just its work is enough"), OsdsPaveRegion::Build(In, Out));
		TestTrue(TEXT("and the work is the same again"), Out.Work == Work && Work > 0);
		In.LimitWork = Work / 2;
		TestFalse(TEXT("a region over the work limit is given up"), OsdsPaveRegion::Build(In, Out));
		TestTrue(TEXT("and says so"), Out.Fail && FString(Out.Fail).Contains(TEXT("work limit")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebRowUnder, "OSDS.World.SeamWeb.RowUnderMain", OsdsWebTest::Flags)
bool FOsdsWebRowUnder::RunTest(const FString& Parameters)
{
	// A side street's fixed end row lies under the main street, 20 cm off it. The region was given up for that, and kept every step.
	using namespace OsdsWebTest;
	OsdsPaveRegion::FIn In;
	Strip(In, 0, true, 400.0, MainZ);
	Strip(In, 1, false, 300.0, SideZ, 2000.0); // from the main street's middle to 40 m
	In.BlendCm = 900.0;
	In.LimitWork = 0;
	OsdsPaveRegion::FOut Out;
	if (!TestTrue(TEXT("the joint is meshed"), OsdsPaveRegion::Build(In, Out))) { if (Out.Fail) AddError(Out.Fail); return false; }
	double MainMove = 0.0, SideEnd = 0.0;
	for (const FVector& V : Out.Verts)
	{
		if (FMath::Abs(V.Y) <= 400.0) MainMove = FMath::Max(MainMove, FMath::Abs(V.Z - MainZ(FVector2d(V))));
		else if (V.Y > 3999.0) SideEnd = FMath::Max(SideEnd, FMath::Abs(V.Z - SideZ(FVector2d(V))));
	}
	TestTrue(*FString::Printf(TEXT("no bump in the main street (%.3f cm)"), MainMove), MainMove < 0.01);
	TestTrue(*FString::Printf(TEXT("the side street's far end stays (%.3f cm)"), SideEnd), SideEnd < 0.01);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebLayers, "OSDS.World.SeamWeb.DrivewayParkingPath", OsdsWebTest::Flags)
bool FOsdsWebLayers::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	FWebFixture T;
	T.Rect(INDEX_NONE, 1000, 3000, 8000, 3500, 0, 1, ELayer::Concrete);
	T.Web.Spans.Last().Kind = EKind::Path;
	T.Rect(INDEX_NONE, 3000, 2500, 5500, 5500, 10, 0, ELayer::Concrete);
	T.Web.Spans.Last().Kind = EKind::Parking;
	T.Rect(INDEX_NONE, 5000, 2500, 5800, 4500, 15, 1, ELayer::Props);
	T.Web.Spans.Last().Kind = EKind::Driveway;
	T.Rect(T.Road(1), 5400, 1500, 6400, 6000, 20, 0);
	T.Run();
	TestEqual(TEXT("service street trims driveway"), Area(T.B.Layer(ELayer::Props), 1), 800000.0, 0.01);
	TestEqual(TEXT("parking loses both overlaps once"), Area(T.B.Layer(ELayer::Concrete), 0), 6400000.0, 0.01);
	TestEqual(TEXT("path keeps only its two tails"), Area(T.B.Layer(ELayer::Concrete), 1), 1800000.0, 0.01);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebCounters, "OSDS.World.SeamWeb.Counters", OsdsWebTest::Flags)
bool FOsdsWebCounters::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	FWebFixture T;
	const int32 Main = T.Road(5);
	T.B.Roads.Ribbons[Main].Name = TEXT("Test Street");
	// The carriageway is mapped from x 10 m to 60 m, 8 m wide, 1 m high; its mesh stops at 50 m.
	for (double X : { 10.0, 60.0 })
	{
		FOsdsRibbonStation& St = T.B.Roads.Ribbons[Main].St.AddDefaulted_GetRef();
		St.C = FVector2d(X, 20.0);
		St.S = X - 10.0;
		for (int32 C = 0; C < 5; ++C) St.Column(C) = 1.0;
	}
	T.Rect(Main, 1000, 1600, 5000, 2400, 100, 0);
	T.Rect(Main, 1100, 1990, 1900, 2010, 100.6, 0, ELayer::Paint);
	const FAudit Clean = Audit(T.B);
	TestEqual(TEXT("one mesh does not overlap itself"), Clean.OverlapM2, 0.0, 0.001);
	TestEqual(TEXT("no steps on it"), Clean.Steps, 0);
	TestEqual(TEXT("its paint is on it"), Clean.PaintOffM2, 0.0, 0.001);
	T.Rect(T.Road(2), 2000, 1600, 3000, 2400, 105, 1);                    // 80 m2 lying 5 cm on top
	T.Rect(T.Road(7), 3500, 1000, 4500, 3000, 700, 0);                    // an overpass: another level
	T.Rect(Main, 5200, 1990, 5400, 2010, 100.6, 0, ELayer::Paint);        // 0.4 m2 of paint over the hole
	const FAudit A = Audit(T.B);
	TestEqual(TEXT("overlap on one level, not under the overpass (m2)"), A.OverlapM2, 80.0, 0.01);
	TestEqual(TEXT("points looked at"), A.Samples, 250);
	TestEqual(TEXT("points with no road face"), A.Holes, 50);
	TestTrue(TEXT("the 5 cm lip is a step"), A.Steps >= 2 && FMath::IsNearlyEqual(A.WorstStepCm, 5.0, 0.1));
	TestEqual(TEXT("paint with no road under it (m2)"), A.PaintOffM2, 0.4, 0.001);
	TestTrue(TEXT("places carry the road's name"), A.OverlapAt.Contains(TEXT("Test Street")) && A.HoleAt.Contains(TEXT("Test Street"))
		&& A.StepAt.Contains(TEXT("Test Street")) && A.PaintAt.Contains(TEXT("Test Street")));
	AddInfo(A.ToString());
	return true;
}

// The wheel paths are drawn in the road's own across coordinate: stitched to a crossing it ran through every value and the
// paths became contour lines (Chicago, 2026-12-22).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebWheelPaths, "OSDS.World.SeamWeb.WheelPaths", OsdsWebTest::Flags)
bool FOsdsWebWheelPaths::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	FAllParts Parts;
	FOsdsMeshData Two;
	auto Corner = [&Two](double X, double Y, double Across, double HalfW)
	{
		Two.UV2.Add(FVector2D(Across, HalfW));
		return Two.Add(FVector(X, Y, 0.0), FVector::UpVector);
	};
	const int32 A = Corner(0, 0, 0.0, 5.0), C = Corner(1000, 0, 1.0, 5.0), D = Corner(0, 1000, 0.0, 5.0);
	const int32 E = Corner(1000, 1000, FOsdsMeshData::AcrossOffRoad, 0.0);
	Two.Tri(A, C, D, FVector::UpVector);
	Two.Tri(C, E, D, FVector::UpVector);
	TestEqual(TEXT("one of the two faces is half road, half crossing"), OsdsSeamWeb::PlainWhereMixed(Two), 1);
	TestEqual(TEXT("the road's own face keeps its paths"), Two.UV2[Two.Indices[0]].Y, 5.0);
	TestEqual(TEXT("nothing is left mixed"), OsdsSeamWeb::PlainWhereMixed(Two), 0);
	// Two roads' corners that pass edge by edge (3 m of coordinate over 10 m of ground) still bend the paths.
	FOsdsMeshData Bent;
	for (const FVector& V : { FVector(0, 0, 2.0), FVector(1000, 0, 5.0), FVector(0, 1000, 3.0) })
	{
		Bent.UV2.Add(FVector2D(0.5 + V.Z / 14.0, 7.0));
		Bent.Add(FVector(V.X, V.Y, 0.0), FVector::UpVector);
	}
	Bent.Tri(0, 1, 2, FVector::UpVector);
	TestEqual(TEXT("a face whose coordinate runs too slowly is two roads"), OsdsSeamWeb::PlainWhereMixed(Bent), 1);

	FOsdsTileData Data;
	Data.Id = FIntPoint(100, 100);
	Data.Grid = 4;
	Data.Heights.Init(10.f, 25);
	for (int32 k = 0; k < 2; ++k)
	{
		FOsdsRoadRow& R = Data.Roads.AddDefaulted_GetRef();
		R.Class = k ? TEXT("tertiary") : TEXT("primary");
		R.WidthM = k ? 9.0 : 14.0;
		if (k) R.Points = { FVector2d(0.42, 0.0), FVector2d(0.55, 1.0) };
		else R.Points = { FVector2d(0.0, 0.5), FVector2d(1.0, 0.5) };
	}
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.SeamWeb"));
	if (!TestNotNull(TEXT("the switch"), Switch)) return false;
	const int32 Old = Switch->GetInt();
	auto Worn = [](const FOsdsMeshData& M)
	{
		double M2 = 0.0;
		for (int32 I = 0; I + 2 < M.Indices.Num(); I += 3)
		{
			if (FMath::Min3(M.UV2[M.Indices[I]].Y, M.UV2[M.Indices[I + 1]].Y, M.UV2[M.Indices[I + 2]].Y) < 1.5) continue;
			const FVector P = M.Positions[M.Indices[I]];
			M2 += 0.5e-4 * FVector::CrossProduct(M.Positions[M.Indices[I + 1]] - P, M.Positions[M.Indices[I + 2]] - P).Size();
		}
		return M2;
	};
	Switch->Set(0, ECVF_SetByCode);
	const auto Off = OsdsTileBuilder::Build(Data, 300.0);
	Switch->Set(1, ECVF_SetByCode);
	const auto On = OsdsTileBuilder::Build(Data, 300.0);
	Switch->Set(Old, ECVF_SetByCode);
	FOsdsMeshData Road = On->Layer(ELayer::Asphalt), Before = Off->Layer(ELayer::Asphalt);
	const double WornOff = Worn(Before), WornOn = Worn(Road);
	AddInfo(FString::Printf(TEXT("wheel paths on %.0f m2 with the web, %.0f m2 without"), WornOn, WornOff));
	TestEqual(TEXT("no face of a built crossing is mixed"), OsdsSeamWeb::PlainWhereMixed(Road), 0);
	TestEqual(TEXT("nor was one before the web (the rule finds no fault in plain roads)"), OsdsSeamWeb::PlainWhereMixed(Before), 0);
	TestTrue(TEXT("the roads keep their wheel paths"), WornOff > 1000.0 && WornOn > 0.75 * WornOff);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsWebAssembly, "OSDS.World.SeamWeb.TileSwitch", OsdsWebTest::Flags)
bool FOsdsWebAssembly::RunTest(const FString& Parameters)
{
	using namespace OsdsWebTest;
	FAllParts Parts;
	IConsoleVariable* Switch = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.SeamWeb"));
	if (!TestNotNull(TEXT("Seam Web console switch"), Switch)) return false;
	FOsdsTileData Data;
	Data.Id = FIntPoint(100, 100);
	Data.Grid = 4;
	Data.Heights.Init(10.f, 25);
	FOsdsRoadRow& R = Data.Roads.AddDefaulted_GetRef();
	R.Class = TEXT("secondary");
	R.Points = { FVector2d(0.1, 0.5), FVector2d(0.9, 0.5) };
	FOsdsLandPolygon& Lot = Data.Land.AddDefaulted_GetRef();
	Lot.Class = TEXT("parking");
	Lot.Rings = { { FVector2d(0.2, 0.2), FVector2d(0.4, 0.2), FVector2d(0.4, 0.6), FVector2d(0.2, 0.6) } };
	const int32 Old = Switch->GetInt();
	Switch->Set(0, ECVF_SetByCode);
	const auto Off = OsdsTileBuilder::Build(Data, 100.0);
	const auto Again = OsdsTileBuilder::Build(Data, 100.0);
	Switch->Set(1, ECVF_SetByCode);
	const auto On = OsdsTileBuilder::Build(Data, 100.0);
	Switch->Set(Old, ECVF_SetByCode);
	// Off is the old build: the same every time, every layer untouched by the pass (the terrain is
	// the whole regular grid, two triangles a cell), and it differs from On.
	bool bSame = true, bDiffers = false;
	for (int32 L = 0; L < static_cast<int32>(ELayer::Count); ++L)
	{
		const FOsdsMeshData& A = Off->Layers[L];
		const FOsdsMeshData& C = Again->Layers[L];
		bSame &= A.Indices == C.Indices && A.Positions == C.Positions && A.Colors == C.Colors && A.UV0 == C.UV0;
		bDiffers |= A.Indices != On->Layers[L].Indices || A.Positions != On->Layers[L].Positions;
	}
	TestTrue(TEXT("off builds the same tile every time"), bSame);
	TestTrue(TEXT("on changes the tile"), bDiffers);
	TestEqual(TEXT("off keeps the regular terrain grid"), Off->Layer(ELayer::Terrain).Indices.Num(), 6 * Off->TerrainN * Off->TerrainN);
	double Low, High;
	TestTrue(TEXT("off keeps the original continuous grid"), Sample(Off->Layer(ELayer::Terrain), 3000, 5000, Low, High)
		&& !Off->WebGround && Off->SeamWebMs == 0.0);
	TestFalse(TEXT("on cuts ground before install"), Sample(On->Layer(ELayer::Terrain), 3000, 5000, Low, High));
	TestTrue(TEXT("the start picker sees the surviving road"), On->RoadTops && On->RoadTops->Top(FVector2d(30, 50), High));
	constexpr int32 N = OsdsGroundMask::Size;
	TestTrue(TEXT("lot coverage uses the ground skin only when enabled"), Off->Mask[(N/4)*N+N/4].B == 0 && On->Mask[(N/4)*N+N/4].B == 255);
	AddInfo(FString::Printf(TEXT("Seam Web took %.2f ms"), On->SeamWebMs));
	return true;
}
#endif

// Copyright OSDS contributors. All Rights Reserved.
//
// Nothing stands in the road (the "random columns on roads" of the 2026-12-13 playtest): no pole,
// mast, post, trunk or model has its foot inside any carriageway, of its own road or of another
// (a junction mouth, a side street, the other half of a divided road, a slip road). Counted
// over the bundled Miami Beach tiles and over every recorded place.

#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsGeo.h"
#include "World/OsdsRoadNetwork.h"
#include "World/OsdsSignals.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsWorldSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsStartTest
{
	bool BuildPlace(const FString& Dir, FOsdsWorldFrame& OutFrame, TMap<FIntPoint, TSharedRef<FOsdsTileBuild>>& OutBuilt, FVector& OutStartCm);
	int32 CountRecordedPlaces(const TArray<FString>& Roots);
	FString NoRecordedPlacesMessage(const TArray<FString>& Roots);
}

namespace OsdsRoadClearTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	/** Inside a carriageway by this much counts: a foot on the edge line itself is the kerb's business. */
	constexpr double InsideM = 0.2;
	/** A car's height: what stands between 0.3 m (over any kerb) and 2.55 m over the road surface is in its way. */
	constexpr double CarLowM = 0.3, CarHighM = 2.55;

	struct FObject
	{
		FString Kind;
		FVector WorldCm = FVector::ZeroVector;
		double TopM = 0.0;
		FIntPoint Tile = FIntPoint::ZeroValue;
	};

	struct FCount
	{
		int32 InRoad = 0;
		int32 Total = -1; // -1: this kind is only seen when it stands in the road
		TArray<FObject> First;
	};

	struct FPlace
	{
		const FOsdsWorldFrame* Frame = nullptr;
		const TMap<FIntPoint, TSharedRef<FOsdsTileBuild>>* Built = nullptr;

		/** Whether a world point (m) lies inside a carriageway of any built tile; with a height span (m) set, only a road surface that puts part of the span at a car's height. */
		bool InRoad(const FVector2d& WorldM, TOptional<double> LowM = TOptional<double>(), TOptional<double> HighM = TOptional<double>()) const
		{
			for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : *Built)
			{
				const FVector Origin = Frame->TileOriginCm(Pair.Key);
				const FVector2d Local = WorldM - FVector2d(Origin.X, Origin.Y) / 100.0;
				const double Side = Pair.Value->TileSizeM;
				if (Local.X < -2.0 || Local.Y < -2.0 || Local.X > Side + 2.0 || Local.Y > Side + 2.0) continue;
				FOsdsRoadHit Hit;
				if (!LowM.IsSet())
				{
					if (Pair.Value->Roads.FindCarriageway(Local, Hit, INDEX_NONE, -InsideM)) return true;
					continue;
				}
				// A road surface H with Low < H + CarHigh and High > H + CarLow.
				const double Lo = LowM.GetValue() - CarHighM, Hi = HighM.Get(LowM.GetValue()) - CarLowM;
				if (Hi <= Lo) continue;
				if (Pair.Value->Roads.FindCarriageway(Local, Hit, INDEX_NONE, -InsideM, MIN_int32, 0.5 * (Lo + Hi), 0.5 * (Hi - Lo), 0.5 * (Hi - Lo))) return true;
			}
			return false;
		}

		/** The placers' own question (FOsdsRoadNetwork::CanStandAt, 0.5 m off every carriageway), over every built tile. */
		bool CanStand(const FVector2D& WorldM) const
		{
			for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : *Built)
			{
				const FVector Origin = Frame->TileOriginCm(Pair.Key);
				const FVector2d Local(WorldM.X - Origin.X / 100.0, WorldM.Y - Origin.Y / 100.0);
				const double Side = Pair.Value->TileSizeM;
				if (Local.X < -2.0 || Local.Y < -2.0 || Local.X > Side + 2.0 || Local.Y > Side + 2.0) continue;
				if (!Pair.Value->Roads.CanStandAt(Local, 0.5)) return false;
			}
			return true;
		}
	};

	void Add(TMap<FString, FCount>& Counts, const FObject& O)
	{
		FCount& C = Counts.FindOrAdd(O.Kind);
		++C.InRoad;
		if (C.First.Num() < 5) C.First.Add(O);
	}

	void AddTotal(TMap<FString, FCount>& Counts, const TCHAR* Kind, int32 N)
	{
		FCount& C = Counts.FindOrAdd(Kind);
		C.Total = FMath::Max(C.Total, 0) + N;
	}

	/** Everything standing in a road of one place, by kind. */
	TMap<FString, FCount> Count(const FOsdsWorldFrame& Frame, const TMap<FIntPoint, TSharedRef<FOsdsTileBuild>>& Built)
	{
		namespace Kind = OsdsSurfaceKind;
		TMap<FString, FCount> Counts;
		FPlace Place{ &Frame, &Built };
		TArray<FOsdsSignalJunction> Junctions;
		for (const TPair<FIntPoint, TSharedRef<FOsdsTileBuild>>& Pair : Built)
		{
			const FOsdsTileBuild& B = *Pair.Value;
			const FVector Origin = Frame.TileOriginCm(Pair.Key);
			const FVector2d OriginM(Origin.X / 100.0, Origin.Y / 100.0);
			AddTotal(Counts, TEXT("street light pole"), B.StreetLights);
			AddTotal(Counts, TEXT("sign post"), B.StopSigns);

			// The props mesh (street lights, stop signs, furniture, palm trunks): every vertex a car's
			// height over a carriageway, gathered into objects 1.2 m apart.
			const FOsdsMeshData& Props = B.Layer(EOsdsTileLayer::Props);
			TMap<FIntPoint, float> Tops;
			auto Cell = [](const FVector2d& P) { return FIntPoint(FMath::FloorToInt(P.X / 0.5), FMath::FloorToInt(P.Y / 0.5)); };
			for (const FVector& V : Props.Positions)
			{
				float& Top = Tops.FindOrAdd(Cell(FVector2d(V.X, V.Y) / 100.0), -1e9f);
				Top = FMath::Max(Top, static_cast<float>(V.Z / 100.0));
			}
			struct FCluster { FVector2d P; double LowZ; float SurfaceKind; };
			TArray<FCluster> Clusters;
			const bool bKinds = Props.UV1.Num() == Props.Positions.Num();
			for (int32 t = 0; t + 2 < Props.Indices.Num(); t += 3)
			{
				// A triangle with a corner or its middle over a carriageway, part of it at a car's height.
				const FVector3d Q[3] = { FVector3d(Props.Positions[Props.Indices[t]]) / 100.0, FVector3d(Props.Positions[Props.Indices[t + 1]]) / 100.0, FVector3d(Props.Positions[Props.Indices[t + 2]]) / 100.0 };
				const double Low = FMath::Min3(Q[0].Z, Q[1].Z, Q[2].Z), High = FMath::Max3(Q[0].Z, Q[1].Z, Q[2].Z);
				const FVector3d Mid = (Q[0] + Q[1] + Q[2]) / 3.0;
				for (const FVector3d& V : { Q[0], Q[1], Q[2], Mid })
				{
					const FVector2d P(V.X, V.Y);
					bool bKnown = false;
					for (const FCluster& C : Clusters) if (FVector2d::DistSquared(C.P, P) < 1.44) { bKnown = true; break; }
					if (bKnown || !Place.InRoad(OriginM + P, Low, High)) continue;
					Clusters.Add({ P, Low, bKinds ? static_cast<float>(FMath::FloorToDouble(Props.UV1[Props.Indices[t]].X + 0.01)) : -1.f });
				}
			}
			for (const FCluster& C : Clusters)
			{
				float Top = -1e9f;
				for (int32 dx = -1; dx <= 1; ++dx) for (int32 dy = -1; dy <= 1; ++dy) if (const float* T = Tops.Find(Cell(C.P) + FIntPoint(dx, dy))) Top = FMath::Max(Top, *T);
				FOsdsRoadHit Hit;
				const double Road = B.Roads.FindCarriageway(C.P, Hit, INDEX_NONE, 0.5) ? Hit.Height : C.LowZ;
				FObject O;
				O.TopM = Top - Road;
				O.Kind = C.SurfaceKind == Kind::Bark ? TEXT("palm trunk")
					: C.SurfaceKind == Kind::Metal || C.SurfaceKind == Kind::LampGlass ? (O.TopM >= 4.0 ? TEXT("street light pole") : O.TopM >= 1.5 ? TEXT("sign post") : TEXT("street furniture"))
					: FString::Printf(TEXT("other prop (surface kind %.0f)"), C.SurfaceKind);
				O.WorldCm = Origin + FVector(C.P.X * 100.0, C.P.Y * 100.0, C.LowZ * 100.0);
				O.Tile = Pair.Key;
				Add(Counts, O);
			}

			// Models placed by rule (grass, bushes, street furniture) and the tile's palms.
			const TArray<FOsdsCarlaEntry>& Entries = OsdsCarlaCatalog::Entries();
			for (const FOsdsPropInstance& I : B.PropInstances)
			{
				const FString Name = FString::Printf(TEXT("model: %s"), Entries.IsValidIndex(I.Entry) ? *Entries[I.Entry].Kind : TEXT("?"));
				AddTotal(Counts, *Name, 1);
				if (!Place.InRoad(OriginM + FVector2d(I.LocationCm.X, I.LocationCm.Y) / 100.0, I.LocationCm.Z / 100.0 - 0.2, I.LocationCm.Z / 100.0 + 0.5)) continue;
				Add(Counts, { Name, Origin + I.LocationCm, 0.0, Pair.Key });
			}
			AddTotal(Counts, TEXT("palm"), B.PalmInstances.Num());
			for (const FOsdsPalmInstance& I : B.PalmInstances)
			{
				if (!Place.InRoad(OriginM + FVector2d(I.LocationCm.X, I.LocationCm.Y) / 100.0, I.LocationCm.Z / 100.0 - 0.2, I.LocationCm.Z / 100.0 + 0.5)) continue;
				Add(Counts, { TEXT("palm"), Origin + I.LocationCm, 0.0, Pair.Key });
			}
			AOsdsSignals::AddJunctionsOf(B, Origin, Junctions);
		}
		// Signal masts: up to four a junction, where AOsdsSignals::Rebuild stands them.
		int32 Masts = 0;
		for (const FOsdsSignalJunction& J : Junctions)
		{
			for (int32 Axis = 0; Axis < 2; ++Axis)
			for (int32 Way = -1; Way <= 1; Way += 2)
			{
				FVector2D P;
				if (!AOsdsSignals::PlacePole(J, Axis, Way, [&Place](const FVector2D& XYM) { return Place.CanStand(XYM); }, P)) continue;
				++Masts;
				if (!Place.InRoad(FVector2d(P.X, P.Y))) continue;
				Add(Counts, { TEXT("signal mast"), FVector(P.X * 100.0, P.Y * 100.0, 0.0), 6.4, FIntPoint::ZeroValue });
			}
		}
		AddTotal(Counts, TEXT("signal mast"), Masts);
		return Counts;
	}

	/** Logs one place's counts ("ROADCLEAR place: kind n of total ...") and returns how many objects stand in a road. */
	int32 Report(FAutomationTestBase& Test, const FString& Name, const FOsdsWorldFrame& Frame, const TMap<FString, FCount>& Counts)
	{
		int32 Sum = 0;
		TArray<FString> Kinds;
		Counts.GetKeys(Kinds);
		Kinds.Sort();
		for (const FString& K : Kinds)
		{
			const FCount& C = Counts[K];
			Sum += C.InRoad;
			Test.AddInfo(FString::Printf(TEXT("ROADCLEAR %s: %s: %d in a road of %s"), *Name, *K, C.InRoad, C.Total >= 0 ? *FString::FromInt(FMath::Max(C.Total, C.InRoad)) : TEXT("?")));
			for (const FObject& O : C.First)
			{
				double Lon = 0.0, Lat = 0.0;
				Frame.WorldCmToLonLat(O.WorldCm, Lon, Lat);
				Test.AddWarning(FString::Printf(TEXT("ROADCLEAR %s: %s in a road at lat %.6f lon %.6f (tile %d_%d at %.1f, %.1f m, top %.1f m over the road)"), *Name, *K, Lat, Lon, O.Tile.X, O.Tile.Y, (O.WorldCm.X - Frame.TileOriginCm(O.Tile).X) / 100.0, (O.WorldCm.Y - Frame.TileOriginCm(O.Tile).Y) / 100.0, O.TopM));
			}
		}
		Test.AddInfo(FString::Printf(TEXT("ROADCLEAR %s: TOTAL %d in a road"), *Name, Sum));
		return Sum;
	}
}

namespace OsdsRoadClearTest
{
	// The bundled Miami Beach tiles. The fast tier builds a 2 x 2 block (a tile takes 8 to 15 s to
	// build, measured 2026-12-13); the slow BundledAll builds all 24.
	static bool RunBundled(FAutomationTestBase& Test, bool bAll)
	{
		const FOsdsWorldFrame Frame = FOsdsWorldFrame::ForPlace(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat);
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data"), TEXT("tiles"), TEXT("*.json")), true, false);
		TMap<FIntPoint, TSharedRef<FOsdsTileBuild>> Built;
		for (const FString& File : Files)
		{
			FString X, Y;
			if (!FPaths::GetBaseFilename(File).Split(TEXT("_"), &X, &Y) || !X.IsNumeric() || !Y.IsNumeric()) continue;
			const FIntPoint Id(FCString::Atoi(*X), FCString::Atoi(*Y));
			FOsdsTileData Data;
			FString Error;
			if (!bAll && (Id.X < 18178 || Id.X > 18179 || Id.Y < 27906 || Id.Y > 27907)) continue;
			if (!OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(Id), Data, Error)) continue;
			const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(Id, Frame.TileSizeM, [&Built](const FIntPoint& T) -> const FOsdsTileBuild* { const TSharedRef<FOsdsTileBuild>* F = Built.Find(T); return F ? &F->Get() : nullptr; });
			Built.Add(Id, OsdsTileBuilder::Build(Data, Frame.TileSizeM, Contracts));
		}
		if (!Test.TestTrue(TEXT("bundled tiles build"), Built.Num() > 0)) return false;
		const TMap<FString, FCount> Counts = Count(Frame, Built);
		const int32 InRoad = Report(Test, TEXT("miami-bundled"), Frame, Counts);
		const FCount* Lights = Counts.Find(TEXT("street light pole"));
		Test.TestTrue(TEXT("street lights were checked"), Lights && Lights->Total > 10);
		Test.TestEqual(TEXT("poles, masts, posts, trunks and models standing in a road"), InRoad, 0);
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadClearBundledTest, "OSDS.World.RoadClear.Bundled", OsdsRoadClearTest::Flags)
bool FOsdsRoadClearBundledTest::RunTest(const FString& Parameters)
{
	return OsdsRoadClearTest::RunBundled(*this, false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadClearBundledAllTest, "OSDS.World.RoadClear.BundledAll", OsdsRoadClearTest::Flags)
bool FOsdsRoadClearBundledAllTest::RunTest(const FString& Parameters)
{
	return OsdsRoadClearTest::RunBundled(*this, true);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsRoadClearRecordedTest, "OSDS.World.RoadClear.Recorded", OsdsRoadClearTest::Flags)
bool FOsdsRoadClearRecordedTest::RunTest(const FString& Parameters)
{
	// Every recorded place (Saved/StartPlaces and OSDS_PROBE_DIR; OSDS_PLACES=key,key picks some).
	// A slow test (Config/Tests/Tags.ini); skipped where no place is recorded (a fresh worktree).
	TArray<FString> Roots = { FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("StartPlaces")) };
	const FString Probe = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_PROBE_DIR"));
	if (!Probe.IsEmpty()) Roots.Add(Probe);
	if (OsdsStartTest::CountRecordedPlaces(Roots) == 0)
	{
		AddInfo(OsdsStartTest::NoRecordedPlacesMessage(Roots));
		return true;
	}
	TArray<FString> Only;
	FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_PLACES")).ParseIntoArray(Only, TEXT(","), true);
	int32 Places = 0, InRoad = 0;
	for (const FString& Root : Roots)
	{
		TArray<FString> Dirs;
		IFileManager::Get().FindFiles(Dirs, *FPaths::Combine(Root, TEXT("*")), false, true);
		Dirs.Sort();
		for (const FString& Dir : Dirs)
		{
			if (Only.Num() > 0 && !Only.Contains(Dir)) continue;
			FOsdsWorldFrame Frame;
			TMap<FIntPoint, TSharedRef<FOsdsTileBuild>> Built;
			FVector StartCm;
			if (!OsdsStartTest::BuildPlace(FPaths::Combine(Root, Dir), Frame, Built, StartCm)) continue;
			++Places;
			InRoad += OsdsRoadClearTest::Report(*this, Dir, Frame, OsdsRoadClearTest::Count(Frame, Built));
		}
	}
	AddInfo(FString::Printf(TEXT("ROADCLEAR recorded: %d places, %d objects in a road, stand rule %s"), Places, InRoad, FOsdsRoadNetwork::StandRuleOn() ? TEXT("on") : TEXT("off")));
	TestEqual(TEXT("poles, masts, posts, trunks and models standing in a road"), InRoad, 0);
	return true;
}

#endif

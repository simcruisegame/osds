// Copyright OSDS contributors. All Rights Reserved.

#include "Async/ParallelFor.h"
#include "Atlas/OsdsAtlasClient.h"
#include "Async/TaskGraphInterfaces.h"
#include "Dom/JsonObject.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Knowledge/OsdsPlaceGraph.h"
#include "Knowledge/OsdsPlaceGraphSubsystem.h"
#include "Live/OsdsSavedPlaces.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "StaticMeshResources.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsGeo.h"
#include "World/OsdsGrass.h"
#include "World/OsdsRoadCheck.h"
#include "World/OsdsSavedTiles.h"
#include "World/OsdsStreetProps.h"
#include "World/OsdsTileData.h"
#include "World/OsdsTrackDetail.h"
#include "World/OsdsTracks.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldSubsystem.h"
#include "Hash/xxhash.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace OsdsSavedTilesTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
	using namespace OsdsSavedTiles;

	FString Dir() { return FPaths::ProjectSavedDir() / TEXT("Automation") / TEXT("SavedTiles"); }
	double MiamiM() { return FOsdsWorldFrame::ForPlace(UOsdsWorldSubsystem::BundledLon, UOsdsWorldSubsystem::BundledLat).TileSizeM; }

	bool Bundled(FAutomationTestBase& Test, const FIntPoint& Id, FOsdsTileData& Data)
	{
		FString Error;
		return Test.TestTrue(FString::Printf(TEXT("tile %s loads %s"), *OsdsTileName(Id), *Error), OsdsTileData::LoadFile(OsdsTileData::BundledTilePath(Id), Data, Error));
	}

	/** A flat tile with a banked oval's lap in it: the frame and the surface a file does not hold. */
	bool Oval(FOsdsTileData& Data, double& SideM)
	{
		for (const FOsdsTrack& T : OsdsTracks::All())
		{
			if (!T.bBanked || T.Kind != EOsdsTrackKind::Oval || T.CourseLonLat.Num() < 8) continue;
			const FVector2d At = OsdsGeo::LonLatToTile(T.StartLon, T.StartLat);
			Data = FOsdsTileData();
			Data.Id = FIntPoint(FMath::FloorToInt(At.X), FMath::FloorToInt(At.Y));
			Data.Grid = 32;
			Data.Heights.Init(30.f, 33 * 33);
			const FVector2d Origin(Data.Id.X, Data.Id.Y);
			for (int32 i = 0; i < T.CourseLonLat.Num(); ++i)
			{
				const FVector2d P = T.CourseLonLat[i], Q = T.CourseLonLat[(i + 1) % T.CourseLonLat.Num()];
				const FVector2d A = OsdsGeo::LonLatToTile(P.X, P.Y) - Origin, B = OsdsGeo::LonLatToTile(Q.X, Q.Y) - Origin;
				double T0 = 0.0, T1 = 1.0;
				if (!OsdsTrackDetail::ClipToSquare(A, B, 1.0, T0, T1)) continue;
				const FVector2d From = FMath::Lerp(A, B, T0), To = FMath::Lerp(A, B, T1);
				if (Data.Roads.Num() > 0 && Data.Roads.Last().Points.Last().Equals(From, 1e-9)) { Data.Roads.Last().Points.Add(To); continue; }
				FOsdsRoadRow Row;
				Row.Class = OsdsTracks::RacewayClass;
				Row.WidthM = T.WidthM;
				Row.Points = { From, To };
				Data.Roads.Add(Row);
			}
			SideM = OsdsGeo::TileSizeMetres(T.StartLat);
			return Data.Roads.Num() > 0;
		}
		return false;
	}

	/** Where two lots of bytes part, by the first list's parts. */
	FString FirstDifference(const TArray<uint8>& A, const TArray<uint8>& B, const TArray<TPair<FString, int32>>& Parts)
	{
		const int32 N = FMath::Min(A.Num(), B.Num());
		int32 At = 0;
		while (At < N && A[At] == B[At]) ++At;
		if (At == N && A.Num() == B.Num()) return FString();
		for (const TPair<FString, int32>& P : Parts) if (At < P.Value) return FString::Printf(TEXT("%s, byte %d of %d / %d"), *P.Key, At, A.Num(), B.Num());
		return TEXT("the length");
	}

	bool SameBuffers(const FStaticMeshRenderData* A, const FStaticMeshRenderData* B)
	{
		if (!A || !B) return A == B;
		const FStaticMeshLODResources &La = A->LODResources[0], &Lb = B->LODResources[0];
		if (La.Sections.Num() != Lb.Sections.Num() || La.GetNumVertices() != Lb.GetNumVertices() || La.GetNumTriangles() != Lb.GetNumTriangles()) return false;
		for (int32 i = 0; i < La.Sections.Num(); ++i)
		{
			const FStaticMeshSection &Sa = La.Sections[i], &Sb = Lb.Sections[i];
			if (Sa.FirstIndex != Sb.FirstIndex || Sa.NumTriangles != Sb.NumTriangles || Sa.bCastShadow != Sb.bCastShadow || Sa.bVisibleInRayTracing != Sb.bVisibleInRayTracing) return false;
		}
		return A->Bounds.Origin == B->Bounds.Origin && A->Bounds.BoxExtent == B->Bounds.BoxExtent;
	}

	/** Built, turned into bytes, written, read and filled again: the same tile, for every question the game asks one. */
	void RoundTrip(FAutomationTestBase& Test, const FString& Name, const FOsdsTileData& Data, double SideM, const TArray<FOsdsSeamEnd>& Contracts)
	{
		const double BuildFrom = FPlatformTime::Seconds();
		const TSharedRef<FOsdsTileBuild> Built = OsdsTileBuilder::Build(Data, SideM, Contracts);
		const double BuildMs = (FPlatformTime::Seconds() - BuildFrom) * 1000.0;
		OsdsGrass::BuildMap(Data, *Built, SideM); // a run with no pictures leaves it out
		const TSharedPtr<const FOsdsTilePlan, ESPMode::ThreadSafe> Plan = OsdsPlaceHub::FindPlan(Data.Id);
		FMade Made, Back;
		Made.AerialKey = Data.AerialKey;
		Made.Area = AreaStamp(Data.Id);
		Made.Utc = FDateTime::UtcNow();
		Made.Contracts = Contracts;
		TArray<uint8> Bytes, Read, Again;
		TArray<TPair<FString, int32>> Parts;
		double T = FPlatformTime::Seconds();
		ToBytes(*Built, Made, Plan.Get(), Bytes, &Parts);
		const double CopyMs = (FPlatformTime::Seconds() - T) * 1000.0;
		const FString File = Dir() / OsdsTileName(Data.Id) + TEXT(".tile");
		T = FPlatformTime::Seconds();
		if (!Test.TestTrue(Name + TEXT(": written"), Write(File, Bytes))) return;
		const double WriteMs = (FPlatformTime::Seconds() - T) * 1000.0;
		FString Why;
		T = FPlatformTime::Seconds();
		if (!Test.TestTrue(Name + TEXT(": read ") + Why, OsdsSavedTiles::Read(File, Read, Why))) return;
		const double ReadMs = (FPlatformTime::Seconds() - T) * 1000.0;
		Test.TestTrue(Name + TEXT(": the file gives back its bytes"), Read == Bytes);
		const TSharedRef<FOsdsTileBuild> Loaded = MakeShared<FOsdsTileBuild>();
		TSharedPtr<FOsdsTilePlan, ESPMode::ThreadSafe> PlanBack;
		T = FPlatformTime::Seconds();
		if (!Test.TestTrue(Name + TEXT(": a whole tile"), FromBytes(Read, *Loaded, Back, PlanBack))) return;
		const double FillMs = (FPlatformTime::Seconds() - T) * 1000.0;
		ToBytes(*Loaded, Back, PlanBack.Get(), Again);
		const FString Differs = FirstDifference(Bytes, Again, Parts);
		Test.TestTrue(FString::Printf(TEXT("%s: every number comes back (%s)"), *Name, *Differs), Differs.IsEmpty());

		// What is made again from the rest: as for a tile that is drawn, though this run draws nothing.
		T = FPlatformTime::Seconds();
		OsdsTileBuilder::MakeDrawn(*Loaded, true);
		const double DrawMs = (FPlatformTime::Seconds() - T) * 1000.0;
		OsdsTileBuilder::MakeDrawn(*Built, true);
		Test.TestTrue(Name + TEXT(": the drawn mesh"), Built->RenderData.IsValid() && SameBuffers(Built->RenderData.Get(), Loaded->RenderData.Get()));
		Test.TestTrue(Name + TEXT(": the drawn layers"), Built->RenderSlots == Loaded->RenderSlots);
		Test.TestTrue(Name + TEXT(": the wires"), SameBuffers(Built->ThinData.Get(), Loaded->ThinData.Get()));
		Test.TestTrue(Name + TEXT(": the water"), SameBuffers(Built->RealWaterData.Get(), Loaded->RealWaterData.Get()));
		Test.TestTrue(Name + TEXT(": the mask's pictures"), Built->MaskMips.Num() > 0 && Built->MaskMips == Loaded->MaskMips);
		Test.TestTrue(Name + TEXT(": the ground recipe's pictures"), Built->RecipeMips == Loaded->RecipeMips);

		// The questions a drive asks: the ground, the road, what may stand, walls, the start pick's road faces.
		FRandomStream Dice(4500);
		int32 Ground = 0, Road = 0, Stand = 0, Wall = 0, Top = 0, Oval = 0, OnRoad = 0;
		constexpr int32 Asked = 4000;
		for (int32 i = 0; i < Asked; ++i)
		{
			const FVector2d P(Dice.FRandRange(0.0, SideM), Dice.FRandRange(0.0, SideM));
			const double Za = Built->TerrainHeightAt(P), Zb = Loaded->TerrainHeightAt(P);
			Ground += Za != Zb;
			FOsdsRoadHit Ha, Hb;
			const bool Ra = Built->Roads.FindCarriageway(P, Ha), Rb = Loaded->Roads.FindCarriageway(P, Hb);
			OnRoad += Ra;
			Road += Ra != Rb || Ha.Ribbon != Hb.Ribbon || Ha.Station != Hb.Station || Ha.Height != Hb.Height || Ha.Lateral != Hb.Lateral;
			Stand += Built->Roads.CanStandAt(P) != Loaded->Roads.CanStandAt(P);
			Wall += Built->IntersectsBuilding(P, 1.0, Za, Za + 5.0) != Loaded->IntersectsBuilding(P, 1.0, Za, Za + 5.0);
			double Ta = 0.0, Tb = 0.0;
			const bool Fa = Built->RoadTops->Top(P, Ta), Fb = Loaded->RoadTops->Top(P, Tb);
			Top += Fa != Fb || Ta != Tb;
			double Oa = 0.0, Ob = 0.0, Wa = 0.0, Wb = 0.0;
			Oval += Built->Roads.OvalApronAt(P, Oa, Wa) != Loaded->Roads.OvalApronAt(P, Ob, Wb) || Oa != Ob || Wa != Wb;
		}
		Test.TestEqual(Name + TEXT(": heights of the ground that differ"), Ground, 0);
		Test.TestEqual(Name + TEXT(": roads found that differ"), Road, 0);
		Test.TestEqual(Name + TEXT(": places to stand that differ"), Stand, 0);
		Test.TestEqual(Name + TEXT(": walls that differ"), Wall, 0);
		Test.TestEqual(Name + TEXT(": road faces that differ"), Top, 0);
		Test.TestEqual(Name + TEXT(": oval heights that differ"), Oval, 0);
		Test.TestEqual(Name + TEXT(": the oval's frame"), Built->Roads.GetOvalFrame() != nullptr, Loaded->Roads.GetOvalFrame() != nullptr);
		Test.TestTrue(Name + TEXT(": the building plans"), Plan.IsValid() == PlanBack.IsValid());
		FString Sizes;
		int32 Last = 0;
		for (const TPair<FString, int32>& P : Parts) { Sizes += FString::Printf(TEXT(" %s %.1f,"), *P.Key, (P.Value - Last) / 1048576.0); Last = P.Value; }
		Test.AddInfo(FString::Printf(TEXT("SAVED %s: build %.0f ms (without pictures); copy %.0f, write %.0f; read %.0f, fill %.0f, make ready to draw %.0f ms; %.1f MB as %.1f MB on the disk; %d triangles; %d of %d points on a road"),
			*Name, BuildMs, CopyMs, WriteMs, ReadMs, FillMs, DrawMs, Bytes.Num() / 1048576.0, IFileManager::Get().FileSize(*File) / 1048576.0, Built->NumTriangles(), OnRoad, Asked));
		Test.AddInfo(FString::Printf(TEXT("SAVED %s, MB:%s"), *Name, *Sizes));
	}

	/** Two builds of the same map, side by side: the same bytes. */
	void Twice(FAutomationTestBase& Test, const FString& Name, const FOsdsTileData& Data, double SideM, const TArray<FOsdsSeamEnd>& Contracts)
	{
		TArray<uint8> Bytes[2];
		TArray<TPair<FString, int32>> Parts;
		TSharedPtr<FOsdsTileBuild> Builds[2];
		OsdsCellContext::ClearCache(); // the record of the road is baked twice too
		ParallelFor(2, [&](int32 i) { Builds[i] = OsdsTileBuilder::Build(Data, SideM, Contracts); });
		for (int32 i = 0; i < 2; ++i)
		{
			OsdsGrass::BuildMap(Data, *Builds[i], SideM);
			ToBytes(*Builds[i], FMade(), nullptr, Bytes[i], i == 0 ? &Parts : nullptr);
		}
		const FString Differs = FirstDifference(Bytes[0], Bytes[1], Parts);
		// To hold beside another run's: the same number means the same tile after a fresh start of the program.
		Test.AddInfo(FString::Printf(TEXT("SAVED %s, tile hash %016llx"), *Name, FXxHash64::HashBuffer(Bytes[0].GetData(), Bytes[0].Num()).Hash));
		Test.TestTrue(FString::Printf(TEXT("%s: two builds are the same tile (%s)"), *Name, *Differs), Differs.IsEmpty());
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSavedTilesSameTest, "OSDS.World.SavedTiles.SameTile", OsdsSavedTilesTest::Flags)
bool FOsdsSavedTilesSameTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSavedTilesTest;
	OsdsStreetProps::Warm();
	const double SideM = MiamiM();
	FOsdsTileData Beach, North, Lap;
	if (!Bundled(*this, FIntPoint(18180, 27908), Beach) || !Bundled(*this, FIntPoint(18180, 27907), North)) return false;
	const TSharedRef<FOsdsTileBuild> NorthBuild = OsdsTileBuilder::Build(North, SideM);
	const TArray<FOsdsSeamEnd> Contracts = OsdsTileBuilder::NeighbourContracts(Beach.Id, SideM, [&](const FIntPoint& T) { return T == North.Id ? &NorthBuild.Get() : nullptr; });
	TestTrue(TEXT("the neighbour has road ends"), Contracts.Num() > 0);
	Twice(*this, TEXT("Miami Beach"), Beach, SideM, Contracts);
	RoundTrip(*this, TEXT("Miami Beach"), Beach, SideM, Contracts);
	double LapM = 0.0;
	if (!TestTrue(TEXT("a banked oval"), Oval(Lap, LapM))) return false;
	Twice(*this, TEXT("oval"), Lap, LapM, {});
	RoundTrip(*this, TEXT("oval"), Lap, LapM, {});
	IFileManager::Get().DeleteDirectory(*Dir(), false, true);
	return true;
}

/**
 * Any place, with the map helper: OSDS_SAVED_TILES_AT="lat,lon;lat,lon". The helper's own cache answers for a place driven
 * before; another one is downloaded as in the game. Without the variable the test says so and does nothing.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSavedTilesPlacesTest, "OSDS.World.SavedTiles.Places", OsdsSavedTilesTest::Flags)
bool FOsdsSavedTilesPlacesTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSavedTilesTest;
	const FString Asked = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_SAVED_TILES_AT"));
	const FOsdsAtlasConfig Config = FOsdsAtlasConfig::ResolveDefault();
	if (Asked.IsEmpty() || !Config.IsConfigured()) { AddInfo(TEXT("SAVED places: not asked for (OSDS_SAVED_TILES_AT)")); return true; }
	OsdsStreetProps::Warm();
	TArray<FString> Places;
	Asked.ParseIntoArray(Places, TEXT(";"));
	for (const FString& Place : Places)
	{
		FString Lat, Lon;
		if (!TestTrue(TEXT("lat,lon: ") + Place, Place.Split(TEXT(","), &Lat, &Lon))) continue;
		const FVector2d At = OsdsGeo::LonLatToTile(FCString::Atod(*Lon), FCString::Atod(*Lat));
		FOsdsAtlasRequest Request;
		Request.Command = TEXT("tile");
		Request.Args = { FString::FromInt(FMath::FloorToInt(At.X)), FString::FromInt(FMath::FloorToInt(At.Y)) };
		Request.TimeoutSeconds = 120.0;
		const FOsdsAtlasResult Result = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
		FOsdsTileData Data;
		FString Error;
		if (!TestTrue(FString::Printf(TEXT("%s: the helper answers %s"), *Place, *Result.Describe()), Result.IsOk() && Result.Json->Type == EJson::Object && OsdsTileData::ParseObject(Result.Json->AsObject(), Data, Error))) continue;
		AddInfo(FString::Printf(TEXT("SAVED %s: the helper took %.0f ms"), *Place, Result.Seconds * 1000.0));
		const double SideM = FOsdsWorldFrame::ForPlace(FCString::Atod(*Lon), FCString::Atod(*Lat)).TileSizeM;
		Twice(*this, Place, Data, SideM, {});
		RoundTrip(*this, Place, Data, SideM, {});
	}
	IFileManager::Get().DeleteDirectory(*Dir(), false, true);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSavedTilesFilesTest, "OSDS.World.SavedTiles.Files", OsdsSavedTilesTest::Flags)
bool FOsdsSavedTilesFilesTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSavedTilesTest;
	IFileManager& Files = IFileManager::Get();
	Files.DeleteDirectory(*Dir(), false, true);
	// A small tile of our own: 9 MB of numbers over three chunks.
	const TSharedRef<FOsdsTileBuild> Tile = MakeShared<FOsdsTileBuild>();
	Tile->Tile = FIntPoint(18180, 27908);
	Tile->TileSizeM = 550.0;
	FRandomStream Dice(7);
	for (int32 i = 0; i < 400000; ++i) Tile->CarriagewayPoints.Add(FVector(Dice.FRand(), Dice.FRand(), Dice.FRand()) * 0.1);
	Tile->Signs.AddDefaulted_GetRef().Text = TEXT("Caf\u00e9");
	FMade Made;
	Made.Utc = FDateTime::UtcNow();
	Made.Area = AreaStamp(Tile->Tile);
	TArray<uint8> Bytes;
	ToBytes(*Tile, Made, nullptr, Bytes);
	const FString File = Dir() / TEXT("18180_27908.tile");
	if (!TestTrue(TEXT("written"), Write(File, Bytes))) return false;
	auto None = [](const FString&) { return false; };
	FMade Back;
	FString Why;
	const TSharedPtr<FOsdsTileBuild> Good = Load(File, {}, None, false, Back, Why);
	if (TestTrue(TEXT("a good file is used: ") + Why, Good.IsValid()))
	{
		TestTrue(TEXT("with its numbers"), Good->CarriagewayPoints == Tile->CarriagewayPoints);
		TestEqual(TEXT("and its letters"), Good->Signs[0].Text, Tile->Signs[0].Text);
	}
	TArray<uint8> Whole;
	FFileHelper::LoadFileToArray(Whole, *File);

	// One changed bit, anywhere: at the front, in the list, through the contents, the last byte.
	int32 Fooled = 0, Kept = 0, Tried = 0;
	TArray<int64> Spots = { 0, 4, 8, 17, 25, 33, 41, 60, Whole.Num() - 1 };
	for (int32 i = 1; i < 24; ++i) Spots.Add(static_cast<int64>(Whole.Num()) * i / 24);
	for (const int64 At : Spots)
	{
		TArray<uint8> Bad = Whole;
		Bad[At] ^= 0x10;
		FFileHelper::SaveArrayToFile(Bad, *File);
		++Tried;
		Fooled += Load(File, {}, None, false, Back, Why).IsValid() ? 1 : 0;
		Kept += Files.FileExists(*File) ? 1 : 0;
	}
	for (const int64 Length : { int64(0), int64(3), int64(40), int64(Whole.Num() / 2), int64(Whole.Num() - 1) })
	{
		FFileHelper::SaveArrayToFile(TArrayView<const uint8>(Whole.GetData(), Length), *File);
		++Tried;
		Fooled += Load(File, {}, None, false, Back, Why).IsValid() ? 1 : 0;
		Kept += Files.FileExists(*File) ? 1 : 0;
	}
	TestEqual(FString::Printf(TEXT("damaged files that were used, of %d"), Tried), Fooled, 0);
	TestEqual(TEXT("damaged files that stayed"), Kept, 0);
	// Bytes that say they are whole and are not: no crash, no tile.
	int32 Taken = 0;
	for (int32 i = 1; i < 60; ++i)
	{
		FOsdsTileBuild Half;
		TSharedPtr<FOsdsTilePlan, ESPMode::ThreadSafe> Plan;
		Taken += FromBytes(TConstArrayView<uint8>(Bytes.GetData(), static_cast<int32>(static_cast<int64>(Bytes.Num()) * i / 60)), Half, Back, Plan) ? 1 : 0;
	}
	TestEqual(TEXT("cut bytes taken for a tile"), Taken, 0);

	// Another version of the game: its files are not read, and go at the start.
	const FString Ours = Dir() / FPaths::GetCleanFilename(FileOf(FIntPoint(1, 2), 550.0, TEXT("")));
	const FString Theirs = Dir() / TEXT("1_2-0000000000000001-0000000000000002.tile"), Half = Dir() / TEXT("1_2.tile.77.half"), Other = Dir() / TEXT("notes.txt");
	for (const FString& F : { Ours, Theirs, Half, Other }) FFileHelper::SaveArrayToFile(Whole, *F);
	Files.SetTimeStamp(*Half, FDateTime::UtcNow() - FTimespan::FromHours(2.0));
	TestEqual(TEXT("the other version's file and the half one go"), RemoveOld(Dir()), 2);
	TestTrue(TEXT("ours stays"), Files.FileExists(*Ours) && Files.FileExists(*Other));
	{
		TArray<uint8> Foreign = Whole, Out;
		Foreign[8] ^= 1; // the code stamp
		FFileHelper::SaveArrayToFile(Foreign, *Theirs);
		TestFalse(TEXT("another version's file is not read"), OsdsSavedTiles::Read(Theirs, Out, Why));
		TestEqual(TEXT("and says so"), Why, FString(TEXT("another version of the game made it")));
	}
	TestTrue(TEXT("another look, another file"), FileOf(FIntPoint(1, 2), 550.0, TEXT("a")) != FileOf(FIntPoint(1, 2), 550.0, TEXT("b")));
	TestTrue(TEXT("another tile size, another file"), FileOf(FIntPoint(1, 2), 550.0, TEXT("a")) != FileOf(FIntPoint(1, 2), 550.001, TEXT("a")));

	// Two folders in one space: the tile driven longest ago goes first, wherever it is.
	Files.DeleteDirectory(*Dir(), false, true);
	const FString A = Dir() / TEXT("a"), B = Dir() / TEXT("b");
	const TArray<uint8> Kilo = []() { TArray<uint8> K; K.SetNumZeroed(1000); return K; }();
	const FDateTime Now = FDateTime::UtcNow();
	for (int32 i = 0; i < 4; ++i)
	{
		const FString F = (i % 2 ? B : A) / FString::FromInt(i);
		FFileHelper::SaveArrayToFile(Kilo, *F);
	}
	TestEqual(TEXT("within the space nothing goes"), OsdsSavedPlaces::TrimTo(TArray<FString>{ A, B }, 4000, Now + FTimespan::FromHours(1.0)), 0);
	TestEqual(TEXT("half the space, half the files"), OsdsSavedPlaces::TrimTo(TArray<FString>{ A, B }, 2000, Now + FTimespan::FromHours(1.0)), 2);
	TestEqual(TEXT("what this drive uses stays"), OsdsSavedPlaces::TrimTo(TArray<FString>{ A, B }, 0, Now - FTimespan::FromHours(1.0)), 0);
	TestTrue(TEXT("the tiles are among the saved places"), OsdsSavedPlaces::Folders().Contains(Folder()));
	Files.DeleteDirectory(*Dir(), false, true);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSavedTilesFitsTest, "OSDS.World.SavedTiles.Fits", OsdsSavedTilesTest::Flags)
bool FOsdsSavedTilesFitsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSavedTilesTest;
	FOsdsTileBuild Tile;
	Tile.Tile = FIntPoint(18180, 27908);
	Tile.TileSizeM = 550.0;
	FOsdsSeamEnd End;
	End.P = FVector2d(550.0, 200.0);
	End.HalfW = 4.0;
	End.HL = End.HR = 9.9;
	End.HC = 10.0;
	Tile.SeamEnds = { End };
	const FDateTime Now = FDateTime::UtcNow();
	FMade Made;
	Made.Utc = Now - FTimespan::FromDays(3.0);
	Made.Area = AreaStamp(Tile.Tile);
	FString Why;
	auto Ok = [&](const TArray<FOsdsSeamEnd>& Ends, bool bPhoto = false, bool bSharp = false) { return Fits(Tile, Made, Ends, bPhoto, bSharp, Now, Why); };
	TestTrue(TEXT("nobody beside it"), Ok({}));
	TestTrue(TEXT("a neighbour whose road meets its own"), Ok({ End }));
	FOsdsSeamEnd Low = End;
	Low.HL -= 0.05; Low.HC -= 0.05; Low.HR -= 0.05;
	TestFalse(TEXT("a neighbour 5 cm lower: built again"), Ok({ Low }));
	FOsdsSeamEnd Far = End;
	Far.P.Y += 60.0;
	TestFalse(TEXT("roads that miss each other: built again"), Ok({ Far }));
	Made.Contracts = { Far };
	TestTrue(TEXT("unless it was built to that very neighbour"), Ok({ Far }));
	Made.Contracts.Reset();
	TestFalse(TEXT("a photograph it was built without"), Ok({}, true, false));
	TestFalse(TEXT("a sharp photograph it was built without"), Ok({}, false, true));
	Made.bPhoto = true;
	Made.SharpPx = 1024;
	TestTrue(TEXT("built with both"), Ok({}, true, true));
	TestTrue(TEXT("a photograph that was thrown away since changes nothing"), Ok({}, false, false));
	Made.bPartial = true;
	TestFalse(TEXT("a provider did not answer three days ago: asked again"), Ok({}, true, true));
	Made.bPartial = false;
	Made.Utc = Now - FTimespan::FromDays(31.0);
	TestFalse(TEXT("older than the map data"), Ok({}, true, true));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSavedTilesNamesTest, "OSDS.World.SavedTiles.NamesHashByText", OsdsSavedTilesTest::Flags)
bool FOsdsSavedTilesNamesTest::RunTest(const FString& Parameters)
{
	// GetTypeHash(FName) hangs on the order names were first used in, which differs from one start of the game to the next.
	// These numbers were worked out once and must be the same in every start, on every PC.
	const FName Residential(TEXT("residential")), Primary(TEXT("primary"));
	TestEqual(TEXT("by its text"), OsdsCellContext::NameHash(Residential), GetTypeHash(FString(TEXT("Residential"))));
	TestTrue(TEXT("two names, two numbers"), OsdsCellContext::NameHash(Residential) != OsdsCellContext::NameHash(Primary));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSavedTilesTownTest, "OSDS.World.SavedTiles.OneSizeForATown", OsdsSavedTilesTest::Flags)
bool FOsdsSavedTilesTownTest::RunTest(const FString& Parameters)
{
	// Drives from two ends of a street use the same files, and no drive's scale is off by more than a long drive's is.
	double Worst = 0.0;
	int32 Sizes = 0;
	double Last = 0.0;
	for (double Lat = 18.0; Lat <= 71.0; Lat += 0.001)
	{
		const double Own = OsdsGeo::TileSizeMetres(Lat), Shared = OsdsGeo::DriveTileSizeMetres(Lat);
		Worst = FMath::Max(Worst, FMath::Abs(Shared / Own - 1.0));
		Sizes += Shared != Last ? 1 : 0;
		Last = Shared;
	}
	AddInfo(FString::Printf(TEXT("SAVED tile size: at most %.3f %% off, %d sizes from 18 to 71 degrees north"), Worst * 100.0, Sizes));
	TestTrue(TEXT("at most 0.1 % off the scale at the start"), Worst < 0.001);
	TestEqual(TEXT("Ocean Drive's two ends share it"), OsdsGeo::DriveTileSizeMetres(25.7690), OsdsGeo::DriveTileSizeMetres(25.7870));
	double From = FPlatformTime::Seconds();
	const FString Look = OsdsSavedTiles::Look();
	const double First = (FPlatformTime::Seconds() - From) * 1000.0;
	From = FPlatformTime::Seconds();
	for (int32 i = 0; i < 20; ++i) OsdsSavedTiles::Look();
	const double Each = (FPlatformTime::Seconds() - From) * 50.0;
	From = FPlatformTime::Seconds();
	OsdsSavedTiles::CodeStamp();
	AddInfo(FString::Printf(TEXT("SAVED look (%s): first %.2f ms, then %.2f ms each, on the game thread; code stamp %.1f ms, once, on a worker"), *Look, First, Each, (FPlatformTime::Seconds() - From) * 1000.0));
	return true;
}

namespace OsdsSavedTilesTest
{
	/** One visit through the streamer itself, no network: the tiles round the start, then the heights the game answers with. */
	struct FVisit
	{
		double Seconds = 0.0;
		FCounts Before, After;
		TArray<double> Heights;
		bool bReady = false;
	};
	FVisit Visit(const FForTest& Saving, double Lon, double Lat)
	{
		FVisit Out;
		Out.Before = Counts();
		UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("OsdsSavedTilesTest"));
		FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
		Context.SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		World->GetWorldSettings()->NotifyBeginPlay();
		AOsdsWorldStreamer* Streamer = World->SpawnActor<AOsdsWorldStreamer>();
		Streamer->bUseHelper = false;
		const double From = FPlatformTime::Seconds();
		Streamer->StartAt(Lon, Lat, TEXT("saved tiles"));
		const FVector Start = Streamer->GetFrame().LonLatToWorldCm(Lon, Lat);
		while (!Streamer->AreTilesReadyAround(Start, 1) && FPlatformTime::Seconds() - From < 240.0)
		{
			Streamer->TickStreaming(0.016f);
			FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
			FPlatformProcess::Sleep(0.005f);
		}
		Out.Seconds = FPlatformTime::Seconds() - From;
		Out.bReady = Streamer->AreTilesReadyAround(Start, 1);
		FRandomStream Dice(45);
		for (int32 i = 0; i < 6000; ++i)
		{
			double Z = -1e9;
			Streamer->SurfaceHeightAt(Start + FVector(Dice.FRandRange(-50000.0, 50000.0), Dice.FRandRange(-50000.0, 50000.0), 0.0), Z);
			Out.Heights.Add(Z);
		}
		Streamer->Destroy();
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
		Saving.WaitForWrites();
		Out.After = Counts();
		return Out;
	}
}

// The way the game goes: a first visit builds and saves, the second reads, and it is the same ground under the wheels.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSavedTilesVisitTest, "OSDS.World.SavedTiles.SecondVisit", OsdsSavedTilesTest::Flags)
bool FOsdsSavedTilesVisitTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSavedTilesTest;
	const FString Where = Dir() / TEXT("visit");
	IFileManager::Get().DeleteDirectory(*Where, false, true);
	{
		const FForTest Saving(Where);
		const double Lon = UOsdsWorldSubsystem::BundledLon, Lat = UOsdsWorldSubsystem::BundledLat;
		const FVisit First = Visit(Saving, Lon, Lat);
		const FVisit Second = Visit(Saving, Lon, Lat);
		// Another start in the same town, one tile to the north: other tiles first, other neighbours.
		double OtherLon = 0.0, OtherLat = 0.0;
		const FVector2d At = OsdsGeo::LonLatToTile(Lon, Lat);
		OsdsGeo::TileToLonLat(At + FVector2d(0.0, -1.0), OtherLon, OtherLat);
		const FVisit Third = Visit(Saving, OtherLon, OtherLat);
		const FVisit* All[] = { &First, &Second, &Third };
		const TCHAR* Names[] = { TEXT("first visit"), TEXT("second visit"), TEXT("another start, one tile north") };
		for (int32 i = 0; i < 3; ++i)
		{
			const FVisit& V = *All[i];
			TestTrue(FString::Printf(TEXT("%s: nine tiles stand"), Names[i]), V.bReady);
			AddInfo(FString::Printf(TEXT("SAVED %s: nine tiles in %.1f s; %d read, %d there but built again, %d written"), Names[i], V.Seconds,
				V.After.Read - V.Before.Read, V.After.Refused - V.Before.Refused, V.After.Written - V.Before.Written));
		}
		TestEqual(TEXT("nothing to read at the first visit"), First.After.Read - First.Before.Read, 0);
		TestTrue(TEXT("and its tiles are saved"), First.After.Written - First.Before.Written >= 9);
		TestTrue(TEXT("the second reads all nine"), Second.After.Read - Second.Before.Read >= 9);
		TestEqual(TEXT("and builds none of them again"), Second.After.Refused - Second.Before.Refused, 0);
		int32 Off = 0, Road = 0;
		for (int32 i = 0; i < First.Heights.Num(); ++i)
		{
			Off += First.Heights[i] != Second.Heights[i];
			Road += First.Heights[i] > -1e8;
		}
		TestTrue(TEXT("the ground answers"), Road > 5000);
		TestEqual(FString::Printf(TEXT("heights that differ at the second visit, of %d"), Road), Off, 0);
		// Six of its nine tiles were made for the first start.
		TestTrue(TEXT("a start nearby reads what the first one made"), Third.After.Read - Third.Before.Read >= 6);
	}
	IFileManager::Get().DeleteDirectory(*Where, false, true);
	return true;
}

#endif

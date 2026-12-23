// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "HAL/IConsoleManager.h"
#include "Knowledge/OsdsPlaceGraph.h"
#include "Knowledge/OsdsSense.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "World/OsdsLots.h"
#include "World/OsdsMaterialLayer.h"
#include "World/OsdsStreetProps.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsThin.h"
#include "World/OsdsTileDetail.h"
#include "World/OsdsWallMix.h"
#include "Hash/CityHash.h"

/** World Sense in the game (ADR 0013). The lots, laws and nets themselves are tested without Unreal: lab/sense/cpp/sense_test.cpp. */
namespace OsdsSenseTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter;
	constexpr double SideM = 500.0;

	void AddBuilding(FOsdsTileData& Data, double X0, double Y0, double X1, double Y1, double HeightM, const TCHAR* Use)
	{
		FOsdsBuildingRow& Row = Data.Buildings.AddDefaulted_GetRef();
		Row.Ring = { FVector2d(X0, Y0) / SideM, FVector2d(X1, Y0) / SideM, FVector2d(X1, Y1) / SideM, FVector2d(X0, Y1) / SideM };
		Row.Centre = FVector2d(X0 + X1, Y0 + Y1) * 0.5 / SideM;
		Row.HeightM = HeightM;
		Row.Use = Use;
		Data.BuildingCentres.Add(Row.Ring[0]);
		Data.BuildingFootprints.Add(Row.Ring);
	}

	/** Four streets of homes on lots 20 m wide, north of Austin, Texas: far from a dense core. */
	FOsdsTileData Suburb()
	{
		FOsdsTileData Data;
		Data.Id = FIntPoint(14981, 26930);
		Data.Grid = 4;
		Data.Heights.Init(180.0f, 25);
		for (const double Y : { 62.0, 187.0, 312.0, 437.0 })
		{
			FOsdsRoadRow& Street = Data.Roads.AddDefaulted_GetRef();
			Street.Class = TEXT("tertiary"); Street.Name = FString::Printf(TEXT("Test Street %d"), static_cast<int32>(Y)); Street.WidthM = 9.0;
			Street.Points = { { 0.0, Y / SideM }, { 1.0, Y / SideM } };
			for (int32 k = 0; k < 24; ++k)
			{
				const double X0 = 12.0 + 20.0 * k;
				AddBuilding(Data, X0, Y - 26.0, X0 + 13.0, Y - 16.0, 6.0, TEXT("house"));
				AddBuilding(Data, X0, Y + 16.0, X0 + 13.0, Y + 26.0, 6.0, TEXT("house"));
			}
		}
		return Data;
	}

	/**
	 * The same homes with what the net and the wall law are asked about: small untagged buildings behind them, and towers that name no wall.
	 * A tower's guessed wall is a draw on the tile and its place in the list, and the older rules give flats here siding from 0.65 to 0.95. The
	 * first row draws none; the second row's fourth and sixth (0.66 and 0.77) do. It stands over 300 m from the small buildings: they stay out of town.
	 */
	FOsdsTileData Mixed(bool bTowers, int32& FirstShed, int32& FirstTower)
	{
		FOsdsTileData Data = Suburb();
		FirstShed = Data.Buildings.Num();
		for (int32 k = 0; k < 24; ++k) AddBuilding(Data, 14.0 + 20.0 * k, 24.0, 19.0 + 20.0 * k, 29.0, 0.0, TEXT(""));
		FirstTower = Data.Buildings.Num();
		for (int32 k = 0; bTowers && k < 12; ++k) AddBuilding(Data, 14.0 + 40.0 * k, 240.0, 30.0 + 40.0 * k, 256.0, 25.0, TEXT("apartments")); // over the law's 23 m
		for (int32 k = 0; bTowers && k < 12; ++k) AddBuilding(Data, 14.0 + 40.0 * k, 365.0, 30.0 + 40.0 * k, 381.0, 25.0, TEXT("apartments"));
		if (bTowers) Data.Buildings.Last().WallMaterial = TEXT("wood"); // the map says so: the law must leave it
		return Data;
	}

	/** The switch at a value for the length of a test. */
	struct FSwitch
	{
		IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.World.Sense"));
		int32 Was = Var ? Var->GetInt() : 0;
		~FSwitch() { if (Var) Var->Set(Was, ECVF_SetByCode); }
		TSharedRef<FOsdsTileBuild> Build(const FOsdsTileData& Data, int32 Bits) const
		{
			Var->Set(Bits, ECVF_SetByCode);
			return OsdsTileBuilder::Build(Data, SideM);
		}
	};

	bool SameMesh(const FOsdsMeshData& A, const FOsdsMeshData& B)
	{
		return A.Positions == B.Positions && A.Indices == B.Indices && A.Normals == B.Normals && A.Colors == B.Colors && A.UV0 == B.UV0 && A.UV1 == B.UV1;
	}

	/** One number for everything the switch could touch, to hold beside another build of this same tile. */
	uint64 Hash(const FOsdsTileBuild& B)
	{
		uint64 H = 0;
		auto Bytes = [&H](const void* Data, int64 Num) { if (Num > 0) H = CityHash64WithSeed(static_cast<const char*>(Data), static_cast<uint32>(Num), H); };
		auto All = [&Bytes](const auto& Array) { const int32 Num = Array.Num(); Bytes(&Num, sizeof(Num)); Bytes(Array.GetData(), static_cast<int64>(Num) * Array.GetTypeSize()); };
		for (const FOsdsMeshData& M : B.Layers) { All(M.Positions); All(M.Normals); All(M.Colors); All(M.UV0); All(M.UV1); All(M.Indices); }
		for (const FOsdsPropInstance& I : B.PropInstances) { Bytes(&I.Entry, sizeof(I.Entry)); Bytes(&I.LocationCm, sizeof(I.LocationCm)); }
		for (const FOsdsStreetPiece& Q : B.StreetPieces) { Bytes(&Q.P, sizeof(Q.P)); Bytes(&Q.RadiusM, sizeof(Q.RadiusM)); const FString K = Q.Kind.ToString(); Bytes(*K, K.Len() * sizeof(TCHAR)); }
		for (const FOsdsOpenOutline& D : B.Drives) { Bytes(&D.Building, sizeof(D.Building)); Bytes(&D.C, sizeof(D.C)); Bytes(&D.LengthM, sizeof(D.LengthM)); Bytes(&D.WidthM, sizeof(D.WidthM)); }
		return H;
	}

	/** The highest vertex over a footprint, and the wall codes on it (UV1 of its wall faces: the material and its row in the Material layer, OsdsMaterialLayer::Code). */
	void Look(const FOsdsTileBuild& B, const FOsdsBuildingRow& Row, double& TopM, TSet<int32>& Walls)
	{
		TopM = -1e9;
		Walls.Reset();
		const FBox2d Box(Row.Ring);
		const FOsdsMeshData& M = B.Layer(EOsdsTileLayer::Building);
		for (int32 v = 0; v < M.Positions.Num(); ++v)
		{
			const FVector2d P = FVector2d(M.Positions[v].X, M.Positions[v].Y) / (100.0 * SideM);
			if (!Box.ExpandBy(0.1 / SideM).IsInside(P)) continue;
			TopM = FMath::Max(TopM, static_cast<double>(M.Positions[v].Z) * 0.01);
			const float K = M.UV1[v].X;
			if (K >= OsdsSurfaceKind::Wall && K < OsdsSurfaceKind::Wall + 1.f) Walls.Add(FMath::FloorToInt32(M.UV1[v].Y));
		}
	}
	/** Whether one of a building's wall codes is this material (OsdsWallMaterial), whatever its row. */
	bool Wears(const TSet<int32>& Walls, int32 Material)
	{
		for (const int32 Code : Walls) if (OsdsMaterialLayer::CoarseOf(Code) == Material) return true;
		return false;
	}
	int32 Count(const FOsdsTileBuild& B, const TCHAR* Kind)
	{
		int32 N = 0;
		for (const FOsdsStreetPiece& Q : B.StreetPieces) N += Q.Kind == Kind;
		return N;
	}
	bool SameDrives(const FOsdsTileBuild& A, const FOsdsTileBuild& B)
	{
		if (A.Drives.Num() != B.Drives.Num()) return false;
		for (int32 i = 0; i < A.Drives.Num(); ++i)
		{
			if (A.Drives[i].Building != B.Drives[i].Building || A.Drives[i].C != B.Drives[i].C || A.Drives[i].LengthM != B.Drives[i].LengthM || A.Drives[i].WidthM != B.Drives[i].WidthM) return false;
		}
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSensePackTest, "OSDS.Sense.PackLoads", OsdsSenseTest::Flags)
bool FOsdsSensePackTest::RunTest(const FString& Parameters)
{
	const OsdsSenseCore::Pack* Pack = OsdsSense::Book();
	if (!TestNotNull(TEXT("the shipped book is read"), Pack)) return false;
	TestTrue(TEXT("it has classes, words, members and scenes"), Pack->Classes.size() > 50 && Pack->Words.size() > 50 && !Pack->Members.empty() && !Pack->Scenes.empty());
	for (const OsdsSenseCore::FenceKind& K : OsdsSenseCore::FenceKinds) TestTrue(TEXT("the fences the game draws are classes"), Pack->FindClass(K.Class) >= 0);
	// A place's state, from the wall mix's own map, has its own shares in the book: none falls to the bare base row.
	const struct { double Lat, Lon; const char* Fact; } Places[] = { { 39.74, -104.99, "area:CO" }, { 61.2, -149.9, "area:AK" }, { 32.75, -117.13, "area:C1S" }, { 37.76, -122.48, "area:C1N" }, { 36.74, -119.79, "area:C2N" },
		{ 31.76, -106.45, "area:TXW" }, { 35.08, -106.65, "area:NM" }, { 37.54, -77.44, "area:VA" }, { 40.76, -111.89, "area:UT" }, { 33.45, -112.07, "area:AZ" }, { 41.88, -87.7, "area:IL" }, { 25.8, -80.25, "area:FL" } };
	for (const auto& At : Places)
	{
		const std::string Got = OsdsSenseCore::AreaFact(TCHAR_TO_UTF8(*OsdsWallMix::AreaAt(At.Lat, At.Lon)), At.Lat, At.Lon);
		TestTrue(FString::Printf(TEXT("%.2f, %.2f is %s (%s)"), At.Lat, At.Lon, UTF8_TO_TCHAR(At.Fact), UTF8_TO_TCHAR(Got.c_str())), Got == At.Fact);
		OsdsSenseCore::Facts F;
		F.Add(Got, 1.0);
		TestTrue(TEXT("and the book knows it"), OsdsSenseCore::PlaceFact(Pack->Asks[static_cast<size_t>(Pack->AskAt.at("home.back_fence"))], F) == Got);
	}
	for (const OsdsSenseCore::MemberRow& M : Pack->Members)
	{
		if (M.Draw.rfind("model:", 0) != 0) continue;
		const FString Kind(UTF8_TO_TCHAR(M.Draw.c_str() + 6));
		if (OsdsStreetProps::EntryFor(Kind, 0u) == INDEX_NONE) AddInfo(FString::Printf(TEXT("%s has no model in this build: it is left out"), *Kind));
	}
	OsdsSenseCore::Pack Broken;
	std::string Why;
	const std::string Text = "SENSE\t9\nEND\t0\n";
	TestFalse(TEXT("another version is refused"), OsdsSenseCore::LoadPack(Text.data(), Text.size(), Broken, Why));
	TestFalse(TEXT("with a reason"), Why.empty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSenseLotLawsTest, "OSDS.Sense.LotLaws", OsdsSenseTest::Flags)
bool FOsdsSenseLotLawsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSenseTest;
	using namespace OsdsTileDetail;
	const FSwitch Switch;
	if (!TestNotNull(TEXT("the switch"), Switch.Var) || !TestNotNull(TEXT("the book"), OsdsSense::Book())) return false;
	const FOsdsTileData Data = Suburb();
	const TSharedRef<FOsdsTileBuild> B = Switch.Build(Data, 3);
	const FContext Context{ Data, *B, SideM, 30.45, -97.7, [](const FVector2d&) { return false; }, [](const FVector2d&) { return false; }, [](const FVector2d&) { return false; } };
	const TSharedRef<const FGroundPlan> Plan = GroundPlan(Context);
	int32 Fences = 0, Things = 0, Bad = 0;
	for (const FOsdsStreetPiece& Q : B->StreetPieces)
	{
		const bool bFence = Q.Kind == TEXT("fence"), bThing = Q.Kind == TEXT("shed") || Q.Kind == TEXT("condenser") || (Q.Kind.ToString().StartsWith(TEXT("yard_")) && !Q.bMapped);
		if (!bFence && !bThing) continue;
		Fences += bFence; Things += bThing;
		TestTrue(TEXT("marked as a guess"), Q.bGuessed);
		// A panel may end at a wall; its middle, and a thing's, stand on open ground.
		if (Plan->MayStand(Q.P, 0.0)) continue;
		++Bad;
		AddError(FString::Printf(TEXT("%s at (%.1f, %.1f) m stands on ground that is not its own"), *Q.Kind.ToString(), Q.P.X, Q.P.Y));
	}
	AddInfo(FString::Printf(TEXT("%d homes, %d fence panels near a road, %d things"), B->HomeBuildings.Num(), Fences, Things));
	TestTrue(TEXT("homes, and things behind them"), B->HomeBuildings.Num() > 100 && Things > 20);
	TestEqual(TEXT("nothing in a wall, a road or a drive"), Bad, 0);
	TestTrue(TEXT("fences stand"), B->GuessedFences.Num() > 50);
	// The core counts a tile's triangles before they are drawn. Without things, what the switch adds is the fences.
	const OsdsSenseCore::Pack& Pack = *OsdsSense::Book();
	const TSharedRef<FOsdsTileBuild> Off = Switch.Build(Data, 0), Only = Switch.Build(Data, 1);
	auto Tris = [](const FOsdsTileBuild& T) { return (T.Layer(EOsdsTileLayer::Props).Indices.Num() + T.Thin.Indices.Num()) / 3; };
	const int32 Drawn = Tris(*Only) - Tris(*Off);
	AddInfo(FString::Printf(TEXT("%d fence pieces, %d triangles"), Only->GuessedFences.Num(), Drawn));
	TestTrue(TEXT("fences within the tile's triangle limit"), Drawn > 0 && Drawn <= static_cast<int32>(Pack.Of(OsdsSenseCore::Law::FenceTrisPerTile)));
	// A trunk in a fence or a shed steps clear of it.
	const OsdsLots::FTrunkRoom Room(*B);
	int32 Moved = 0;
	for (int32 i = 0; i < B->GuessedFences.Num(); i += 7)
	{
		FVector2d Trunk = (B->GuessedFences[i].Key + B->GuessedFences[i].Value) * 0.5;
		const int32 Way = Room.Clear(Trunk);
		TestTrue(TEXT("no trunk stays in a fence"), Way != 0);
		if (Way > 0) { ++Moved; TestEqual(TEXT("and it stands clear"), Room.Clear(Trunk), 0); }
	}
	TestTrue(TEXT("most find room"), Moved > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSenseSameTwiceTest, "OSDS.Sense.SameTwice", OsdsSenseTest::Flags)
bool FOsdsSenseSameTwiceTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSenseTest;
	const FSwitch Switch;
	if (!TestNotNull(TEXT("the switch"), Switch.Var)) return false;
	int32 Shed = 0, Tower = 0;
	const FOsdsTileData Data = Mixed(false, Shed, Tower);
	const TSharedRef<FOsdsTileBuild> A = Switch.Build(Data, 15), B = Switch.Build(Data, 15);
	TestTrue(TEXT("fences and things are there to compare"), A->GuessedFences.Num() > 50 && Count(*A, TEXT("condenser")) > 10);
	TestTrue(TEXT("the same everything"), Hash(*A) == Hash(*B));
	TestTrue(TEXT("the same props"), SameMesh(A->Layer(EOsdsTileLayer::Props), B->Layer(EOsdsTileLayer::Props)));
	TestTrue(TEXT("the same buildings"), SameMesh(A->Layer(EOsdsTileLayer::Building), B->Layer(EOsdsTileLayer::Building)));
	bool bSame = A->PropInstances.Num() == B->PropInstances.Num();
	for (int32 i = 0; bSame && i < A->PropInstances.Num(); ++i) bSame = A->PropInstances[i].Entry == B->PropInstances[i].Entry && A->PropInstances[i].LocationCm == B->PropInstances[i].LocationCm;
	TestTrue(TEXT("the same models in the same places"), bSame);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSenseNetTest, "OSDS.Sense.NetMatches", OsdsSenseTest::Flags)
bool FOsdsSenseNetTest::RunTest(const FString& Parameters)
{
	// Made-up buildings with the answers of the program that trained the nets.
	const OsdsSenseCore::Pack* Pack = OsdsSense::Book();
	TArray<FString> Lines;
	if (!TestNotNull(TEXT("the book"), Pack)) return false;
	if (!FFileHelper::LoadFileToStringArray(Lines, *(FPaths::ProjectDir() / TEXT("lab/sense/golden/net.tsv"))))
	{
		// The editor runs from the source tree, where the file belongs; a packaged game has none.
		if (GIsEditor) AddError(TEXT("lab/sense/golden/net.tsv is missing"));
		else AddInfo(TEXT("no golden file here (a packaged game has none)"));
		return !GIsEditor;
	}
	TMap<FString, OsdsSenseCore::TileIn> Tiles;
	TArray<TArray<FString>> Asked;
	for (const FString& Line : Lines)
	{
		TArray<FString> F;
		Line.TrimEnd().ParseIntoArray(F, TEXT("\t"), false);
		if (F.Num() >= 3 && F[0] == TEXT("T")) Tiles.FindOrAdd(F[1]).Side = FCString::Atod(*F[2]);
		else if (F.Num() >= 5 && F[0] == TEXT("B"))
		{
			OsdsSenseCore::BuildingIn Building;
			Building.MinHeightM = FCString::Atod(*F[3]);
			TArray<FString> Points;
			F[4].ParseIntoArray(Points, TEXT(";"));
			for (const FString& P : Points)
			{
				FString Px, Py;
				if (P.Split(TEXT(","), &Px, &Py)) Building.Ring.push_back({ FCString::Atod(*Px), FCString::Atod(*Py) });
			}
			Tiles.FindOrAdd(F[1]).Buildings.push_back(Building);
		}
		else if (F.Num() >= 5 && (F[0] == TEXT("F") || F[0] == TEXT("P"))) Asked.Add(F);
	}
	for (TPair<FString, OsdsSenseCore::TileIn>& T : Tiles) OsdsSenseCore::Prepare(T.Value);
	double Worst = 0.0;
	int32 Rows = 0;
	for (const TArray<FString>& F : Asked)
	{
		const OsdsSenseCore::TileIn* T = Tiles.Find(F[1]);
		const int32 Row = FCString::Atoi(*F[2]);
		if (!T || Row < 0 || Row >= static_cast<int32>(T->Buildings.size())) { AddError(TEXT("a golden row names no building")); continue; }
		float In[13];
		OsdsSenseCore::Features(*T, Row, In);
		if (F[0] == TEXT("F")) for (int32 i = 0; i < 13 && 3 + i < F.Num(); ++i) Worst = FMath::Max(Worst, FMath::Abs(FCString::Atod(*F[3 + i]) - In[i]));
		else
		{
			double Raw[3] = {};
			if (!TestTrue(TEXT("the net answers"), OsdsSenseCore::NetRaw(*Pack, std::string(TCHAR_TO_UTF8(*F[3])), In, Raw))) return false;
			for (int32 i = 0; i < 3 && 4 + i < F.Num(); ++i) Worst = FMath::Max(Worst, FMath::Abs(FCString::Atod(*F[4 + i]) - Raw[i]));
		}
		++Rows;
	}
	AddInfo(FString::Printf(TEXT("%d rows, worst difference %.6f"), Rows, Worst));
	TestTrue(TEXT("the golden file has rows"), Rows > 0);
	TestTrue(TEXT("inputs and answers within 0.001"), Worst <= 1e-3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSenseWallLawTest, "OSDS.Sense.WallLaw", OsdsSenseTest::Flags)
bool FOsdsSenseWallLawTest::RunTest(const FString& Parameters)
{
	const OsdsSenseCore::Pack* Pack = OsdsSense::Book();
	if (!TestNotNull(TEXT("the book"), Pack)) return false;
	const FIntPoint Tile(14981, 26930);
	int32 Seen[7] = {};
	for (int32 k = 0; k < 60; ++k)
	{
		const double X = 0.05 + 0.014 * k;
		const TArray<FVector2d> Ring = { { X, 0.5 }, { X + 0.01, 0.5 }, { X + 0.01, 0.51 }, { X, 0.51 } };
		const int32 Tall = OsdsSense::WallByLaw(*Pack, OsdsWallMaterial::Siding, 60.0, Tile, 500.0, Ring);
		if (!TestTrue(TEXT("a tower gets no lap siding"), Tall == OsdsWallMaterial::Brick || Tall == OsdsWallMaterial::Render || Tall == OsdsWallMaterial::Concrete)) return false;
		++Seen[Tall];
		TestEqual(TEXT("the same tower, the same wall"), OsdsSense::WallByLaw(*Pack, OsdsWallMaterial::Siding, 60.0, Tile, 500.0, Ring), Tall);
		TestEqual(TEXT("a house keeps its siding"), OsdsSense::WallByLaw(*Pack, OsdsWallMaterial::Siding, 8.0, Tile, 500.0, Ring), OsdsWallMaterial::Siding);
		TestEqual(TEXT("a brick tower its brick"), OsdsSense::WallByLaw(*Pack, OsdsWallMaterial::Brick, 60.0, Tile, 500.0, Ring), OsdsWallMaterial::Brick);
	}
	TestTrue(TEXT("each of the three is drawn"), Seen[OsdsWallMaterial::Brick] && Seen[OsdsWallMaterial::Render] && Seen[OsdsWallMaterial::Concrete]);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSenseOffTest, "OSDS.Sense.OffIsOld", OsdsSenseTest::Flags)
bool FOsdsSenseOffTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSenseTest;
	const FSwitch Switch;
	if (!TestNotNull(TEXT("the switch"), Switch.Var)) return false;
	const FOsdsTileData Data = Suburb();
	const TSharedRef<FOsdsTileBuild> Off = Switch.Build(Data, 0), Lots = Switch.Build(Data, 1), All = Switch.Build(Data, 7);
	// To hold beside a build of the commit before World Sense, on this same tile: the hash covers all layers, models, pieces and drives.
	AddInfo(FString::Printf(TEXT("switch 0: hash %016llx"), Hash(*Off)));
	AddInfo(FString::Printf(TEXT("switch 0: %d building triangles, %d props triangles, %d models, %d drives, %d street pieces"), Off->Layer(EOsdsTileLayer::Building).Indices.Num() / 3,
		Off->Layer(EOsdsTileLayer::Props).Indices.Num() / 3, Off->PropInstances.Num(), Off->Drives.Num(), Off->StreetPieces.Num()));
	TestEqual(TEXT("off: no fence"), Count(*Off, TEXT("fence")), 0);
	TestEqual(TEXT("off: no outdoor unit"), Count(*Off, TEXT("condenser")), 0);
	TestTrue(TEXT("no switch moves a drive"), Off->Drives.Num() > 50 && SameDrives(*Off, *Lots) && SameDrives(*Off, *All));
	TestTrue(TEXT("lots and things leave the buildings alone"), SameMesh(Off->Layer(EOsdsTileLayer::Building), Lots->Layer(EOsdsTileLayer::Building)) && SameMesh(Off->Layer(EOsdsTileLayer::Building), All->Layer(EOsdsTileLayer::Building)));
	const int32 Before = Off->Layer(EOsdsTileLayer::Props).Indices.Num() / 3, After = Lots->Layer(EOsdsTileLayer::Props).Indices.Num() / 3;
	AddInfo(FString::Printf(TEXT("the fences: %d triangles"), After - Before));
	TestTrue(TEXT("on: fences stand"), After > Before + 500);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSenseWiringTest, "OSDS.Sense.WallsAndNetsWired", OsdsSenseTest::Flags)
bool FOsdsSenseWiringTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSenseTest;
	const FSwitch Switch;
	if (!TestNotNull(TEXT("the switch"), Switch.Var)) return false;
	int32 FirstShed = 0, FirstTower = 0;
	const FOsdsTileData Data = Mixed(true, FirstShed, FirstTower);
	// The older wall rules guess siding for one flat in three here; the surveys' mix, on in the game, has next to none so tall.
	TGuardValue<bool> OldWalls(OsdsWallMix::bEnabled, false);
	const TSharedRef<FOsdsTileBuild> Off = Switch.Build(Data, 0), Walls = Switch.Build(Data, 4), Nets = Switch.Build(Data, 8);
	// Bit 8: some small building behind a home is no home any more, or stands lower.
	int32 Changed = 0;
	for (int32 b = FirstShed; b < FirstTower; ++b)
	{
		double Was = 0.0, Is = 0.0;
		TSet<int32> W;
		Look(*Off, Data.Buildings[b], Was, W);
		Look(*Nets, Data.Buildings[b], Is, W);
		Changed += Off->HomeBuildings.Contains(b) != Nets->HomeBuildings.Contains(b) || FMath::Abs(Was - Is) > 0.05;
	}
	AddInfo(FString::Printf(TEXT("the net changed %d of %d small buildings"), Changed, FirstTower - FirstShed));
	TestTrue(TEXT("bit 8 reaches the buildings"), Changed > 0);
	// Bit 4: no guessed lap siding on a tower; the last tower's wall is mapped as wood and stays as it was.
	int32 Sided = 0;
	for (int32 b = FirstTower; b < Data.Buildings.Num(); ++b)
	{
		double T = 0.0;
		TSet<int32> Was, Is;
		Look(*Off, Data.Buildings[b], T, Was);
		Look(*Walls, Data.Buildings[b], T, Is);
		TestTrue(TEXT("a tower has walls"), Was.Num() > 0 && Is.Num() > 0);
		if (b == Data.Buildings.Num() - 1) { TestTrue(TEXT("a mapped wall stays"), Was.Num() == Is.Num() && Was.Includes(Is)); continue; }
		Sided += Wears(Was, OsdsWallMaterial::Siding);
		TestFalse(TEXT("no guessed siding on a tower"), Wears(Is, OsdsWallMaterial::Siding));
	}
	AddInfo(FString::Printf(TEXT("%d of the towers wore siding without the law"), Sided));
	TestTrue(TEXT("bit 4 had siding to overrule"), Sided > 0);
	return true;
}

#endif

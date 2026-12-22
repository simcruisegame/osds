// Copyright OSDS contributors. All Rights Reserved.

#include "Atlas/OsdsHostPause.h"
#include "Gameplay/OsdsLegal.h"
#include "Misc/AutomationTest.h"
#include "World/OsdsGeo.h"
#include "World/OsdsStatePhotos.h"

#if WITH_DEV_AUTOMATION_TESTS

// No network: the list is read, the answers are made up, and the hosts that are paused do not exist (.invalid).
namespace OsdsStatePhotosTests
{
	FIntPoint TileAt(double Lon, double Lat)
	{
		const FVector2d T = OsdsGeo::LonLatToTile(Lon, Lat);
		return FIntPoint(FMath::FloorToInt(T.X), FMath::FloorToInt(T.Y));
	}

	TArray<FString> ChosenAt(double Lon, double Lat)
	{
		TArray<FString> Out;
		for (const int32 i : OsdsStatePhotos::Choose(OsdsStatePhotos::All(), TileAt(Lon, Lat))) Out.Add(OsdsStatePhotos::All()[i].Id);
		return Out;
	}

	/** Summer ground: green with texture, a grey road across it. Tint changes the green. */
	TArray<FColor> Ground(int32 Size, const FColor& Tint)
	{
		TArray<FColor> Out;
		Out.SetNumUninitialized(Size * Size);
		for (int32 y = 0; y < Size; ++y)
		{
			for (int32 x = 0; x < Size; ++x)
			{
				const int32 Grain = ((x * 7 + y * 13) % 17) - 8;
				const bool bRoad = y * 32 / Size == 16;
				auto Add = [Grain](uint8 V) { return static_cast<uint8>(FMath::Clamp(V + Grain, 0, 255)); };
				const FColor C = bRoad ? FColor(120, 118, 116) : Tint;
				Out[y * Size + x] = FColor(Add(C.R), Add(C.G), Add(C.B), 255);
			}
		}
		return Out;
	}

	void Cover(TArray<FColor>& Picture, double Share, const FColor& With)
	{
		for (int32 i = 0; i < static_cast<int32>(Picture.Num() * Share); ++i) Picture[i] = With;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStatePhotosChoiceTest, "OSDS.World.StatePhotos.Choice",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)
bool FOsdsStatePhotosChoiceTest::RunTest(const FString&)
{
	using namespace OsdsStatePhotos;
	using namespace OsdsStatePhotosTests;
	const TArray<FSource>& Sources = All();
	TestTrue(TEXT("the list is read"), Sources.Num() > 50);
	if (Sources.IsEmpty()) return false;
	TestEqual(TEXT("Indiana is its first row"), Sources[0].Id, FString(TEXT("in_current")));

	const TArray<FString> Indianapolis = ChosenAt(-86.158, 39.768), Annapolis = ChosenAt(-76.612, 39.290), Austin = ChosenAt(-97.743, 30.267), Boston = ChosenAt(-71.060, 42.358);
	TestTrue(TEXT("Indianapolis has only Indiana's"), Indianapolis.Num() == 1 && Indianapolis[0] == TEXT("in_current"));
	TestTrue(TEXT("Maryland: the 3 inch one, then the 6 inch one"), Annapolis.Find(TEXT("md_3in")) != INDEX_NONE && Annapolis.Find(TEXT("md_3in")) < Annapolis.Find(TEXT("md_6in")));
	TestTrue(TEXT("Austin: the newest of the same sharpness first"), Austin.Num() >= 2 && Austin[0] == TEXT("tx_caparea_brazos_kerr_2021") && Austin.Last() == TEXT("tx_caparea_2019"));
	TestTrue(TEXT("Boston: 2025 before 2023"), Boston.Num() == 2 && Boston[0] == TEXT("ma_2025"));
	TestEqual(TEXT("Denver's middle has none"), ChosenAt(-104.990, 39.739).Num(), 0);
	TestEqual(TEXT("a source that is off is never asked"), ChosenAt(-82.600, 27.350).Num(), 0);

	// The whole tile must lie in the area.
	FSource Small = Sources[0];
	const FIntPoint Tile = TileAt(-86.158, 39.768);
	OsdsGeo::TileToLonLat(FVector2d(Tile.X, Tile.Y), Small.West, Small.North);
	OsdsGeo::TileToLonLat(FVector2d(Tile.X + 1, Tile.Y + 1), Small.East, Small.South);
	TestEqual(TEXT("just the tile"), Choose({ Small }, Tile).Num(), 1);
	Small.East -= 1e-4;
	TestEqual(TEXT("a strip too little"), Choose({ Small }, Tile).Num(), 0);

	// The picture's size follows the source's pixels, never past what an 8 GB card holds.
	FSource S = Sources[0];
	for (const TPair<double, int32>& Want : TArray<TPair<double, int32>>{ { 30.0, 2048 }, { 22.6, 2048 }, { 15.0, 4096 }, { 7.5, 4096 }, { 3.8, 4096 } })
	{
		S.Cm = Want.Key;
		TestEqual(FString::Printf(TEXT("%.1f cm"), Want.Key), PictureSize(S, Tile), Want.Value);
	}

	// Every row in use gives whole requests within its server's limit.
	for (const FSource& Row : Sources)
	{
		const FIntPoint Middle = TileAt((Row.West + Row.East) / 2, (Row.South + Row.North) / 2);
		const int32 Size = PictureSize(Row, Middle);
		const TArray<FPart> Parts = Plan(Row, Middle, Size);
		int64 Pixels = 0;
		bool bFilled = true, bFits = true;
		for (const FPart& P : Parts)
		{
			Pixels += static_cast<int64>(P.Size) * P.Size;
			bFilled &= !P.Url.Contains(TEXT("{")) && P.Url.StartsWith(TEXT("https://"));
			bFits &= Row.Access == EAccess::Tiles || (P.Size <= Row.MaxWidth && P.Size <= Row.MaxHeight);
		}
		const bool bHelper = Row.Access == EAccess::Cog || Row.Access == EAccess::Zip;
		TestTrue(FString::Printf(TEXT("%s: the requests cover the tile"), *Row.Id), Pixels == (bHelper ? 0 : static_cast<int64>(Size) * Size) && bFilled && bFits);
	}
	const TArray<FPart> One = Plan(Sources[0], FIntPoint(32768, 32768), 4096);
	TestTrue(TEXT("one request for Indiana, the right square"), One.Num() == 1 && One[0].Url.Contains(TEXT("bbox=0.000,-611.496,611.496,0.000&")) && One[0].Url.Contains(TEXT("size=4096,4096")));

	// The names of kept pictures.
	FSource Newer = Sources[0];
	++Newer.Year;
	const FString Name = CacheName(Sources[0], Tile, 4096);
	TestEqual(TEXT("a name"), Name, FString::Printf(TEXT("photo-in_current-%d-4096-%d-%d.jpg"), Sources[0].Year, Tile.X, Tile.Y));
	TestNotEqual(TEXT("another year"), CacheName(Newer, Tile, 4096), Name);
	TestNotEqual(TEXT("another source"), CacheName(Sources[1], Tile, 4096), Name);
	TestNotEqual(TEXT("another size"), CacheName(Sources[0], Tile, 2048), Name);
	TestFalse(TEXT("never NAIP's"), Name.StartsWith(TEXT("naip")));

	// A list with a fault is not used at all.
	TArray<FSource> Out;
	FString Error;
	TestFalse(TEXT("a row without a credit"), Parse(TEXT("{\"sources\":[{\"id\":\"a\",\"place\":\"b\",\"access\":\"xyz\",\"endpoint\":\"https://x.invalid\",\"years\":\"1\"}]}"), Out, Error));
	TestTrue(TEXT("says which"), Error.Contains(TEXT("credit")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStatePhotosFallbackTest, "OSDS.World.StatePhotos.Fallback",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)
bool FOsdsStatePhotosFallbackTest::RunTest(const FString&)
{
	using namespace OsdsStatePhotos;
	using namespace OsdsStatePhotosTests;
	const FString Run = FGuid::NewGuid().ToString(EGuidFormats::Digits).ToLower();
	TArray<FSource> S;
	S.SetNum(3);
	for (int32 i = 0; i < 3; ++i)
	{
		S[i].Id = FString::Printf(TEXT("s%d"), i);
		S[i].Endpoint = FString::Printf(TEXT("https://photos%d-%s.invalid/a"), i, *Run); // new hosts each time: a rest lasts five minutes
		OsdsHostPause::Forget(S[i].Endpoint);
	}
	TArray<FString> Asked;
	TMap<FString, EGot> Answers = { { TEXT("s0"), EGot::Missing }, { TEXT("s1"), EGot::Good }, { TEXT("s2"), EGot::Good } };
	auto Ask = [&](const FSource& Source) { Asked.Add(Source.Id); return Answers[Source.Id]; };
	bool bAgain = true;
	TestEqual(TEXT("the next source when the first has nothing"), FirstGood(S, { 0, 1, 2 }, Ask, bAgain), 1);
	TestEqual(TEXT("and no more questions"), Asked.Num(), 2);

	Answers[TEXT("s1")] = Answers[TEXT("s2")] = EGot::Missing;
	TestTrue(TEXT("none: NAIP stays, for good"), FirstGood(S, { 0, 1, 2 }, Ask, bAgain) == INDEX_NONE && !bAgain);
	Answers[TEXT("s1")] = EGot::Failed;
	TestTrue(TEXT("one that failed is tried again later"), FirstGood(S, { 0, 1, 2 }, Ask, bAgain) == INDEX_NONE && bAgain);

	// A host that said "slow down" is not asked; the next one is.
	Answers[TEXT("s2")] = EGot::Good;
	OsdsHostPause::Heard(S[0].Endpoint, 429, TEXT("100"), {});
	Asked.Reset();
	TestEqual(TEXT("past the refused host"), FirstGood(S, { 0, 1, 2 }, Ask, bAgain), 2);
	TestFalse(TEXT("which was not asked"), Asked.Contains(TEXT("s0")));
	OsdsHostPause::Forget(S[0].Endpoint);

	// Three failures in a row: the host rests.
	for (int32 i = 0; i < 2; ++i) Heard(S[1], EGot::Failed);
	TestTrue(TEXT("twice is bad luck"), MayAsk(S[1]));
	Heard(S[1], EGot::Failed);
	TestFalse(TEXT("three times is a rest"), MayAsk(S[1]));

	// What an answer means.
	TArray<uint8> Jpeg, Text;
	Jpeg.Init(7, 200);
	Jpeg[0] = 0xFF; Jpeg[1] = 0xD8;
	Text.Init('{', 200);
	TestTrue(TEXT("a picture"), Classify(S[0], 200, Jpeg, false, false) == EGot::Good);
	TestTrue(TEXT("an error with code 200"), Classify(S[0], 200, Text, false, false) == EGot::Failed);
	TestTrue(TEXT("refused"), Classify(S[0], 200, Text, true, false) == EGot::Refused);
	TestTrue(TEXT("not there"), Classify(S[0], 404, Text, false, false) == EGot::Missing);
	S[0].Access = EAccess::Tiles;
	TestTrue(TEXT("a tile service that sends us elsewhere has no tile"), Classify(S[0], 200, Jpeg, false, true) == EGot::Missing);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStatePhotosJudgeTest, "OSDS.World.StatePhotos.Judge",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)
bool FOsdsStatePhotosJudgeTest::RunTest(const FString&)
{
	using namespace OsdsStatePhotos;
	using namespace OsdsStatePhotosTests;
	const FColor Summer(78, 104, 62), Spring(112, 116, 84), Winter(134, 118, 92), White(255, 255, 255), Black(0, 0, 0), CloudGrey(226, 228, 230);
	const TArray<FColor> Drawn = Ground(512, Summer);
	auto Is = [&](const TCHAR* What, const TArray<FColor>& Photo, EVerdict Want)
	{
		const EVerdict Got = Judge(Photo, 1024, Drawn, 512, 0.8f);
		TestTrue(FString::Printf(TEXT("%s: %s"), What, LexToString(Got)), Got == Want);
	};
	Is(TEXT("a good one"), Ground(1024, Summer), EVerdict::Good);
	Is(TEXT("bare trees in spring"), Ground(1024, Spring), EVerdict::Good);
	Is(TEXT("winter"), Ground(1024, Winter), EVerdict::Brown);
	TArray<FColor> P = Ground(1024, Summer);
	Cover(P, 1.0, White);
	Is(TEXT("all white"), P, EVerdict::Empty);
	Cover(P, 1.0, Black);
	Is(TEXT("all black"), P, EVerdict::Empty);
	Cover(P, 1.0, FColor(204, 204, 204));
	Is(TEXT("a flat grey"), P, EVerdict::Empty);
	P = Ground(1024, Summer);
	Cover(P, 0.05, Black);
	Is(TEXT("a black strip at the edge of the flight"), P, EVerdict::PartlyEmpty);
	P = Ground(1024, Summer);
	TArray<FColor> Sky = Ground(1024, CloudGrey);
	for (int32 i = 0; i < P.Num() / 5; ++i) P[i] = Sky[i];
	Is(TEXT("a cloud over a fifth"), P, EVerdict::Cloudy);
	TestTrue(TEXT("no picture at all"), Judge({}, 1024, Drawn, 512, 0.8f) == EVerdict::Empty);

	// What is white or dark in the drawn picture too is no fault.
	TArray<FColor> Roofs = Drawn;
	Cover(Roofs, 0.1, FColor(250, 250, 250));
	P = Ground(1024, Summer);
	Cover(P, 0.1, White);
	TestTrue(TEXT("white roofs"), Judge(P, 1024, Roofs, 512, 0.8f) == EVerdict::Good);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStatePhotosCreditsTest, "OSDS.World.StatePhotos.Credits",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsStatePhotosCreditsTest::RunTest(const FString&)
{
	using namespace OsdsStatePhotos;
	using namespace OsdsStatePhotosTests;
	FString Page;
	for (const SOsdsListMenu::FItem& Item : OsdsLegal::Items()) Page += Item.Detail + TEXT("\n");
	for (const FSource& S : All())
	{
		if (!S.Off.IsEmpty()) continue;
		TestTrue(FString::Printf(TEXT("%s: the page names the maker, the place and the licence"), *S.Id), Page.Contains(S.Credit) && Page.Contains(S.Place) && Page.Contains(S.Licence));
		const FString Beside = Note(S);
		TestTrue(FString::Printf(TEXT("%s: the note beside the pictures"), *S.Id), Beside.Contains(S.Credit) && Beside.Contains(S.LicenceUrl) && Beside.Contains(S.Notice));
	}
	return true;
}

#endif

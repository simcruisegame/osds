// Copyright OSDS contributors. All Rights Reserved.

#include "Atlas/OsdsAtlasClient.h"
#include "Atlas/OsdsHostPause.h"
#include "Gameplay/OsdsLegal.h"
#include "HAL/FileManager.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Live/OsdsNeuralDetail.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "World/OsdsGeo.h"
#include "World/OsdsStatePhotos.h"
#include "World/OsdsTracks.h"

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
	TestEqual(TEXT("Wichita: the newer Kansas flight first"), FString::Join(ChosenAt(-97.336, 37.687), TEXT(",")), FString(TEXT("ks_2024,ks_2021")));
	TestEqual(TEXT("Portland: the newer Oregon flight first"), FString::Join(ChosenAt(-122.6765, 45.523), TEXT(",")), FString(TEXT("or_2024,or_2022")));
	TestEqual(TEXT("Moscow, Idaho: \"public data\" is no licence"), ChosenAt(-117.0, 46.732).Num(), 0);
	TestEqual(TEXT("Denver's middle has none"), ChosenAt(-104.990, 39.739).Num(), 0);
	// A row that is off is never asked: not chosen anywhere in its area, and refused at the last gate before a request.
	int32 Off = 0, AskedOff = 0;
	for (int32 i = 0; i < Sources.Num(); ++i)
	{
		const FSource& Row = Sources[i];
		if (Row.Off.IsEmpty()) continue;
		++Off;
		for (const double U : { 0.1, 0.5, 0.9 }) for (const double V : { 0.1, 0.5, 0.9 })
		{
			TestFalse(FString::Printf(TEXT("%s is off and not chosen"), *Row.Id), Choose(Sources, TileAt(FMath::Lerp(Row.West, Row.East, U), FMath::Lerp(Row.South, Row.North, V))).Contains(i));
		}
		bool bAgain = false, bFailed = false;
		TestFalse(FString::Printf(TEXT("%s is off and may not be asked"), *Row.Id), MayAsk(Row));
		FirstGood(Sources, { i }, [&AskedOff](const FSource&) { ++AskedOff; return EGot::Good; }, bAgain, bFailed);
	}
	TestTrue(TEXT("some rows are off"), Off > 0);
	TestEqual(TEXT("and none of them was asked"), AskedOff, 0);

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
	bool bAgain = true, bFailed = true;
	TestEqual(TEXT("the next source when the first has nothing"), FirstGood(S, { 0, 1, 2 }, Ask, bAgain, bFailed), 1);
	TestEqual(TEXT("and no more questions"), Asked.Num(), 2);

	Answers[TEXT("s1")] = Answers[TEXT("s2")] = EGot::Missing;
	TestTrue(TEXT("none: NAIP stays, for good"), FirstGood(S, { 0, 1, 2 }, Ask, bAgain, bFailed) == INDEX_NONE && !bAgain && !bFailed);
	Answers[TEXT("s1")] = EGot::Failed;
	TestTrue(TEXT("one that failed is tried again later"), FirstGood(S, { 0, 1, 2 }, Ask, bAgain, bFailed) == INDEX_NONE && bAgain && bFailed);

	// A host that said "slow down" is not asked; the next one is.
	Answers[TEXT("s2")] = EGot::Good;
	OsdsHostPause::Heard(S[0].Endpoint, 429, TEXT("100"), {});
	Asked.Reset();
	TestEqual(TEXT("past the refused host"), FirstGood(S, { 0, 1, 2 }, Ask, bAgain, bFailed), 2);
	TestFalse(TEXT("which was not asked"), Asked.Contains(TEXT("s0")));
	OsdsHostPause::Forget(S[0].Endpoint);

	// Three failures in a row: the host rests.
	for (int32 i = 0; i < 2; ++i) Heard(S[1], EGot::Failed);
	TestTrue(TEXT("twice is bad luck"), MayAsk(S[1]));
	Heard(S[1], EGot::Failed);
	TestFalse(TEXT("three times is a rest"), MayAsk(S[1]));

	// The rest (300 s) is longer than three tries (240 s): a run that only met it is no try, and the next one comes after it.
	int32 Tries = 0;
	for (int32 i = 0; i < 5; ++i)
	{
		TestTrue(TEXT("a resting host: nothing failed"), FirstGood(S, { 1 }, Ask, bAgain, bFailed) == INDEX_NONE && bAgain && !bFailed);
		const FRetry Next = AfterNone(S, { 1 }, bAgain, bFailed, Tries);
		TestTrue(FString::Printf(TEXT("waits for the rest to end (%.0f s, %d tries)"), Next.In, Next.Tries), !Next.bOver && Next.Tries == 0 && Next.In > 250.0 && Next.In < 310.0);
		Tries = Next.Tries;
	}
	OsdsHostPause::Heard(S[0].Endpoint, 429, TEXT("7200"), {});
	TestTrue(TEXT("a pause of hours"), AfterNone(S, { 0 }, true, false, 2).In > 7100.0);
	TestTrue(TEXT("the first of two that may be asked"), AfterNone(S, { 0, 1 }, true, false, 2).In < 310.0);
	OsdsHostPause::Forget(S[0].Endpoint);
	TestTrue(TEXT("a failure is a try"), !AfterNone(S, { 2 }, true, true, 1).bOver && AfterNone(S, { 2 }, true, true, 1).Tries == 2);
	TestTrue(TEXT("the third ends it"), AfterNone(S, { 2 }, true, true, 2).bOver);
	TestTrue(TEXT("no picture anywhere ends it at once"), AfterNone(S, { 2 }, false, false, 0).bOver);

	// The step from the AI-sharpened NAIP (rank 3, 4096 px) to a 2048 px photograph waits for that one's own sharpening.
	TestTrue(TEXT("kept until then"), KeepsDrawn(2048, 3, true));
	TestFalse(TEXT("not without the network"), KeepsDrawn(2048, 3, false));
	TestFalse(TEXT("not over plain NAIP"), KeepsDrawn(2048, 2, true));
	TestFalse(TEXT("a 4096 px one comes at once"), KeepsDrawn(MaxSize, 3, true));

	// What an answer means.
	TArray<uint8> Jpeg, Text;
	Jpeg.Init(7, 200);
	Jpeg[0] = 0xFF; Jpeg[1] = 0xD8;
	Text.Init('{', 200);
	TestTrue(TEXT("a picture"), Classify(S[0], 200, Jpeg, false, false) == EGot::Good);
	TestTrue(TEXT("an error with code 200"), Classify(S[0], 200, Text, false, false) == EGot::Failed);
	TestTrue(TEXT("refused"), Classify(S[0], 200, Text, true, false) == EGot::Refused);
	TestTrue(TEXT("not there"), Classify(S[0], 404, Text, false, false) == EGot::Missing);
	// A 200 with a picture's first bytes is not yet a picture: cut short or of another size it is a failure, so the next source is asked.
	IImageWrapperModule& Images = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	const TArray<FColor> Pixels = Ground(256, FColor(78, 104, 62));
	for (const EImageFormat Format : { EImageFormat::JPEG, EImageFormat::PNG })
	{
		const TSharedPtr<IImageWrapper> Image = Images.CreateImageWrapper(Format);
		if (!TestTrue(TEXT("an encoder"), Image.IsValid() && Image->SetRaw(Pixels.GetData(), static_cast<int64>(Pixels.Num()) * 4, 256, 256, ERGBFormat::BGRA, 8))) return false;
		const TArray64<uint8> Packed = Image->GetCompressed();
		TArray<uint8> Body(Packed.GetData(), static_cast<int32>(Packed.Num()));
		TestTrue(TEXT("a whole picture"), IsWhole(Body, 256));
		TestFalse(TEXT("another size than was asked for"), IsWhole(Body, 512));
		Body.SetNum(Body.Num() / 2);
		TestTrue(TEXT("half of one looks like a picture"), Classify(S[0], 200, Body, false, false) == EGot::Good);
		TestFalse(TEXT("but is not whole"), IsWhole(Body, 256));
	}
	TestFalse(TEXT("only the first bytes of one"), IsWhole(Jpeg, 256));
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

	// What was turned away is remembered with the limit it was judged by.
	const FString Brown = RefusalText(EVerdict::Brown, 0.8f);
	TestTrue(TEXT("brown stays refused under the same limit or a lower one"), StaysRefused(Brown, 0.8f) && StaysRefused(Brown, 0.5f));
	TestFalse(TEXT("and is judged again under a higher one"), StaysRefused(Brown, 1.f));
	TestTrue(TEXT("the limit says nothing about the rest"), StaysRefused(RefusalText(EVerdict::Cloudy, 0.8f), 1.f) && StaysRefused(TEXT("no picture here"), 1.f));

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
	for (const TCHAR* Change : { TEXT("colours"), TEXT("sharpened by AI"), TEXT("faded"), TEXT("parking lines") })
	{
		TestTrue(FString::Printf(TEXT("both say what we change: %s"), Change), Page.Contains(Change) && Note(All()[0]).Contains(Change));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStatePhotosInTimeTest, "OSDS.World.StatePhotos.InTime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)
bool FOsdsStatePhotosInTimeTest::RunTest(const FString&)
{
	using namespace OsdsStatePhotos;
	// A way as visits: three tiles at a tenth of a tile a second.
	const TArray<FVisit> Way = Visits({ FVector2d(10.5, 20.5), FVector2d(12.5, 20.5) }, 0.1, 3.0);
	TestTrue(TEXT("three tiles, the first at once"), Way.Num() == 3 && Way[0].Tile == FIntPoint(10, 20) && FMath::IsNearlyEqual(Way[0].In, 3.0) && Way[2].Tile == FIntPoint(12, 20));
	if (Way.Num() == 3) TestTrue(TEXT("and when"), FMath::IsNearlyEqual(Way[1].In, 8.0, 0.5) && FMath::IsNearlyEqual(Way[1].Out, 18.0, 0.5) && FMath::IsNearlyEqual(Way[2].Out, 23.0, 0.01));

	// A lap is followed the way the car faces, past the end of the list, and not from far away.
	const TArray<FVector2d> Square = { { 0.5, 0.5 }, { 4.5, 0.5 }, { 4.5, 4.5 }, { 0.5, 4.5 } };
	const TArray<FVector2d> On = LapAhead(Square, FVector2d(2.5, 0.6), FVector2d(1.0, 0.0)), Back = LapAhead(Square, FVector2d(2.5, 0.6), FVector2d(-1.0, 0.0));
	TestTrue(TEXT("on round the lap"), On.Num() == 9 && On[0].Equals(FVector2d(2.5, 0.5), 1e-6) && On[1].Equals(Square[1]) && On[4].Equals(Square[0]));
	TestTrue(TEXT("and the other way"), Back.Num() == 9 && Back[1].Equals(Square[0]) && Back[2].Equals(Square[3]));
	TestEqual(TEXT("not from two tiles away"), LapAhead(Square, FVector2d(2.5, 2.5), FVector2d(1.0, 0.0)).Num(), 0);

	auto Tile = [](int32 X, bool bMaySmall = false, bool bHasSmall = false) { FWaiting W; W.Tile = FIntPoint(X, 20); W.bMaySmall = bMaySmall; W.bHasSmall = bHasSmall; return W; };
	const FVector2d Car(10.5, 20.5);
	const TArray<FVisit> Ahead = { { FIntPoint(10, 20), 0.0, 6.0 }, { FIntPoint(11, 20), 6.0, 20.0 }, { FIntPoint(12, 20), 20.0, 34.0 }, { FIntPoint(18, 20), 90.0, 104.0 } };
	TestEqual(TEXT("the tile the car leaves before the picture comes gives way to the one it gets to"), Next({ Tile(10), Tile(12), Tile(11) }, Ahead, Car, 3.0).Index, 2);
	TestEqual(TEXT("the way ahead before a nearer tile beside it"), Next({ Tile(9), Tile(18) }, Ahead, Car, 3.0).Index, 1);
	TestEqual(TEXT("beside the way: the nearest"), Next({ Tile(7), Tile(9) }, Ahead, Car, 4.0).Index, 1);
	TestEqual(TEXT("and none far from it"), Next({ Tile(3) }, Ahead, Car, 3.0).Index, static_cast<int32>(INDEX_NONE));
	FTurn Turn = Next({ Tile(11, true) }, Ahead, Car, 3.0);
	TestTrue(TEXT("too late for the whole one: the small one first"), Turn.Index == 0 && Turn.bSmall);
	Turn = Next({ Tile(12, true) }, Ahead, Car, 3.0);
	TestTrue(TEXT("in time: the whole one at once"), Turn.Index == 0 && !Turn.bSmall);
	FWaiting Slow = Tile(11, true);
	Slow.Small = 12.0;
	TestFalse(TEXT("a small one that is hardly sooner is not asked for"), Next({ Slow }, Ahead, Car, 3.0).bSmall);
	Turn = Next({ Tile(11, true, true), Tile(9) }, Ahead, Car, 3.0);
	TestEqual(TEXT("the whole one after a small one waits for the others"), Turn.Index, 1);
	Turn = Next({ Tile(11, true, true) }, Ahead, Car, 3.0);
	TestTrue(TEXT("and comes then"), Turn.Index == 0 && !Turn.bSmall);

	// The pace is measured.
	FSource S;
	S.Id = TEXT("pace-") + FGuid::NewGuid().ToString();
	TestTrue(TEXT("before the first answer"), Expect(S, false) == 15.0 && Expect(S, true) == 5.0);
	for (int32 i = 0; i < 6; ++i) Took(S, false, 2.0);
	TestTrue(TEXT("a quick server"), Expect(S, false) < 2.5 && Expect(S, true) == 5.0);

	// Indianapolis, first visit, as the drive of 2026-12-21: 14 s a picture, two at once, the car sets off after 31 s and laps
	// at 45 m/s. Every tile of the lap has its picture when the car gets there.
	const FOsdsTrack* Track = OsdsTracks::Find(TEXT("indianapolis"));
	if (!TestNotNull(TEXT("the track"), Track)) return false;
	TArray<FVector2d> Course;
	for (const FVector2d& P : Track->CourseLonLat) Course.Add(OsdsGeo::LonLatToTile(P.X, P.Y));
	const FVector2d Start = OsdsGeo::LonLatToTile(Track->StartLon, Track->StartLat), South(0.0, 1.0);
	const double TilesPerSecond = 45.0 / OsdsGeo::TileSizeMetres(Track->StartLat);
	const TArray<FVisit> Lap = Visits(LapAhead(Course, Start, South), TilesPerSecond, 31.0);
	TArray<FWaiting> Left;
	for (const FVisit& V : Lap) if (!Left.ContainsByPredicate([&V](const FWaiting& W) { return W.Tile == V.Tile; })) { FWaiting W; W.Tile = V.Tile; W.Whole = 14.0; Left.Add(W); }
	const int32 LapTiles = Left.Num();
	TMap<FIntPoint, double> Here;
	for (double Free[2] = { 0.0, 0.0 }; Left.Num() > 0; )
	{
		const int32 Place = Free[0] <= Free[1] ? 0 : 1;
		const double Now = Free[Place];
		TArray<FVisit> FromNow;
		for (const FVisit& V : Lap) if (V.Out > Now) FromNow.Add({ V.Tile, V.In - Now, V.Out - Now });
		const FTurn T = Next(Left, FromNow, Start, 3.0);
		if (!TestTrue(TEXT("one to ask for"), Left.IsValidIndex(T.Index))) return false;
		Free[Place] = Now + 14.0;
		Here.Add(Left[T.Index].Tile, Free[Place]);
		Left.RemoveAt(T.Index);
	}
	int32 Late = 0;
	for (const auto& Pair : Here) Late += Pair.Value > Lap.FindByPredicate([&Pair](const FVisit& V) { return V.Tile == Pair.Key; })->In;
	TestTrue(TEXT("a lap of many tiles"), LapTiles >= 8);
	TestEqual(TEXT("none comes after the car"), Late, 0);
	return true;
}

// A picture of an earlier visit is drawn at once, even while its server may not be asked (which also keeps this test off the network).
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsStatePhotosKeptTest, "OSDS.World.StatePhotos.Kept",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::CommandletContext | EAutomationTestFlags::EngineFilter)
bool FOsdsStatePhotosKeptTest::RunTest(const FString&)
{
	using namespace OsdsStatePhotos;
	using namespace OsdsStatePhotosTests;
	if (!IsOn() || All().IsEmpty()) { AddError(TEXT("the photographs are off, or their list is not read")); return false; }
	const FSource Source = All()[0]; // Indiana: the only one here
	const FIntPoint Tile = TileAt(-86.9, 40.4);
	const int32 Size = PictureSize(Source, Tile);
	const FString Dir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("StatePhotosTest"), FGuid::NewGuid().ToString()));
	IImageWrapperModule& Images = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	const TArray<FColor> Pixels = Ground(Size, FColor(78, 104, 62));
	const TSharedPtr<IImageWrapper> Jpeg = Images.CreateImageWrapper(EImageFormat::JPEG);
	if (!TestTrue(TEXT("a picture"), Jpeg.IsValid() && Jpeg->SetRaw(Pixels.GetData(), static_cast<int64>(Pixels.Num()) * 4, Size, Size, ERGBFormat::BGRA, 8))) return false;
	if (!TestTrue(TEXT("on the disk"), FFileHelper::SaveArrayToFile(Jpeg->GetCompressed(80), *FPaths::Combine(Dir, CacheName(Source, Tile, Size))))) return false;

	struct FSeen { bool bDrawn = false; TFunction<bool(const FString&, TArray<TArray<FColor>>&, int32, int32)> Before; double Until = 0.0; };
	const TSharedRef<FSeen> Seen = MakeShared<FSeen>();
	const FString Key = TEXT("state-photo-kept-test");
	Seen->Before = FOsdsNeuralDetail::Get().OnEnhanced;
	Seen->Until = FPlatformTime::Seconds() + 30.0;
	FOsdsNeuralDetail::Get().OnEnhanced = [Seen, Key](const FString& K, TArray<TArray<FColor>>& Mips, int32 W, int32 H)
	{
		if (K != Key) return Seen->Before && Seen->Before(K, Mips, W, H);
		Seen->bDrawn = true;
		return true;
	};
	OsdsHostPause::Heard(Source.Endpoint, 429, TEXT("600"), {});
	SetFocus(FVector2d(Tile.X + 0.5, Tile.Y + 0.5));
	FOffer Ask;
	Ask.Tile = Tile;
	Ask.Key = Key;
	Ask.SideM = 465.0;
	FOsdsAtlasConfig Helper;
	Helper.CacheDir = Dir;
	TestTrue(TEXT("offered"), Offer(MoveTemp(Ask), Helper));
	AddCommand(new FFunctionLatentCommand([this, Seen, Tile, Dir, Url = Source.Endpoint]()
	{
		if (!Seen->bDrawn && FPlatformTime::Seconds() < Seen->Until) return false;
		TestTrue(TEXT("the kept picture is drawn while its server is left alone"), Seen->bDrawn);
		TestTrue(TEXT("and the tile has it"), Holds(Tile));
		Leave();
		TestFalse(TEXT("another place: nothing is held"), Holds(Tile));
		OsdsHostPause::Forget(Url);
		FOsdsNeuralDetail::Get().OnEnhanced = Seen->Before;
		IFileManager::Get().DeleteDirectory(*Dir, false, true);
		return true;
	}));
	return true;
}

#endif

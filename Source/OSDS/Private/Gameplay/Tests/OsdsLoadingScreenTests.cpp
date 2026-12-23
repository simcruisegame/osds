// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsLoadingScreen.h"
#include "HAL/IConsoleManager.h"

namespace OsdsLoadingScreenTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;
}

// A step is done only when it is done for every tile, and the last one only when the car stands on the road.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLoadingStepsTest, "OSDS.Gameplay.LoadingScreen.Steps", OsdsLoadingScreenTest::Flags)
bool FOsdsLoadingStepsTest::RunTest(const FString&)
{
	using namespace OsdsLoadingSteps;
	using OsdsStartProgress::EStage;
	OsdsStartProgress::FCount Tiles;
	FCarParts Parts;
	Parts.ModelsTotal = 6;
	TestEqual(TEXT("no place yet: the map is first"), From(Tiles, 0, Parts).Active(), int32(Map));
	TestFalse(TEXT("a step without a total is not done"), From(Tiles, 0, Parts).Steps[Map].IsDone());

	for (int32 I = 0; I < 9; ++I) Tiles.Add(I < 8 ? EStage::Roads : EStage::Ground, false);
	FSteps S = From(Tiles, 0, Parts);
	TestTrue(TEXT("the map is read"), S.Steps[Map].IsDone());
	TestTrue(TEXT("the ground is there before the roads on it"), S.Steps[Ground].IsDone());
	TestEqual(TEXT("one tile's roads are missing"), S.Active(), int32(Roads));
	TestEqual(TEXT("8 of 9"), S.Steps[Roads].Done, 8);
	TestEqual(TEXT("no buildings yet"), S.Steps[Buildings].Done, 0);

	OsdsStartProgress::FCount Whole;
	for (int32 I = 0; I < 9; ++I) Whole.Add(EStage::None, true);
	TestEqual(TEXT("a standing tile has passed every stage, whatever the book says"), From(Whole, 0, Parts).Steps[Buildings].Done, 9);
	TestEqual(TEXT("the trees wait for their models"), From(Whole, 0, Parts).Active(), int32(Trees));
	TestEqual(TEXT("with them the car is next"), From(Whole, 1, Parts).Active(), int32(Car));
	Parts.Models = 6;
	Parts.bPictures = true;
	S = From(Whole, 1, Parts);
	TestEqual(TEXT("all but the place on the road"), S.Steps[Car].Total - S.Steps[Car].Done, 1);
	TestEqual(TEXT("not ready before the car stands"), S.Active(), int32(Car));
	Parts.bPlaced = true;
	TestEqual(TEXT("then everything is done"), From(Whole, 1, Parts).Active(), int32(Count));

	// The jet waits for no car models and no tree models.
	FCarParts Jet;
	S = From(Whole, -1, Jet);
	TestTrue(TEXT("no trees to build"), S.Steps[Trees].IsDone());
	TestEqual(TEXT("only the jet itself"), S.Steps[Car].Total, 1);
	TestEqual(TEXT("called a jet"), FString(Name(Car, true)), FString(TEXT("Your jet")));

	FString Place, Where;
	SplitTitle(TEXT("Ocean Drive, Miami Beach, Florida"), Place, Where);
	TestEqual(TEXT("the name"), Place, FString(TEXT("Ocean Drive")));
	TestEqual(TEXT("where it is"), Where, FString(TEXT("Miami Beach, Florida")));
	SplitTitle(TEXT("Moab"), Place, Where);
	TestTrue(TEXT("a name alone"), Place == TEXT("Moab") && Where.IsEmpty());
	return true;
}

// Every key a tip names is in the controls table for that device, and no tip shows a bare "{Action}".
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLoadingTipsTest, "OSDS.Gameplay.LoadingScreen.Tips", OsdsLoadingScreenTest::Flags)
bool FOsdsLoadingTipsTest::RunTest(const FString&)
{
	using namespace OsdsLoadingSteps;
	for (const bool bPad : { false, true })
	{
		const TArray<int32> Mine = TipsFor(bPad);
		TestTrue(TEXT("enough tips for a long wait"), Mine.Num() >= 8);
		int32 Keys = 0;
		for (const int32 I : Mine)
		{
			const FString Tip = Tips()[I].Text;
			const TArray<FPiece> Line = Pieces(Tip, bPad);
			TestTrue(FString::Printf(TEXT("%s: every key has a name (\"%s\")"), bPad ? TEXT("pad") : TEXT("keyboard"), *Tip), Line.Num() > 0);
			for (const FPiece& Piece : Line)
			{
				Keys += Piece.bKey ? 1 : 0;
				TestFalse(TEXT("no braces on the screen"), Piece.Text.Contains(TEXT("{")) || Piece.Text.Contains(TEXT("}")));
			}
			TestTrue(TEXT("short: 20 words at most"), Line.Num() <= 20);
		}
		TestTrue(TEXT("some tips name keys"), Keys >= 5);
	}
	const TArray<FPiece> Shift = Pieces(TEXT("Press {ShiftUp}, then go."), true);
	TestTrue(TEXT("words, the key, words"), Shift.Num() == 5 && Shift[1].bKey && Shift[1].Text == OsdsControls::Name(TEXT("ShiftUp"), OsdsControls::EDevice::Pad) && Shift[2].Text == TEXT(","));
	TestTrue(TEXT("a key that is not there leaves the tip out"), Pieces(TEXT("Press {NoSuchThing}."), true).IsEmpty());
	return true;
}

// The parts of the page never lie on each other, fit on every screen, and the smallest text can be read at 720p.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLoadingLayoutTest, "OSDS.Gameplay.LoadingScreen.Layout", OsdsLoadingScreenTest::Flags)
bool FOsdsLoadingLayoutTest::RunTest(const FString&)
{
	using L = FOsdsLoadingScreen;
	TestFalse(TEXT("the loading game keeps clear of the steps"), L::GameBox().Intersect(L::StepsBox()) || L::GameBox().Intersect(L::TitleBox()) || L::GameBox().Intersect(L::StatusBox()) || L::GameBox().Intersect(L::PlateBox()));
	TestEqual(TEXT("the dial is round"), L::DialBox().GetSize().X, L::DialBox().GetSize().Y);
	const FBox2f Boxes[] = { L::TitleBox(), L::StepsBox(), L::StatusBox(), L::DialBox(), L::PlateBox(), L::ActionsBox(), L::CreditsBox() };
	for (int32 A = 0; A < UE_ARRAY_COUNT(Boxes); ++A)
	{
		TestTrue(TEXT("on the page"), Boxes[A].Min.X >= 48.f && Boxes[A].Min.Y >= 27.f && Boxes[A].Max.X <= 1872.f && Boxes[A].Max.Y <= 1053.f); // the 2.5 % a TV may cut off
		for (int32 B = A + 1; B < UE_ARRAY_COUNT(Boxes); ++B) TestFalse(FString::Printf(TEXT("parts %d and %d lie apart"), A, B), Boxes[A].Intersect(Boxes[B]));
	}
	for (const FIntPoint& Screen : { FIntPoint(1280, 720), FIntPoint(1920, 1080), FIntPoint(1920, 1200), FIntPoint(2560, 1080), FIntPoint(3440, 1440), FIntPoint(3840, 2160) })
	{
		const L::FPage Page = L::FPage::Fit(Screen.X, Screen.Y);
		TestTrue(TEXT("the page is inside the screen"), Page.X0 >= -0.01f && Page.Y0 >= -0.01f && Page.X0 + 1920.f * Page.S <= Screen.X + 0.01f && Page.Y0 + 1080.f * Page.S <= Screen.Y + 0.01f);
		TestTrue(FString::Printf(TEXT("%d x %d: the smallest text is 14 pixels or more"), Screen.X, Screen.Y), L::SmallestPx * Page.S >= 14.f);
		const float CreditsW = L::WidthOnScreen(L::Credits(), OsdsTheme::EWeight::Regular, L::SmallestPx * Page.S);
		TestTrue(FString::Printf(TEXT("%d x %d: the credits fit their line (%.0f pixels)"), Screen.X, Screen.Y, CreditsW), CreditsW > 0.f && CreditsW <= (L::CreditsBox().GetSize().X - 2.f) * Page.S);
	}
	const FString Credits = L::Credits();
	for (const TCHAR* Name : { TEXT("OpenStreetMap contributors"), TEXT("OpenMapTiles"), TEXT("OpenFreeMap"), TEXT("Overture Maps Foundation"), TEXT("USGS"), TEXT("USDA"), TEXT("Mapzen"), TEXT("WRI, Meta (CC BY 4.0)") })
	{
		TestTrue(FString::Printf(TEXT("%s is named"), Name), Credits.Contains(Name));
	}

	TestTrue(TEXT("it moves for a player who has nothing against it"), L::MayMove(-1, true, 1.f));
	TestFalse(TEXT("not when Windows' animations are off"), L::MayMove(-1, false, 1.f));
	TestFalse(TEXT("not when head motion is 0"), L::MayMove(-1, true, 0.f));
	TestTrue(TEXT("the switch has the last word: on"), L::MayMove(1, false, 0.f));
	TestFalse(TEXT("and off"), L::MayMove(0, true, 1.f));

	IConsoleVariable* Look = IConsoleManager::Get().FindConsoleVariable(TEXT("osds.Loading.Look"));
	if (!TestNotNull(TEXT("the switch"), Look)) return false;
	const int32 Was = Look->GetInt();
	Look->Set(0, ECVF_SetByCode);
	TestFalse(TEXT("0: the screen of 4.3"), L::IsOn());
	Look->Set(1, ECVF_SetByCode);
	TestTrue(TEXT("1: the new one"), L::IsOn());
	Look->Set(Was, ECVF_SetByCode);
	return true;
}

// A race track stands out from the streets round it, and the fade to the drive changes the drawn lists only in their alpha.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLoadingMapTest, "OSDS.Gameplay.LoadingScreen.Map", OsdsLoadingScreenTest::Flags)
bool FOsdsLoadingMapTest::RunTest(const FString&)
{
	using L = FOsdsLoadingScreen;
	const L::FRoadLook Street = L::RoadLook(0, true), Main = L::RoadLook(1, true), Track = L::RoadLook(2, true);
	TestTrue(TEXT("the track is the widest"), Track.WidthPx >= 2.f * Main.WidthPx && Main.WidthPx > Street.WidthPx);
	TestFalse(TEXT("and has its own color"), Track.Color.Equals(Main.Color, 0.1f));
	TestTrue(TEXT("and is the brightest"), Track.Color.GetLuminance() > 1.5f * Main.Color.GetLuminance() && Main.Color.GetLuminance() > Street.Color.GetLuminance());
	TestTrue(TEXT("streets are dimmer beside a track"), Street.Color.GetLuminance() < 0.5f * L::RoadLook(0, false).Color.GetLuminance());

	TArray<FCanvasUVTri> List;
	List.SetNum(2);
	List[0].V0_Color = FLinearColor(1.f, 0.5f, 0.25f, 1.f);
	List[0].V1_Color = FLinearColor(1.f, 0.5f, 0.25f, 0.f);
	List[1].V2_Color = FLinearColor(1.f, 1.f, 1.f, 0.5f);
	const FCanvasUVTri* Before = List.GetData();
	float Held = 1.f;
	L::SetAlpha(List, Held, 0.5f);
	TestTrue(TEXT("half as strong, the soft edge still clear"), FMath::IsNearlyEqual(List[0].V0_Color.A, 0.5f) && List[0].V1_Color.A == 0.f && FMath::IsNearlyEqual(List[1].V2_Color.A, 0.25f));
	TestTrue(TEXT("the color stays"), List[0].V0_Color.R == 1.f && List[0].V0_Color.G == 0.5f);
	TestTrue(TEXT("the same list, nothing made again"), List.GetData() == Before && List.Num() == 2);
	L::SetAlpha(List, Held, 0.f);
	L::SetAlpha(List, Held, 1.f);
	TestTrue(TEXT("even from nothing it comes back"), FMath::IsNearlyEqual(List[0].V0_Color.A, 1.f, 1e-3f) && FMath::IsNearlyEqual(List[1].V2_Color.A, 0.5f, 1e-3f));
	return true;
}

// The gas key held since before the screen, or a stick that drifts, does not start the loading game.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLoadingPlayWishTest, "OSDS.Gameplay.LoadingScreen.PlayWish", OsdsLoadingScreenTest::Flags)
bool FOsdsLoadingPlayWishTest::RunTest(const FString&)
{
	OsdsLoadingSteps::FPlayWish Wish;
	Wish.Begin();
	TestFalse(TEXT("W is held since the last drive"), Wish.Step(1.0, 100.0));
	TestFalse(TEXT("still held"), Wish.Step(1.0, 103.0));
	TestFalse(TEXT("let go"), Wish.Step(0.0, 104.0));
	TestFalse(TEXT("a drifting stick"), Wish.Step(0.4, 105.0));
	TestTrue(TEXT("a fresh push starts it"), Wish.Step(-1.0, 106.0));
	TestTrue(TEXT("it stays a while"), Wish.Step(0.0, 113.9));
	TestFalse(TEXT("then the map comes back"), Wish.Step(0.0, 114.1));
	Wish.Begin();
	TestFalse(TEXT("a new place asks again"), Wish.Step(1.0, 115.0));
	return true;
}

#endif

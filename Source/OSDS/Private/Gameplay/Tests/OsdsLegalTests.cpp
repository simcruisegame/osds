// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsLegal.h"
#include "Gameplay/OsdsStartScreen.h"
#include "InputCoreTypes.h"

/*
 * The Credits and legal page (issue #267): it is on the start screen and in Settings, it says the three
 * notices whole, it names every licence credit that must be seen, and each text fits its card.
 * scripts/Test-Helpers.ps1 checks that the README, the installer and the website say the same three notices.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsLegalPageTest, "OSDS.UI.CreditsAndLegal",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsLegalPageTest::RunTest(const FString&)
{
	const TArray<OsdsStartScreen::FRow> Start = OsdsStartScreen::Rows(FString(), FString());
	TestTrue(TEXT("on the start screen"), Start.ContainsByPredicate([](const OsdsStartScreen::FRow& R) { return R.Row == EOsdsStartRow::Credits; }));
	TestTrue(TEXT("in Settings"), SOsdsPauseMenu::Rows(3).ContainsByPredicate([](const SOsdsPauseMenu::FRowInfo& R)
		{ return R.Row == EOsdsMenuRow::CreditsLegal && R.Kind == SOsdsPauseMenu::EKind::Action; }));

	const TArray<SOsdsListMenu::FItem> Items = OsdsLegal::Items();
	FString All;
	for (const SOsdsListMenu::FItem& Item : Items)
	{
		TestFalse(FString::Printf(TEXT("%s has a text"), *Item.Title), Item.Detail.IsEmpty());
		All += Item.Detail + TEXT("\n");
		// The card holds about 24 lines of about 62 letters (estimate from its size and the font's); keep well inside.
		TArray<FString> Lines;
		Item.Detail.ParseIntoArray(Lines, TEXT("\n"), false);
		int32 Rows = 0;
		for (const FString& Line : Lines) Rows += FMath::Max(1, FMath::DivideAndRoundUp(Line.Len(), 54));
		TestTrue(FString::Printf(TEXT("%s fits its card (%d lines)"), *Item.Title, Rows), Rows <= 20);
	}
	for (const TCHAR* Notice : { OsdsLegal::NotAffiliated, OsdsLegal::Safety, OsdsLegal::Privacy })
	{
		TestTrue(FString::Printf(TEXT("says: %s"), Notice), All.Contains(Notice, ESearchCase::CaseSensitive));
	}
	for (const TCHAR* Credit : { TEXT("OpenStreetMap contributors"), TEXT("Open-Meteo.com"), TEXT("CARLA Team"), TEXT("AMD FSR"), TEXT("Overpass"), TEXT("Unreal"),
		TEXT("creativecommons.org/licenses/by/4.0"), TEXT("Nieve5677"), TEXT("Kristian LaGrange"), TEXT("Tony"), TEXT("roflowhale"), TEXT("Palma123 JAAT"), TEXT("maznalamri80"),
		TEXT("MattDoesBlender"), TEXT("wintrez"), TEXT("SpeedX06"), TEXT("CarlosCG31"), TEXT("mudkipz321"), TEXT("Exotic"), TEXT("Comrade1280") })
	{
		TestTrue(FString::Printf(TEXT("credits %s"), Credit), All.Contains(Credit));
	}

	// Every row is reached with the pad, A does nothing, B goes back.
	int32 Back = 0;
	const TSharedRef<SOsdsListMenu> Page = OsdsLegal::Build(true, [&Back]() { ++Back; });
	auto Press = [&Page](const FKey& Key) { Page->OnKeyDown(FGeometry(), FKeyEvent(Key, FModifierKeysState(), 0, false, 0, 0)); };
	TestEqual(TEXT("a row for each text"), Page->NumItems(), Items.Num());
	for (int32 i = 1; i < Items.Num(); ++i)
	{
		Press(EKeys::Gamepad_DPad_Down);
		TestEqual(FString::Printf(TEXT("Down reaches %s"), *Items[i].Title), Page->GetSelected(), i);
	}
	Press(EKeys::Gamepad_FaceButton_Bottom);
	TestTrue(TEXT("A changes nothing"), Page->GetSelected() == Items.Num() - 1 && Back == 0);
	Press(EKeys::Gamepad_FaceButton_Right);
	TestEqual(TEXT("B goes back"), Back, 1);
	return true;
}

#endif

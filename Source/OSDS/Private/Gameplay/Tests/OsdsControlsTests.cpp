// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Gameplay/OsdsControls.h"
#include "Gameplay/OsdsControlsUI.h"
#include "Gameplay/OsdsDriveHints.h"
#include "Gameplay/OsdsPauseMenu.h"
#include "Gameplay/OsdsPreferences.h"
#include "Gameplay/OsdsRaceMenu.h"

#include "Framework/Application/SlateApplication.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"

/* The controls the player can change: one table, its rules, its saved words, and the texts that name a key. */
namespace OsdsControlsTest
{
	using namespace OsdsControls;

	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	/** Preferences of the test's own, and the default controls again at the end. */
	struct FOwnPrefs
	{
		FString Before;
		FString Dir;
		FOwnPrefs()
		{
			Before = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_QA_PREFS_DIR"));
			Dir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"),
				TEXT("Controls-") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
			IFileManager::Get().MakeDirectory(*Dir, true);
			FPlatformMisc::SetEnvironmentVar(TEXT("OSDS_QA_PREFS_DIR"), *Dir);
			Reload();
		}
		~FOwnPrefs()
		{
			ResetAll();
			FPlatformMisc::SetEnvironmentVar(TEXT("OSDS_QA_PREFS_DIR"), *Before);
			IFileManager::Get().DeleteDirectory(*Dir, false, true);
			Reload();
		}
	};

	const FKey& MainKey(const TArray<FOsdsBindingSpec>& In, int32 Row) { return In[Rows()[Row].Slots[0]].Key; }

	bool SameTable(const TArray<FOsdsBindingSpec>& A, const TArray<FOsdsBindingSpec>& B)
	{
		if (A.Num() != B.Num()) return false;
		for (int32 i = 0; i < A.Num(); ++i)
		{
			if (A[i].Action != B[i].Action || A[i].Key != B[i].Key || A[i].DeadZone != B[i].DeadZone || A[i].bNegate != B[i].bNegate) return false;
		}
		return true;
	}

	bool EachKeyOnce(const TArray<FOsdsBindingSpec>& In)
	{
		TSet<FKey> Keys;
		for (const FOsdsBindingSpec& S : In) Keys.Add(S.Key);
		return Keys.Num() == In.Num();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsControlsMappingTest, "OSDS.Gameplay.Controls.RemapReachesTheGame", OsdsControlsTest::Flags)
bool FOsdsControlsMappingTest::RunTest(const FString& Parameters)
{
	using namespace OsdsControlsTest;
	const FOwnPrefs Prefs;
	UOsdsInputConfig* Config = UOsdsInputConfig::Create(GetTransientPackage());
	auto Has = [Config](const TCHAR* Action, const FKey& Key)
	{
		return Config->DrivingContext->GetMappings().ContainsByPredicate([&](const FEnhancedActionKeyMapping& M) { return M.Key == Key && M.Action.Get() == Config->FindAction(Action); });
	};
	TestTrue(TEXT("C is the camera at first"), Has(TEXT("CycleCamera"), EKeys::C));
	FString Text;
	TestTrue(TEXT("the camera takes G"), Assign(FindRow(TEXT("CycleCamera"), EDevice::Keyboard), EKeys::G, Text) == EAssign::Changed);
	// Nobody maps it by hand here: the config hears of the change itself, as in the game.
	TestTrue(TEXT("G is the camera now"), Has(TEXT("CycleCamera"), EKeys::G));
	TestFalse(TEXT("C is not"), Has(TEXT("CycleCamera"), EKeys::C));
	TestEqual(TEXT("as many mappings as before"), Config->DrivingContext->GetMappings().Num(), UOsdsInputConfig::Bindings().Num());
	// The dead zones and directions stay with their action: the brake trigger's on the other trigger.
	TestTrue(TEXT("the triggers change places"), SwapAnalog(FindRow(TEXT("BrakePad"), EDevice::Pad), Text) == EAssign::Swapped);
	for (const FEnhancedActionKeyMapping& M : Config->DrivingContext->GetMappings())
	{
		if (M.Key == EKeys::Gamepad_RightTriggerAxis) TestTrue(TEXT("the right trigger brakes, with its dead zone"), M.Action.Get() == Config->BrakePad.Get() && M.Modifiers.Num() == 1);
		if (M.Key == EKeys::A) TestTrue(TEXT("A still steers left"), M.Action.Get() == Config->SteerKey.Get() && M.Modifiers.Num() == 1);
	}
	// A new game starts with the player's keys, and Esc is the menu whatever they are.
	const UOsdsInputConfig* Again = UOsdsInputConfig::Create(NewObject<UOsdsInputConfig>());
	TestTrue(TEXT("a new mapping has G"), Again->DrivingContext->GetMappings().ContainsByPredicate([](const FEnhancedActionKeyMapping& M) { return M.Key == EKeys::G; }));
	TestTrue(TEXT("Esc opens the menu"), Again->EscapeContext->GetMappings().Num() == 1 && Again->EscapeContext->GetMappings()[0].Key == EKeys::Escape
		&& Again->EscapeContext->GetMappings()[0].Action.Get() == Again->ToggleAtlas.Get());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsControlsSwapTest, "OSDS.Gameplay.Controls.SwapWhenTaken", OsdsControlsTest::Flags)
bool FOsdsControlsSwapTest::RunTest(const FString& Parameters)
{
	using namespace OsdsControlsTest;
	TArray<FOsdsBindingSpec> T = UOsdsInputConfig::Bindings();
	const int32 Camera = FindRow(TEXT("CycleCamera"), EDevice::Keyboard), Lights = FindRow(TEXT("ToggleLights"), EDevice::Keyboard);
	FString Text;
	TestTrue(TEXT("a taken key swaps"), AssignIn(T, Camera, EKeys::L, Text) == EAssign::Swapped);
	TestTrue(TEXT("both have a key"), MainKey(T, Camera) == EKeys::L && MainKey(T, Lights) == EKeys::C);
	TestTrue(FString::Printf(TEXT("it says what had it ('%s')"), *Text), Text.Contains(TEXT("Headlights")) && Text.Contains(TEXT("Camera is now L")));
	TestTrue(TEXT("the same key again changes nothing"), AssignIn(T, Camera, EKeys::L, Text) == EAssign::Same);
	// Any key on any row, many times over: never two actions on a key, never an action without one.
	const FKey Pool[] = { EKeys::A, EKeys::Up, EKeys::RightShift, EKeys::K, EKeys::SpaceBar, EKeys::Gamepad_FaceButton_Bottom, EKeys::Gamepad_LeftThumbstick,
		EKeys::Gamepad_DPad_Up, EKeys::Gamepad_RightTriggerAxis, EKeys::Gamepad_RightX, EKeys::Escape, EKeys::Gamepad_Special_Right };
	for (int32 i = 0; i < 400; ++i) AssignIn(T, (i * 7) % Rows().Num(), Pool[(i * 5 + i / 12) % UE_ARRAY_COUNT(Pool)], Text);
	TestTrue(TEXT("each key once"), EachKeyOnce(T));
	bool bKinds = true;
	for (int32 i = 0; i < T.Num(); ++i)
	{
		const FKey& Default = UOsdsInputConfig::Bindings()[i].Key;
		bKinds &= T[i].Key.IsValid() && T[i].Key.IsGamepadKey() == Default.IsGamepadKey() && T[i].Key.IsAxis1D() == Default.IsAxis1D();
	}
	TestTrue(TEXT("each place keeps its device and kind"), bKinds);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsControlsReservedTest, "OSDS.Gameplay.Controls.KeysThatStay", OsdsControlsTest::Flags)
bool FOsdsControlsReservedTest::RunTest(const FString& Parameters)
{
	using namespace OsdsControlsTest;
	TArray<FOsdsBindingSpec> T = UOsdsInputConfig::Bindings();
	const int32 KeyRow = FindRow(TEXT("CycleCamera"), EDevice::Keyboard), PadRow = FindRow(TEXT("CycleCamera"), EDevice::Pad);
	FString Text;
	for (const FKey& Key : { EKeys::Escape, EKeys::F9, EKeys::F11, EKeys::Tilde, EKeys::LeftAlt, EKeys::RightAlt, EKeys::LeftCommand, EKeys::RightCommand })
	{
		Text.Reset();
		TestTrue(FString::Printf(TEXT("%s stays, and it says so"), *Key.ToString()), AssignIn(T, KeyRow, Key, Text) == EAssign::Reserved && !Text.IsEmpty());
	}
	TestTrue(TEXT("the Menu button stays"), AssignIn(T, PadRow, EKeys::Gamepad_Special_Right, Text) == EAssign::Reserved);
	const int32 MenuRow = FindRow(TEXT("ToggleAtlas"), EDevice::Pad);
	TestTrue(TEXT("its row is fixed"), IsFixedRow(MenuRow) && AssignIn(T, MenuRow, EKeys::Gamepad_FaceButton_Top, Text) == EAssign::Reserved);
	TestFalse(TEXT("the keyboard's menu key can move (Esc stays)"), IsFixedRow(FindRow(TEXT("ToggleAtlas"), EDevice::Keyboard)));
	TestTrue(TEXT("nothing changed"), SameTable(T, UOsdsInputConfig::Bindings()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsControlsKindsTest, "OSDS.Gameplay.Controls.SticksAndButtonsStayApart", OsdsControlsTest::Flags)
bool FOsdsControlsKindsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsControlsTest;
	const TArray<FOsdsBindingSpec> Defaults = UOsdsInputConfig::Bindings();
	for (int32 r = 0; r < Rows().Num(); ++r)
	{
		if (IsFixedRow(r)) continue;
		const FRow& R = Rows()[r];
		TArray<FKey> Wrong = { FKey(), EKeys::LeftMouseButton, EKeys::MouseX, EKeys::Gamepad_LeftTrigger, EKeys::Gamepad_RightTrigger, EKeys::Gamepad_LeftStick_Up, EKeys::Gamepad_LeftY };
		if (R.Device == EDevice::Keyboard) Wrong.Append({ EKeys::Gamepad_FaceButton_Bottom, EKeys::Gamepad_LeftX });
		else if (IsAnalogRow(r)) Wrong.Append({ EKeys::Gamepad_FaceButton_Bottom, EKeys::K, Defaults[R.Slots[0]].Key == EKeys::Gamepad_LeftX ? EKeys::Gamepad_LeftTriggerAxis : EKeys::Gamepad_LeftX });
		else Wrong.Append({ EKeys::Gamepad_LeftX, EKeys::Gamepad_RightTriggerAxis, EKeys::K });
		for (const FKey& Key : Wrong)
		{
			TArray<FOsdsBindingSpec> T = Defaults;
			FString Text;
			TestTrue(FString::Printf(TEXT("%s does not take %s"), *R.Words, *Key.ToString()), AssignIn(T, r, Key, Text) == EAssign::WrongKind && SameTable(T, Defaults));
		}
	}
	TArray<FOsdsBindingSpec> T = Defaults;
	FString Text;
	TestTrue(TEXT("steering can go to the right stick"), AssignIn(T, FindRow(TEXT("SteerPad"), EDevice::Pad), EKeys::Gamepad_RightX, Text) == EAssign::Changed);
	const int32 Gearbox = FindRow(TEXT("ToggleTransmission"), EDevice::Pad);
	TestTrue(FString::Printf(TEXT("the gearbox leaves the steering stick's click, and it says so ('%s')"), *Text),
		MainKey(T, Gearbox) == EKeys::Gamepad_LeftThumbstick && Text.Contains(TEXT("Left stick click")) && EachKeyOnce(T));
	AssignIn(T, FindRow(TEXT("SteerPad"), EDevice::Pad), EKeys::Gamepad_LeftX, Text);
	TestTrue(TEXT("and back again is the default"), SameTable(T, Defaults));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsControlsSaveTest, "OSDS.Gameplay.Controls.SavedAndRead", OsdsControlsTest::Flags)
bool FOsdsControlsSaveTest::RunTest(const FString& Parameters)
{
	using namespace OsdsControlsTest;
	const FOwnPrefs Prefs;
	FString Text;
	Assign(FindRow(TEXT("CycleCamera"), EDevice::Keyboard), EKeys::L, Text);
	Assign(FindRow(TEXT("SteerKey"), EDevice::Keyboard, true), EKeys::J, Text);
	SwapAnalog(FindRow(TEXT("ThrottlePad"), EDevice::Pad), Text);
	SwapAnalog(FindRow(TEXT("SteerPad"), EDevice::Pad), Text);
	const TArray<FOsdsBindingSpec> Mine = Table();
	TestFalse(TEXT("not the defaults"), IsDefault());
	TestTrue(FString::Printf(TEXT("saved with a version ('%s')"), *ToText(Mine)), OsdsPreferences::GetString(TEXT("controls"), FString()) == ToText(Mine) && ToText(Mine).StartsWith(TEXT("v1;")));
	Reload();
	TestTrue(TEXT("read back as they were"), SameTable(Table(), Mine));

	// Put all back: the default table, now and after the next start.
	ResetAll();
	TestTrue(TEXT("all back"), IsDefault() && SameTable(Table(), UOsdsInputConfig::Bindings()));
	Reload();
	TestTrue(TEXT("and it stays so"), SameTable(Table(), UOsdsInputConfig::Bindings()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsControlsBrokenTest, "OSDS.Gameplay.Controls.BrokenFile", OsdsControlsTest::Flags)
bool FOsdsControlsBrokenTest::RunTest(const FString& Parameters)
{
	using namespace OsdsControlsTest;
	const TArray<FOsdsBindingSpec>& Defaults = UOsdsInputConfig::Bindings();
	TArray<FString> Problems;
	for (const TCHAR* Bad : { TEXT("v9;CycleCamera:C=G"), TEXT("nonsense"), TEXT("v1;CycleCamera:C"), TEXT("v1;CycleCamera:C=NoSuchKey"), TEXT("v1;NoSuchAction:C=G"),
		TEXT("v1;CycleCamera:C=Gamepad_LeftX"), TEXT("v1;CycleCamera:C=Escape"), TEXT("v1;SteerPad:Gamepad_LeftX=Gamepad_FaceButton_Bottom"), TEXT("v1;CycleCamera:C=L") })
	{
		Problems.Reset();
		TestTrue(FString::Printf(TEXT("'%s': the defaults, and it is told"), Bad), SameTable(FromText(Bad, Problems), Defaults) && Problems.Num() == 1);
	}
	Problems.Reset();
	const TArray<FOsdsBindingSpec> Half = FromText(TEXT("v1;CycleCamera:C=G;NoSuchAction:C=J"), Problems);
	TestTrue(TEXT("one bad part keeps the good one"), MainKey(Half, FindRow(TEXT("CycleCamera"), EDevice::Keyboard)) == EKeys::G && Problems.Num() == 1);
	Problems.Reset();
	TestTrue(TEXT("nothing saved: the defaults, no complaint"), SameTable(FromText(FString(), Problems), Defaults) && Problems.Num() == 0);

	// The whole way, from the file, with its line in the log.
	const FOwnPrefs Prefs;
	OsdsPreferences::SetString(TEXT("controls"), TEXT("v1;CycleCamera:C=NoSuchKey"));
	AddExpectedMessage(TEXT("Saved controls:"), ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, 1);
	Reload();
	TestTrue(TEXT("a broken file gives the defaults"), IsDefault());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsControlsTextsTest, "OSDS.Gameplay.Controls.TextsFollow", OsdsControlsTest::Flags)
bool FOsdsControlsTextsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsControlsTest;
	const FOwnPrefs Prefs;
	using D = EOsdsDriveDevice;
	// As they came, word for word.
	TestEqual(TEXT("stalled, pad"), OsdsDriveHintText::Stalled(D::Pad, true), FString(TEXT("Engine stalled: hold A and press D-pad left to start")));
	TestEqual(TEXT("stalled, keys"), OsdsDriveHintText::Stalled(D::Keyboard, true), FString(TEXT("Engine stalled: hold Shift and press I to start")));
	TestEqual(TEXT("stuck, wheel"), OsdsDriveHintText::Stuck(D::Wheel, true), FString(TEXT("Stuck? Press R on the keyboard to get back on the track")));
	TestEqual(TEXT("go, keys"), OsdsDriveHintText::DriveOff(D::Keyboard), FString(TEXT("W to accelerate  ·  / to go somewhere else")));
	TestEqual(TEXT("menus, pad"), OsdsDriveHintText::Menus(D::Pad), FString(TEXT("Menu: map and settings  ·  D-pad right: tune the car")));

	FString Text;
	auto Key = [&Text](const TCHAR* Action, const FKey& To) { Assign(FindRow(Action, To.IsGamepadKey() ? EDevice::Pad : EDevice::Keyboard), To, Text); };
	Key(TEXT("StartEngine"), EKeys::K);
	Key(TEXT("Recover"), EKeys::Gamepad_LeftThumbstick);
	Key(TEXT("Recover"), EKeys::J);
	Key(TEXT("ThrottleKey"), EKeys::O);
	Key(TEXT("ToggleAtlas"), EKeys::N);
	Key(TEXT("ShiftUp"), EKeys::Gamepad_FaceButton_Top);
	Key(TEXT("Clutch"), EKeys::V);
	SwapAnalog(FindRow(TEXT("ThrottlePad"), EDevice::Pad), Text);
	TestEqual(TEXT("stalled"), OsdsDriveHintText::Stalled(D::Keyboard, true), FString(TEXT("Engine stalled: hold V and press K to start")));
	TestEqual(TEXT("stuck, pad"), OsdsDriveHintText::Stuck(D::Pad, false), FString(TEXT("Stuck? Press Left stick click to get back on the road")));
	TestEqual(TEXT("stuck, wheel"), OsdsDriveHintText::Stuck(D::Wheel, false), FString(TEXT("Stuck? Press J on the keyboard to get back on the road")));
	TestTrue(TEXT("go, keys"), OsdsDriveHintText::DriveOff(D::Keyboard).StartsWith(TEXT("O to accelerate")));
	TestTrue(TEXT("go, pad"), OsdsDriveHintText::DriveOff(D::Pad).StartsWith(TEXT("LT to accelerate")));
	TestTrue(TEXT("menus"), OsdsDriveHintText::Menus(D::Keyboard).StartsWith(TEXT("N: map")));
	TestTrue(TEXT("manual, pad"), OsdsDriveHintText::Manual(D::Pad, false).Contains(TEXT("Y for first gear")));
	TestTrue(TEXT("race hints"), OsdsRaceMenu::ClosedHint(false).Contains(TEXT("N, then Race")) && OsdsRaceMenu::ClosedHint(true).Contains(TEXT("Menu, then Race")));
	TestEqual(TEXT("a text with no key stays"), Fill(TEXT("No {key here")), FString(TEXT("No {key here")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsControlsRowsTest, "OSDS.Gameplay.Controls.EveryActionHasARow", OsdsControlsTest::Flags)
bool FOsdsControlsRowsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsControlsTest;
	const TArray<FOsdsBindingSpec>& Defaults = UOsdsInputConfig::Bindings();
	TArray<int32> Uses;
	Uses.SetNumZeroed(Defaults.Num());
	TSet<FString> Words[2];
	for (int32 r = 0; r < Rows().Num(); ++r)
	{
		const FRow& R = Rows()[r];
		for (const int32 Slot : R.Slots) ++Uses[Slot];
		TestTrue(FString::Printf(TEXT("%s has plain words"), *R.Action.ToString()), !R.Words.IsEmpty() && !R.Short.IsEmpty() && R.Words.Len() <= 34 && !RowKeys(r).IsEmpty());
		bool bTwice = false;
		Words[static_cast<int32>(R.Device)].Add(R.Words, &bTwice);
		TestFalse(FString::Printf(TEXT("'%s' is there once"), *R.Words), bTwice);
	}
	for (int32 i = 0; i < Uses.Num(); ++i) TestEqual(FString::Printf(TEXT("%s on %s is on one row"), *Defaults[i].Action.ToString(), *Defaults[i].Key.ToString()), Uses[i], 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsControlsPageTest, "OSDS.Gameplay.Controls.PageWithThePadOnly", OsdsControlsTest::Flags)
bool FOsdsControlsPageTest::RunTest(const FString& Parameters)
{
	using namespace OsdsControlsTest;
	TestTrue(TEXT("a row in Settings, which the start screen opens too"), SOsdsPauseMenu::Rows(3).ContainsByPredicate([](const SOsdsPauseMenu::FRowInfo& R)
		{ return R.Row == EOsdsMenuRow::Controls && R.Kind == SOsdsPauseMenu::EKind::Action; }));
	if (!FSlateApplication::IsInitialized())
	{
		AddWarning(TEXT("No Slate application: the page needs one"));
		return true;
	}
	const FOwnPrefs Prefs;
	int32 Back = 0, Cards = 0;
	const TSharedRef<SOsdsControlsPage> Page = SNew(SOsdsControlsPage).bPad(true).OnBack_Lambda([&Back]() { ++Back; }).OnShowCard_Lambda([&Cards]() { ++Cards; });
	auto Press = [&Page](const FKey& Key, bool bRepeat = false) { Page->OnKeyDown(FGeometry(), FKeyEvent(Key, FModifierKeysState(), 0, bRepeat, 0, 0)); };
	auto GoTo = [&Page, &Press](int32 Line) { for (int32 i = 0; i < Page->NumLines() && Page->GetSelectedLine() != Line; ++i) Press(EKeys::Gamepad_DPad_Down); return Page->GetSelectedLine() == Line; };

	// Down goes through every line of both sides; LB and RB turn the side.
	for (const EDevice Device : { EDevice::Pad, EDevice::Keyboard })
	{
		TestTrue(TEXT("the side"), Page->GetView() == Device);
		TSet<int32> Seen;
		for (int32 i = 0; i < Page->NumLines(); ++i)
		{
			Seen.Add(Page->GetSelectedLine());
			TestFalse(TEXT("each line says what A does"), Page->GetStatus().IsEmpty());
			Press(EKeys::Gamepad_DPad_Down);
		}
		TestEqual(TEXT("every line is reached"), Seen.Num(), Page->NumLines());
		for (int32 r = 0; r < Rows().Num(); ++r) if (Rows()[r].Device == Device) TestTrue(FString::Printf(TEXT("%s has a line"), *Rows()[r].Words), Seen.Contains(r));
		TestTrue(TEXT("the look stick has its line, on the controller's side only"), Seen.Contains(SOsdsControlsPage::LineLook) == (Device == EDevice::Pad));
		TestTrue(TEXT("the last two"), Seen.Contains(SOsdsControlsPage::LineReset) && Seen.Contains(SOsdsControlsPage::LineCard));
		Press(EKeys::Gamepad_RightShoulder);
	}
	TestTrue(TEXT("RB comes round"), Page->GetView() == EDevice::Pad);

	// Change a button: choose, press the new one; the hold of either changes nothing more.
	const int32 Camera = FindRow(TEXT("CycleCamera"), EDevice::Pad), Shift = FindRow(TEXT("ShiftUp"), EDevice::Pad);
	TestTrue(TEXT("to the camera"), GoTo(Camera));
	Press(EKeys::Gamepad_FaceButton_Bottom);
	Press(EKeys::Gamepad_FaceButton_Bottom, true);
	TestTrue(TEXT("it waits"), Page->IsWaiting() && MainKey(Table(), Camera) == EKeys::Gamepad_FaceButton_Top);
	Press(EKeys::Gamepad_Special_Right);
	TestTrue(TEXT("the Menu button is refused and it goes on waiting"), Page->IsWaiting() && Back == 0 && Page->GetStatus().Contains(TEXT("always opens the menu")));
	Press(EKeys::K);
	Press(EKeys::Gamepad_RightTrigger);
	TestTrue(TEXT("a key or a trigger is not a button"), Page->IsWaiting() && MainKey(Table(), Camera) == EKeys::Gamepad_FaceButton_Top);
	Press(EKeys::Gamepad_RightShoulder);
	TestTrue(TEXT("RB is the camera, Y the gear"), !Page->IsWaiting() && Page->GetView() == EDevice::Pad && MainKey(Table(), Camera) == EKeys::Gamepad_RightShoulder
		&& MainKey(Table(), Shift) == EKeys::Gamepad_FaceButton_Top);
	TestTrue(FString::Printf(TEXT("and it says so ('%s')"), *Page->GetStatus()), Page->GetStatus().Contains(TEXT("Gear up")));

	// Five seconds, or Esc: nothing changed.
	Press(EKeys::Gamepad_FaceButton_Bottom);
	Page->Advance(SOsdsControlsPage::WaitSeconds - 0.5f);
	TestTrue(TEXT("still waits"), Page->IsWaiting());
	Page->Advance(1.f);
	TestFalse(TEXT("gives up after 5 s"), Page->IsWaiting());
	Press(EKeys::Gamepad_FaceButton_Bottom);
	Press(EKeys::Escape);
	TestTrue(TEXT("Esc only stops the wait"), !Page->IsWaiting() && Back == 0 && MainKey(Table(), Camera) == EKeys::Gamepad_RightShoulder);

	// The triggers swap at once; the menu line does nothing.
	const int32 Go = FindRow(TEXT("ThrottlePad"), EDevice::Pad), Menu = FindRow(TEXT("ToggleAtlas"), EDevice::Pad);
	GoTo(Go);
	Press(EKeys::Gamepad_FaceButton_Bottom);
	TestTrue(TEXT("go is on the left trigger"), !Page->IsWaiting() && MainKey(Table(), Go) == EKeys::Gamepad_LeftTriggerAxis);
	GoTo(Menu);
	Press(EKeys::Gamepad_FaceButton_Bottom);
	TestTrue(TEXT("the menu line stays"), !Page->IsWaiting() && MainKey(Table(), Menu) == EKeys::Gamepad_Special_Right);

	// A move key taken and held on does not run off with the list.
	GoTo(Camera);
	Press(EKeys::Gamepad_FaceButton_Bottom);
	Press(EKeys::Gamepad_DPad_Down);
	Press(EKeys::Gamepad_DPad_Down, true);
	TestTrue(TEXT("the line and its words stay"), Page->GetSelectedLine() == Camera && MainKey(Table(), Camera) == EKeys::Gamepad_DPad_Down && Page->GetStatus().Contains(TEXT("Camera is now")));
	// A wrong button does not start the 5 seconds again.
	Press(EKeys::Gamepad_FaceButton_Bottom);
	Page->Advance(3.f);
	Press(EKeys::Gamepad_Special_Right);
	TestTrue(TEXT("refused, still waiting"), Page->IsWaiting());
	Page->Advance(3.f);
	TestFalse(TEXT("over after the first 5 s"), Page->IsWaiting());
	// On the keyboard's side a controller button cancels.
	Press(EKeys::Gamepad_RightShoulder);
	Press(EKeys::Gamepad_FaceButton_Bottom);
	TestTrue(TEXT("a key is asked for"), Page->GetView() == EDevice::Keyboard && Page->IsWaiting());
	Press(EKeys::Gamepad_FaceButton_Right);
	TestTrue(TEXT("B only cancels"), !Page->IsWaiting() && Back == 0 && MainKey(Table(), Page->GetSelectedLine()) == EKeys::W);
	Press(EKeys::Gamepad_LeftShoulder);
	TestTrue(TEXT("back on the controller's side"), Page->GetView() == EDevice::Pad);

	// Put all back: twice, and a move takes the question away.
	GoTo(SOsdsControlsPage::LineReset);
	Press(EKeys::Gamepad_FaceButton_Bottom);
	Press(EKeys::Gamepad_DPad_Down);
	Press(EKeys::Gamepad_DPad_Up);
	Press(EKeys::Gamepad_FaceButton_Bottom);
	TestFalse(TEXT("one press asks"), IsDefault());
	Press(EKeys::Gamepad_FaceButton_Bottom);
	TestTrue(TEXT("the second does it"), IsDefault());
	GoTo(SOsdsControlsPage::LineCard);
	Press(EKeys::Gamepad_FaceButton_Bottom);
	TestEqual(TEXT("the card can be shown again"), Cards, 1);
	Press(EKeys::Gamepad_FaceButton_Right);
	TestEqual(TEXT("B goes back"), Back, 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsControlsCardTest, "OSDS.Gameplay.Controls.FirstDriveCard", OsdsControlsTest::Flags)
bool FOsdsControlsCardTest::RunTest(const FString& Parameters)
{
	using namespace OsdsControlsTest;
	TestTrue(TEXT("a person's first start"), WantsCardFor(TEXT(""), false));
	TestFalse(TEXT("only once"), WantsCardFor(TEXT(""), true));
	for (const TCHAR* Line : { TEXT("-OsdsDriveTest"), TEXT("-OsdsDriveTestPad"), TEXT("-OsdsDriveCapture=x"), TEXT("-OsdsPreflight"), TEXT("-OsdsFilm=x"), TEXT("-OsdsReplay=x.tape"), TEXT("-OsdsPadWalk"),
		TEXT("-OsdsPadReview"), TEXT("-OsdsUiShots=x"), TEXT("-OsdsSoak"), TEXT("-unattended"), TEXT("-nullrhi"), TEXT("-RenderOffScreen"), TEXT("-ExecCmds=\"Automation RunTests OSDS\"") })
	{
		TestFalse(FString::Printf(TEXT("no card with %s"), Line), WantsCardFor(Line, false));
		TestTrue(FString::Printf(TEXT("%s drives with the default keys"), Line), IsTestCommandLine(Line));
	}
	TestFalse(TEXT("a player's own switch keeps the player's keys"), IsTestCommandLine(TEXT("-OsdsWorld -windowed -ResX=1280")));
	const FOwnPrefs Prefs;
	TestFalse(TEXT("never in these tests, even with preferences"), WantsCardNow());
	MarkCardShown();
	TestTrue(TEXT("it is remembered"), OsdsPreferences::GetBool(TEXT("controls_card_shown"), false));

	FString Text;
	Assign(FindRow(TEXT("CycleCamera"), EDevice::Keyboard), EKeys::G, Text);
	for (const EDevice Device : { EDevice::Pad, EDevice::Keyboard })
	{
		const TArray<SOsdsControlsCard::FLine> Lines = SOsdsControlsCard::LinesFor(Device);
		TestTrue(FString::Printf(TEXT("6 to 8 lines (%d)"), Lines.Num()), Lines.Num() >= 6 && Lines.Num() <= 8);
		for (const SOsdsControlsCard::FLine& L : Lines) TestFalse(TEXT("each with its button"), L.Words.IsEmpty() || L.Keys.IsEmpty());
		if (Device == EDevice::Keyboard) TestTrue(TEXT("the player's own keys"), Lines.ContainsByPredicate([](const SOsdsControlsCard::FLine& L) { return L.Words == TEXT("Camera") && L.Keys == TEXT("G"); }));
	}
	if (!FSlateApplication::IsInitialized())
	{
		AddWarning(TEXT("No Slate application: the card needs one"));
		return true;
	}
	const bool bPadBefore = OsdsTheme::IsPadInUse();
	for (const FKey& Key : { EKeys::Gamepad_FaceButton_Bottom, EKeys::Enter })
	{
		int32 Closed = 0;
		OsdsTheme::SetPadInUse(Key.IsGamepadKey());
		const TSharedRef<SOsdsControlsCard> Card = SNew(SOsdsControlsCard).OnClose_Lambda([&Closed]() { ++Closed; });
		auto Press = [&Card](const FKey& K, bool bRepeat) { Card->OnKeyDown(FGeometry(), FKeyEvent(K, FModifierKeysState(), 0, bRepeat, 0, 0)); };
		Press(Key, false);
		TestEqual(TEXT("a press meant for the screen before does not close it"), Closed, 0);
		Card->Advance(1.f);
		Press(Key, true);
		Press(Key.IsGamepadKey() ? EKeys::Gamepad_DPad_Up : EKeys::G, false);
		TestEqual(TEXT("nor a held key, nor another one"), Closed, 0);
		Press(Key, false);
		Press(Key, false);
		TestEqual(TEXT("A or Enter closes it, once"), Closed, 1);

		// The other device's keys are on show: the first press only turns the card to this one's.
		int32 Turned = 0;
		OsdsTheme::SetPadInUse(!Key.IsGamepadKey());
		const TSharedRef<SOsdsControlsCard> Other = SNew(SOsdsControlsCard).OnClose_Lambda([&Turned]() { ++Turned; });
		auto PressOther = [&Other, &Key]() { Other->OnKeyDown(FGeometry(), FKeyEvent(Key, FModifierKeysState(), 0, false, 0, 0)); };
		Other->Advance(1.f);
		PressOther();
		TestEqual(TEXT("the first press of the other device does not close it"), Turned, 0);
		Other->Advance(1.f);
		PressOther();
		TestEqual(TEXT("the second does"), Turned, 1);
	}
	OsdsTheme::SetPadInUse(bPadBefore);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsControlsHeldTest, "OSDS.Gameplay.Controls.HeldEscLeavesTheMenu", OsdsControlsTest::Flags)
bool FOsdsControlsHeldTest::RunTest(const FString& Parameters)
{
	if (!FSlateApplication::IsInitialized())
	{
		AddWarning(TEXT("No Slate application: the menu needs one"));
		return true;
	}
	int32 Closed = 0;
	const TSharedRef<SOsdsPauseMenu> Menu = SNew(SOsdsPauseMenu).GetState_Lambda([]() { return FOsdsMenuState(); }).OnClose_Lambda([&Closed]() { ++Closed; });
	for (const FKey& Key : { EKeys::Escape, EKeys::Tab, EKeys::Gamepad_Special_Right })
	{
		Closed = 0;
		for (int32 i = 0; i < 5; ++i) Menu->OnKeyDown(FGeometry(), FKeyEvent(Key, FModifierKeysState(), 0, true, 0, 0));
		TestEqual(FString::Printf(TEXT("%s held on from opening it does not close it"), *Key.ToString()), Closed, 0);
		Menu->OnKeyDown(FGeometry(), FKeyEvent(Key, FModifierKeysState(), 0, false, 0, 0));
		TestEqual(FString::Printf(TEXT("a new press of %s does"), *Key.ToString()), Closed, 1);
	}
	return true;
}

#endif

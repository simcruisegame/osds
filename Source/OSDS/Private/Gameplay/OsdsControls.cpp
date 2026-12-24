// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsControls.h"

#include "Gameplay/OsdsPreferences.h"
#include "Gameplay/OsdsStartScreen.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsControls, Log, All);

// Inside the namespace, so that nothing here is seen by the other files of a unity build.
namespace OsdsControls
{
namespace
{
	const TCHAR* ControlsKey = TEXT("controls");
	const TCHAR* CardShownKey = TEXT("controls_card_shown");
	const TCHAR* TextVersion = TEXT("v1");

	struct FControlWords
	{
		const TCHAR* Action;
		bool bNegate;
		EGroup Group;
		const TCHAR* Words;
		const TCHAR* Short;
	};

	/** Every action's plain words, in the order of the page. */
	const FControlWords ControlWords[] = {
		{ TEXT("ThrottlePad"), false, EGroup::Drive, TEXT("Go"), TEXT("Go") },
		{ TEXT("ThrottleKey"), false, EGroup::Drive, TEXT("Go"), TEXT("Go") },
		{ TEXT("BrakePad"), false, EGroup::Drive, TEXT("Brake, then reverse"), TEXT("Brake") },
		{ TEXT("BrakeKey"), false, EGroup::Drive, TEXT("Brake, then reverse"), TEXT("Brake") },
		{ TEXT("SteerPad"), false, EGroup::Drive, TEXT("Steer"), TEXT("Steer") },
		{ TEXT("SteerKey"), true, EGroup::Drive, TEXT("Steer left"), TEXT("Steer left") },
		{ TEXT("SteerKey"), false, EGroup::Drive, TEXT("Steer right"), TEXT("Steer right") },
		{ TEXT("FullBrake"), false, EGroup::Drive, TEXT("Full brake"), TEXT("Full brake") },
		{ TEXT("ParkingBrake"), false, EGroup::Drive, TEXT("Handbrake"), TEXT("Handbrake") },
		{ TEXT("Recover"), false, EGroup::Drive, TEXT("Back on the road (hold: restart)"), TEXT("Back on the road") },
		{ TEXT("ShiftUp"), false, EGroup::Gears, TEXT("Gear up"), TEXT("Gear up") },
		{ TEXT("ShiftDown"), false, EGroup::Gears, TEXT("Gear down"), TEXT("Gear down") },
		{ TEXT("Clutch"), false, EGroup::Gears, TEXT("Clutch (hold to shift yourself)"), TEXT("Clutch") },
		{ TEXT("ToggleTransmission"), false, EGroup::Gears, TEXT("Automatic or manual"), TEXT("Auto / manual") },
		{ TEXT("StartEngine"), false, EGroup::Gears, TEXT("Start a stalled engine"), TEXT("Start engine") },
		{ TEXT("CycleCamera"), false, EGroup::View, TEXT("Camera"), TEXT("Camera") },
		{ TEXT("CycleHud"), false, EGroup::View, TEXT("HUD: Off, Glance or Full"), TEXT("HUD") },
		{ TEXT("MinimapIn"), false, EGroup::View, TEXT("Map closer"), TEXT("Map closer") },
		{ TEXT("MinimapOut"), false, EGroup::View, TEXT("Map wider"), TEXT("Map wider") },
		{ TEXT("CycleLens"), false, EGroup::View, TEXT("Lens (how wide you see)"), TEXT("Lens") },
		{ TEXT("ToggleLights"), false, EGroup::View, TEXT("Headlights"), TEXT("Headlights") },
		{ TEXT("CycleWipers"), false, EGroup::View, TEXT("Wipers"), TEXT("Wipers") },
		{ TEXT("TogglePhysics"), false, EGroup::View, TEXT("Physics view (forces on the car)"), TEXT("Physics view") },
		{ TEXT("ToggleStats"), false, EGroup::View, TEXT("Frame rate"), TEXT("Frame rate") },
		{ TEXT("ToggleAtlas"), false, EGroup::Menu, TEXT("Menu"), TEXT("Menu") },
		{ TEXT("FindPlace"), false, EGroup::Menu, TEXT("Find a place"), TEXT("Find a place") },
		{ TEXT("Tuning"), false, EGroup::Menu, TEXT("Tune the car"), TEXT("Tune the car") },
		{ TEXT("ToggleSound"), false, EGroup::Menu, TEXT("Sound on or off"), TEXT("Sound") },
	};

	bool IsTriggerAxis(const FKey& Key) { return Key == EKeys::Gamepad_LeftTriggerAxis || Key == EKeys::Gamepad_RightTriggerAxis; }
	bool IsSteerAxis(const FKey& Key) { return Key == EKeys::Gamepad_LeftX || Key == EKeys::Gamepad_RightX; }

	/** The controller's buttons a player can choose. Not the Menu button, and not the triggers' and sticks' button events. */
	bool IsPadButton(const FKey& Key)
	{
		static const TSet<FKey> Buttons = {
			EKeys::Gamepad_FaceButton_Bottom, EKeys::Gamepad_FaceButton_Right, EKeys::Gamepad_FaceButton_Left, EKeys::Gamepad_FaceButton_Top,
			EKeys::Gamepad_LeftShoulder, EKeys::Gamepad_RightShoulder, EKeys::Gamepad_DPad_Up, EKeys::Gamepad_DPad_Down, EKeys::Gamepad_DPad_Left,
			EKeys::Gamepad_DPad_Right, EKeys::Gamepad_Special_Left, EKeys::Gamepad_LeftThumbstick, EKeys::Gamepad_RightThumbstick,
		};
		return Buttons.Contains(Key);
	}

	/** Keys the game or Windows keeps: Esc (the menu), F9 (records your driving), F11 (full screen), the console, Alt and the Windows keys. */
	bool IsKeptKey(const FKey& Key)
	{
		return Key == EKeys::Escape || Key == EKeys::Gamepad_Special_Right || Key == EKeys::F9 || Key == EKeys::F11 || Key == EKeys::Tilde
			|| Key == EKeys::LeftAlt || Key == EKeys::RightAlt || Key == EKeys::LeftCommand || Key == EKeys::RightCommand;
	}

	bool IsKeyboardKey(const FKey& Key)
	{
		return Key.IsValid() && Key.IsDigital() && !Key.IsGamepadKey() && !Key.IsMouseButton() && !Key.IsTouch() && Key != EKeys::AnyKey
			&& !Key.ToString().StartsWith(TEXT("Virtual_"));
	}

	/** Does Key go in the place that has DefaultKey in the default table? */
	bool Fits(const FKey& DefaultKey, const FKey& Key)
	{
		if (Key == DefaultKey) return true;
		if (IsKeptKey(DefaultKey) || IsKeptKey(Key)) return false;
		if (IsTriggerAxis(DefaultKey)) return IsTriggerAxis(Key);
		if (IsSteerAxis(DefaultKey)) return IsSteerAxis(Key);
		return DefaultKey.IsGamepadKey() ? IsPadButton(Key) : IsKeyboardKey(Key);
	}

	int32 RowOfSlot(int32 Slot)
	{
		return Rows().IndexOfByPredicate([Slot](const FRow& R) { return R.Slots.Contains(Slot); });
	}

	FString RowKeysIn(const TArray<FOsdsBindingSpec>& InTable, int32 Row, bool bMainOnly)
	{
		if (!Rows().IsValidIndex(Row)) return FString();
		const TArray<int32>& Slots = Rows()[Row].Slots;
		// Both Shift keys together are "Shift".
		if (Slots.Num() == 2)
		{
			const FKey A = InTable[Slots[0]].Key, B = InTable[Slots[1]].Key;
			if ((A == EKeys::LeftShift && B == EKeys::RightShift) || (A == EKeys::RightShift && B == EKeys::LeftShift)) return TEXT("Shift");
		}
		if (bMainOnly) return KeyName(InTable[Slots[0]].Key);
		TArray<FString> Names;
		for (const int32 Slot : Slots) Names.Add(KeyName(InTable[Slot].Key));
		return FString::Join(Names, TEXT(" or "));
	}

	TArray<FOsdsBindingSpec> GControlsTable;
	bool GControlsLoaded = false;

	bool IsTestRun()
	{
		// The automation tests have their own rule: OsdsPreferences reads nothing without a folder for the test.
		return !GIsAutomationTesting && IsTestCommandLine(FCommandLine::Get());
	}

	void SaveAndTell()
	{
		if (!IsTestRun()) OsdsPreferences::SetString(ControlsKey, ToText(GControlsTable));
		OnChanged().Broadcast();
	}
}
}

namespace OsdsControls
{
	const TArray<FRow>& Rows()
	{
		static const TArray<FRow> All = []()
		{
			TArray<FRow> Out;
			const TArray<FOsdsBindingSpec>& Defaults = UOsdsInputConfig::Bindings();
			for (const EDevice Device : { EDevice::Keyboard, EDevice::Pad })
			{
				for (const FControlWords& W : ControlWords)
				{
					FRow R;
					R.Action = W.Action;
					R.bNegate = W.bNegate;
					R.Device = Device;
					R.Group = W.Group;
					R.Words = W.Words;
					R.Short = W.Short;
					for (int32 i = 0; i < Defaults.Num(); ++i)
					{
						if (Defaults[i].Action == R.Action && Defaults[i].bNegate == W.bNegate && Defaults[i].Key.IsGamepadKey() == (Device == EDevice::Pad)) R.Slots.Add(i);
					}
					if (R.Slots.Num() > 0) Out.Add(MoveTemp(R));
				}
			}
			return Out;
		}();
		return All;
	}

	const TCHAR* GroupName(EGroup Group)
	{
		switch (Group)
		{
		case EGroup::Drive: return TEXT("Drive");
		case EGroup::Gears: return TEXT("Gears");
		case EGroup::View: return TEXT("Camera and screen");
		default: return TEXT("Menu and help");
		}
	}

	int32 FindRow(FName Action, EDevice Device, bool bNegate)
	{
		return Rows().IndexOfByPredicate([&](const FRow& R) { return R.Action == Action && R.Device == Device && R.bNegate == bNegate; });
	}

	bool IsAnalogRow(int32 Row)
	{
		if (!Rows().IsValidIndex(Row)) return false;
		const FKey Default = UOsdsInputConfig::Bindings()[Rows()[Row].Slots[0]].Key;
		return IsTriggerAxis(Default) || IsSteerAxis(Default);
	}

	bool IsFixedRow(int32 Row)
	{
		return Rows().IsValidIndex(Row) && IsKeptKey(UOsdsInputConfig::Bindings()[Rows()[Row].Slots[0]].Key);
	}

	FString KeyName(const FKey& Key)
	{
		static const TMap<FKey, FString> Names = {
			{ EKeys::Gamepad_FaceButton_Bottom, TEXT("A") }, { EKeys::Gamepad_FaceButton_Right, TEXT("B") },
			{ EKeys::Gamepad_FaceButton_Left, TEXT("X") }, { EKeys::Gamepad_FaceButton_Top, TEXT("Y") },
			{ EKeys::Gamepad_LeftShoulder, TEXT("LB") }, { EKeys::Gamepad_RightShoulder, TEXT("RB") },
			{ EKeys::Gamepad_LeftTriggerAxis, TEXT("LT") }, { EKeys::Gamepad_RightTriggerAxis, TEXT("RT") },
			{ EKeys::Gamepad_LeftX, TEXT("Left stick") }, { EKeys::Gamepad_RightX, TEXT("Right stick") },
			{ EKeys::Gamepad_LeftThumbstick, TEXT("Left stick click") }, { EKeys::Gamepad_RightThumbstick, TEXT("Right stick click") },
			{ EKeys::Gamepad_DPad_Up, TEXT("D-pad up") }, { EKeys::Gamepad_DPad_Down, TEXT("D-pad down") },
			{ EKeys::Gamepad_DPad_Left, TEXT("D-pad left") }, { EKeys::Gamepad_DPad_Right, TEXT("D-pad right") },
			{ EKeys::Gamepad_Special_Left, TEXT("View") }, { EKeys::Gamepad_Special_Right, TEXT("Menu") },
			{ EKeys::Up, TEXT("Up arrow") }, { EKeys::Down, TEXT("Down arrow") }, { EKeys::Left, TEXT("Left arrow") }, { EKeys::Right, TEXT("Right arrow") },
			{ EKeys::SpaceBar, TEXT("Space") }, { EKeys::Slash, TEXT("/") }, { EKeys::Equals, TEXT("=") }, { EKeys::Hyphen, TEXT("-") },
			{ EKeys::LeftBracket, TEXT("[") }, { EKeys::RightBracket, TEXT("]") }, { EKeys::Backslash, TEXT("\\") }, { EKeys::Semicolon, TEXT(";") },
		};
		if (const FString* Found = Names.Find(Key)) return *Found;
		return Key.GetDisplayName().ToString();
	}

	EAssign AssignIn(TArray<FOsdsBindingSpec>& InTable, int32 Row, const FKey& Key, FString& OutText)
	{
		if (!Rows().IsValidIndex(Row)) return EAssign::WrongKind;
		const FRow& R = Rows()[Row];
		const bool bPadRow = R.Device == EDevice::Pad;
		if (IsFixedRow(Row))
		{
			OutText = TEXT("The Menu button always opens the menu.");
			return EAssign::Reserved;
		}
		if (IsKeptKey(Key))
		{
			OutText = Key == EKeys::Escape || Key == EKeys::Gamepad_Special_Right ? FString::Printf(TEXT("%s always opens the menu. Pick another one."), *KeyName(Key))
				: FString::Printf(TEXT("The game or Windows uses %s. Pick another key."), *KeyName(Key));
			return EAssign::Reserved;
		}
		const int32 Slot = R.Slots[0];
		if (!Fits(UOsdsInputConfig::Bindings()[Slot].Key, Key))
		{
			OutText = !bPadRow ? TEXT("Press a key on the keyboard.") : !Key.IsGamepadKey() ? TEXT("Press a button on the controller.")
				: IsAnalogRow(Row) ? TEXT("This one needs a trigger or a stick.") : TEXT("Sticks and triggers are for driving. Press a button.");
			return EAssign::WrongKind;
		}
		const FKey Old = InTable[Slot].Key;
		if (Old == Key)
		{
			OutText = FString::Printf(TEXT("%s already uses %s."), *R.Short, *KeyName(Key));
			return EAssign::Same;
		}
		const int32 Other = InTable.IndexOfByPredicate([&Key](const FOsdsBindingSpec& S) { return S.Key == Key; });
		InTable[Slot].Key = Key;
		OutText = FString::Printf(TEXT("%s is now %s."), *R.Short, *KeyName(Key));
		if (IsSteerAxis(Key))
		{
			// Hard steering presses the stick in by accident: what was on the look stick's click goes with looking, and the other way round.
			for (int32 i = 0; i < InTable.Num(); ++i)
			{
				const bool bLeft = InTable[i].Key == EKeys::Gamepad_LeftThumbstick;
				if (!bLeft && InTable[i].Key != EKeys::Gamepad_RightThumbstick) continue;
				InTable[i].Key = bLeft ? EKeys::Gamepad_RightThumbstick : EKeys::Gamepad_LeftThumbstick;
				const int32 Moved = RowOfSlot(i);
				if (Rows().IsValidIndex(Moved)) OutText += FString::Printf(TEXT(" %s is now %s."), *Rows()[Moved].Short, *KeyName(InTable[i].Key));
			}
		}
		if (Other == INDEX_NONE) return EAssign::Changed;
		InTable[Other].Key = Old;
		const int32 OtherRow = RowOfSlot(Other);
		if (OtherRow != Row && Rows().IsValidIndex(OtherRow))
		{
			OutText += FString::Printf(TEXT(" %s was %s, which is now %s."), *KeyName(Key), *Rows()[OtherRow].Short, *KeyName(Old));
		}
		return EAssign::Swapped;
	}

	FString ToText(const TArray<FOsdsBindingSpec>& InTable)
	{
		const TArray<FOsdsBindingSpec>& Defaults = UOsdsInputConfig::Bindings();
		FString Out;
		for (int32 i = 0; i < Defaults.Num() && i < InTable.Num(); ++i)
		{
			if (InTable[i].Key == Defaults[i].Key) continue;
			Out += FString::Printf(TEXT(";%s:%s=%s"), *Defaults[i].Action.ToString(), *Defaults[i].Key.ToString(), *InTable[i].Key.ToString());
		}
		return Out.IsEmpty() ? Out : TextVersion + Out;
	}

	TArray<FOsdsBindingSpec> FromText(const FString& Text, TArray<FString>& OutProblems)
	{
		const TArray<FOsdsBindingSpec>& Defaults = UOsdsInputConfig::Bindings();
		TArray<FOsdsBindingSpec> Out = Defaults;
		if (Text.IsEmpty()) return Out;
		TArray<FString> Parts;
		Text.ParseIntoArray(Parts, TEXT(";"));
		if (Parts.Num() == 0 || Parts[0] != TextVersion)
		{
			OutProblems.Add(FString::Printf(TEXT("not a version this game knows: '%s'"), *Text.Left(40)));
			return Out;
		}
		for (int32 p = 1; p < Parts.Num(); ++p)
		{
			FString Place, NewKey, Action, OldKey;
			const bool bRead = Parts[p].Split(TEXT("="), &Place, &NewKey) && Place.Split(TEXT(":"), &Action, &OldKey);
			const int32 Slot = !bRead ? INDEX_NONE : Defaults.IndexOfByPredicate([&](const FOsdsBindingSpec& S) { return S.Action.ToString() == Action && S.Key.ToString() == OldKey; });
			const FKey Key = bRead ? FKey(*NewKey) : FKey();
			if (Slot == INDEX_NONE || !Key.IsValid() || !Fits(Defaults[Slot].Key, Key))
			{
				OutProblems.Add(FString::Printf(TEXT("'%s' is not a control and a key that fits it"), *Parts[p].Left(80)));
				continue;
			}
			Out[Slot].Key = Key;
		}
		// Two actions on one key (a part of a swap was lost): all as they came.
		TSet<FKey> Seen;
		for (const FOsdsBindingSpec& S : Out)
		{
			bool bTwice = false;
			Seen.Add(S.Key, &bTwice);
			if (bTwice)
			{
				OutProblems.Add(FString::Printf(TEXT("%s has two uses; every control is back to its default"), *S.Key.ToString()));
				return Defaults;
			}
		}
		return Out;
	}

	void Reload()
	{
		GControlsLoaded = true;
		GControlsTable = UOsdsInputConfig::Bindings();
		if (!IsTestRun())
		{
			TArray<FString> Problems;
			GControlsTable = FromText(OsdsPreferences::GetString(ControlsKey, FString()), Problems);
			for (const FString& Problem : Problems)
			{
				UE_LOG(LogOsdsControls, Warning, TEXT("Saved controls: %s. The default is used."), *Problem);
			}
		}
		OnChanged().Broadcast();
	}

	const TArray<FOsdsBindingSpec>& Table()
	{
		if (!GControlsLoaded) Reload();
		return GControlsTable;
	}

	EAssign Assign(int32 Row, const FKey& Key, FString& OutText)
	{
		Table();
		const EAssign Result = AssignIn(GControlsTable, Row, Key, OutText);
		if (Result == EAssign::Changed || Result == EAssign::Swapped) SaveAndTell();
		return Result;
	}

	EAssign SwapAnalog(int32 Row, FString& OutText)
	{
		if (!IsAnalogRow(Row)) return EAssign::WrongKind;
		const FKey Now = Table()[Rows()[Row].Slots[0]].Key;
		const FKey Next = Now == EKeys::Gamepad_LeftTriggerAxis ? EKeys::Gamepad_RightTriggerAxis : Now == EKeys::Gamepad_RightTriggerAxis ? EKeys::Gamepad_LeftTriggerAxis
			: Now == EKeys::Gamepad_LeftX ? EKeys::Gamepad_RightX : EKeys::Gamepad_LeftX;
		return Assign(Row, Next, OutText);
	}

	void ResetAll()
	{
		GControlsLoaded = true;
		GControlsTable = UOsdsInputConfig::Bindings();
		SaveAndTell();
	}

	bool IsDefault()
	{
		return ToText(Table()).IsEmpty();
	}

	FSimpleMulticastDelegate& OnChanged()
	{
		static FSimpleMulticastDelegate Changed;
		return Changed;
	}

	FString Name(FName Action, EDevice Device, bool bNegate)
	{
		return RowKeysIn(Table(), FindRow(Action, Device, bNegate), true);
	}

	FString RowKeys(int32 Row)
	{
		return RowKeysIn(Table(), Row, false);
	}

	int32 RowOfKey(const FKey& Key)
	{
		const int32 Slot = Table().IndexOfByPredicate([&Key](const FOsdsBindingSpec& S) { return S.Key == Key; });
		return Slot == INDEX_NONE ? INDEX_NONE : RowOfSlot(Slot);
	}

	FString Fill(const FString& Text)
	{
		FString Out;
		int32 At = 0;
		while (At < Text.Len())
		{
			const int32 Open = Text.Find(TEXT("{"), ESearchCase::CaseSensitive, ESearchDir::FromStart, At);
			const int32 Close = Open == INDEX_NONE ? INDEX_NONE : Text.Find(TEXT("}"), ESearchCase::CaseSensitive, ESearchDir::FromStart, Open);
			if (Close == INDEX_NONE) break;
			Out += Text.Mid(At, Open - At);
			FString Device, Action;
			const FString Token = Text.Mid(Open + 1, Close - Open - 1);
			if (Token.Split(TEXT(":"), &Device, &Action))
			{
				// "{key:SteerKey-}": steer left.
				const bool bNegate = Action.RemoveFromEnd(TEXT("-"));
				Out += Name(FName(*Action), Device == TEXT("pad") ? EDevice::Pad : EDevice::Keyboard, bNegate);
			}
			At = Close + 1;
		}
		return Out + Text.Mid(At);
	}

	bool IsTestCommandLine(const FString& CommandLine)
	{
		// Prefixes: -OsdsDriveTestPad, -OsdsPreflightKmh=..., -ExecCmds=...
		static const TCHAR* TestFlags[] = {
			TEXT("unattended"), TEXT("nullrhi"), TEXT("renderoffscreen"), TEXT("execcmds"), TEXT("testexit"), TEXT("benchmark"),
			TEXT("osdsdrivetest"), TEXT("osdsdrivecapture"), TEXT("osdsdriveperf"), TEXT("osdsshell"), TEXT("osdslatencyprobe"), TEXT("osdspreflight"),
			TEXT("osdscockpittest"), TEXT("osdspadreview"), TEXT("osdspadwalk"), TEXT("osdsuishots"), TEXT("osdshudshots"), TEXT("osdsmapshots"),
			TEXT("osdsreplay"), TEXT("osdssoak"), TEXT("osdslab"), TEXT("osdsfilm"), TEXT("osdsviewcheck"), TEXT("osdsreview"), TEXT("osdsracerobot"),
			TEXT("osdsracebot"), TEXT("osdsrealism"), TEXT("osdsturntable"),
			TEXT("osdsasyncpreflight"), TEXT("osdsstandstilltest"), TEXT("osdsspeedtest"), TEXT("osdscardshots"), TEXT("osdsdriveab"), TEXT("osdsframecheck"),
			TEXT("osdsjetdemo"), TEXT("osdsjettakeofftest"),
		};
		const FString Line = CommandLine.ToLower();
		for (int32 i = 0; i < Line.Len(); ++i)
		{
			const TCHAR Before = i > 0 ? Line[i - 1] : TEXT(' ');
			if (Line[i] != TEXT('-') || !(FChar::IsWhitespace(Before) || Before == TEXT('"') || Before == TEXT('\''))) continue;
			int32 At = i + 1;
			while (At < Line.Len() && Line[At] == TEXT('-')) ++At;
			const FStringView Rest = FStringView(Line).RightChop(At);
			for (const TCHAR* Flag : TestFlags) if (Rest.StartsWith(Flag)) return true;
		}
		return false;
	}

	bool WantsCardFor(const FString& CommandLine, bool bShownBefore)
	{
		// The same launches as the start screen: a person's, with no -Osds switch and no sign of a script.
		return !bShownBefore && !IsTestCommandLine(CommandLine) && OsdsStartScreen::WantsFor(CommandLine);
	}

	bool IsCardForced()
	{
		return !GIsAutomationTesting && FParse::Param(FCommandLine::Get(), TEXT("OsdsControlsCard"));
	}

	bool WantsCardNow()
	{
		if (GIsAutomationTesting || GIsEditor || IsRunningCommandlet() || !FApp::CanEverRender()) return false;
		if (IsCardForced()) return true;
		return !FApp::IsUnattended() && OsdsPreferences::IsEnabled()
			&& WantsCardFor(FCommandLine::Get(), OsdsPreferences::GetBool(CardShownKey, false));
	}

	void MarkCardShown()
	{
		if (!IsTestRun()) OsdsPreferences::SetBool(CardShownKey, true);
	}
}

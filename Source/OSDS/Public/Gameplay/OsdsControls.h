// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Delegates/Delegate.h"
#include "Gameplay/OsdsInputConfig.h"
#include "InputCoreTypes.h"

/**
 * The driving controls as the player has them now: the default table (UOsdsInputConfig::Bindings) with the
 * player's own keys in it. The mapping context, the Controls page, the first-drive card and every text that
 * names a driving key read this one table.
 *
 * A place in the table ("slot") keeps its action, dead zone and direction; only its key changes. A key fits a
 * slot when it is of the same device and kind: a keyboard key for a keyboard slot, a button for a button, a
 * trigger for go and brake, a stick for steering. A key that is taken is swapped, so no action loses its key
 * and no key gets two actions.
 */
namespace OsdsControls
{
	enum class EDevice : uint8 { Keyboard, Pad };
	enum class EGroup : uint8 { Drive, Gears, View, Menu, Count };

	/** One line of the Controls page: an action on a device. */
	struct FRow
	{
		FName Action;
		/** SteerKey is two rows: left (negated) and right. */
		bool bNegate = false;
		EDevice Device = EDevice::Keyboard;
		EGroup Group = EGroup::Drive;
		/** "Back on the road (hold: restart)". */
		FString Words;
		/** The same, shorter, for the pictures. */
		FString Short;
		/** Its places in the table, the main key first. */
		TArray<int32> Slots;
	};

	enum class EAssign : uint8
	{
		/** The row has the key now. */
		Changed,
		/** The row has the key now, and the action that had it has the row's old key. */
		Swapped,
		/** The row had that key already. */
		Same,
		/** The key, or the row, always stays as it is. */
		Reserved,
		/** Not a key of this device, or a trigger or stick for a button (or the other way round). */
		WrongKind,
	};

	// --- Rules on any table (pure, tested without a game) ---

	OSDS_API const TArray<FRow>& Rows();
	OSDS_API const TCHAR* GroupName(EGroup Group);
	/** The index in Rows(), or INDEX_NONE. */
	OSDS_API int32 FindRow(FName Action, EDevice Device, bool bNegate = false);
	/** Go, brake and steer on the controller: a trigger or a stick. */
	OSDS_API bool IsAnalogRow(int32 Row);
	/** The controller's Menu button always opens the menu. */
	OSDS_API bool IsFixedRow(int32 Row);
	/** Give the row's main place this key in Table. OutText: what happened, in plain words. Steering on the other stick
	 *  also changes over the two stick clicks, so the steering stick's click keeps doing what it did. */
	OSDS_API EAssign AssignIn(TArray<FOsdsBindingSpec>& Table, int32 Row, const FKey& Key, FString& OutText);
	/** The keys that differ from the defaults: "v1;CycleCamera:C=G;ToggleLights:L=C". Empty: all as they came. */
	OSDS_API FString ToText(const TArray<FOsdsBindingSpec>& Table);
	/** Read ToText's words. A part that is not known or does not fit keeps the default and is told in OutProblems. */
	OSDS_API TArray<FOsdsBindingSpec> FromText(const FString& Text, TArray<FString>& OutProblems);
	/** A key as a player reads it: "W", "Space", "/", "A", "RT", "D-pad left". */
	OSDS_API FString KeyName(const FKey& Key);

	// --- The player's table ---

	/** The table now. Read from the saved choices the first time; the defaults in a test run. */
	OSDS_API const TArray<FOsdsBindingSpec>& Table();
	/** Change a key at once, and save it. */
	OSDS_API EAssign Assign(int32 Row, const FKey& Key, FString& OutText);
	/** Go or brake: the triggers change places. Steer: the other stick. */
	OSDS_API EAssign SwapAnalog(int32 Row, FString& OutText);
	/** Every key as it came, on both devices. */
	OSDS_API void ResetAll();
	OSDS_API bool IsDefault();
	/** Read the saved choices again (tests). */
	OSDS_API void Reload();
	/** After every change of the table. */
	OSDS_API FSimpleMulticastDelegate& OnChanged();

	/** The main key of an action now, as a player reads it. */
	OSDS_API FString Name(FName Action, EDevice Device, bool bNegate = false);
	/** All keys of a row: "W or Up arrow". */
	OSDS_API FString RowKeys(int32 Row);
	/** What a key does now (a row of its device), or INDEX_NONE. */
	OSDS_API int32 RowOfKey(const FKey& Key);
	/** Puts the keys of now into a text: "{key:ShiftUp}" the keyboard's, "{pad:ShiftUp}" the controller's. */
	OSDS_API FString Fill(const FString& Text);

	/**
	 * Does this command line start a test, a capture or a scripted drive? Those press the default keys, so they
	 * drive with the default table and never save one.
	 */
	OSDS_API bool IsTestCommandLine(const FString& CommandLine);

	// --- The first-drive card ---

	/** Does a launch with this command line show the card, when it was or was not shown before? */
	OSDS_API bool WantsCardFor(const FString& CommandLine, bool bShownBefore);
	/** This run: never in a test; -OsdsControlsCard shows it whatever else is set (it then closes by itself). */
	OSDS_API bool WantsCardNow();
	OSDS_API bool IsCardForced();
	OSDS_API void MarkCardShown();
}

// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsPauseMenu.h"

/** The rows of the start screen, in their order. */
enum class EOsdsStartRow : uint8 { Continue, Update, Race, QuickRace, Season, FreeDrive, RaceTracks, RoadTrip, Logbook, Settings, Credits, Quit };

/**
 * The start screen: the first thing a player sees, over the start place while it loads. This is its one
 * decision (does this launch show it?) and its rows; AOsdsPlayerController::OpenStartScreen puts it up.
 */
namespace OsdsStartScreen
{
	/**
	 * Does a game launched with this command line show the start screen? Only a plain launch by a person:
	 * any -Osds... flag (a start, a car, a test, a capture), any sign of a script (-unattended, -nullrhi,
	 * -RenderOffScreen, -ExecCmds, ...) or a map address with options means no.
	 */
	OSDS_API bool WantsFor(const FString& CommandLine);
	/** WantsFor this run's command line, with the setting on, and not in automation, the editor or a commandlet. */
	OSDS_API bool WantsNow();

	/** The setting (Settings, Start screen): on unless the player turned it off. */
	OSDS_API bool IsEnabled();
	OSDS_API void SetEnabled(bool bEnabled);

	struct FRow
	{
		EOsdsStartRow Row = EOsdsStartRow::Continue;
		SOsdsListMenu::FItem Item;
	};
	/** LastPlace: where the last drive ended, empty on the first run (Continue then reads Drive). CarName: the car it starts in.
	 *  UpdateNotice: "OSDS 4.5.0 is ready. You have 4.4.0.", its own row; empty for none. */
	OSDS_API TArray<FRow> Rows(const FString& LastPlace, const FString& CarName, const FString& UpdateNotice = FString());
	/** The screen itself. */
	OSDS_API TSharedRef<SOsdsListMenu> Build(const TArray<FRow>& Rows, EOsdsStartRow Selected, bool bPad,
		TFunction<void(EOsdsStartRow)> OnChoose, TFunction<void()> OnBack);
}

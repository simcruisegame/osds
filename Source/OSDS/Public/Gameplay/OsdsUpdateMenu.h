// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsPauseMenu.h"
#include "Gameplay/OsdsUpdate.h"

enum class EOsdsUpdateRow : uint8 { Update, Later, WhatsNew, Page, KeepPlaying, Cancel, Install, CheckNow, Back };

/** The update's screen as text and rows; AOsdsPlayerController::OpenUpdate puts it up. */
namespace OsdsUpdateMenu
{
	struct FView
	{
		FString Current;
		EOsdsVersionState State = EOsdsVersionState::NotAsked;
		FOsdsRelease Offer;
		bool bCanUpdate = false;
		EOsdsInstallKind Kind = EOsdsInstallKind::PerUser;
		EOsdsUpdateStep Step = EOsdsUpdateStep::Idle;
		FString Problem;
		/** A race is on that the install would end. */
		bool bInRace = false;
	};
	struct FRow
	{
		EOsdsUpdateRow Row = EOsdsUpdateRow::Back;
		SOsdsListMenu::FItem Item;
	};
	struct FPage
	{
		FString Title;
		/** The line under the title; while something runs, its progress is shown there. */
		FString Help;
		TArray<FRow> Rows;
	};
	OSDS_API FPage Make(const FView& View);
	/** "OSDS 4.5.0 is ready. You have 4.4.0." */
	OSDS_API FString Notice(const FString& Latest, const FString& Current);
	/** The start screen's line for the step the update is at; Offered: the line while nothing has begun. */
	OSDS_API FString StartNote(EOsdsUpdateStep Step, const FString& Version, const FString& Offered);
	/** The one line in a drive when the update is ready or has stopped; empty for the other steps. */
	OSDS_API FString News(EOsdsUpdateStep Step, const FString& Version);
	/** "OSDS 4.4.0": on the start screen, in the pause menu and in Settings. */
	OSDS_API FString VersionText();
}

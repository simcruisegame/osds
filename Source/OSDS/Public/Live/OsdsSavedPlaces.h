// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * How long the places you have driven stay on this PC (Settings, "Keep places for" and "Space for places").
 * A place's map data, photographs and AI-sharpened ground are kept from the last visit: driving there again
 * starts the time again. Only those downloads and pictures are ever removed, and the game makes them again at
 * the next visit; settings, lap times, ghosts and the logbook are somewhere else and are never touched.
 */
namespace OsdsSavedPlaces
{
	constexpr int32 NumKeepChoices = 4;
	/** 7, 30 (the default), 90 days, 0 = for ever. */
	OSDS_API int32 KeepDays(int32 Choice);
	OSDS_API const TCHAR* KeepName(int32 Choice);
	OSDS_API int32 GetKeepChoice();
	OSDS_API void SetKeepChoice(int32 Choice);

	constexpr int32 NumSpaceChoices = 4;
	/** 2, 5 (the default), 10, 20 GB of map data and photographs, and as much again at most for the sharpened pictures. */
	OSDS_API int32 SpaceGB(int32 Choice);
	OSDS_API int32 GetSpaceChoice();
	OSDS_API void SetSpaceChoice(int32 Choice);

	/** Once at the start of the game: tells the map helper the space it has and removes what is past its time, in the background. */
	OSDS_API void Start();
	/** Removes every saved place not used since the game was started, in the background. */
	OSDS_API void ClearAll();
	/** Adds up the space in the background; SizeText shows it when it is known ("1.2 GB"), else empty. */
	OSDS_API void RefreshSize();
	OSDS_API FString SizeText();

	/** A saved file was used: its time starts again. Any thread. */
	OSDS_API void Touch(const FString& File);
	/** Removes the files directly in Folder last used (read or written) before Cutoff (UTC); the number removed. Any thread. */
	OSDS_API int32 RemoveUnused(const FString& Folder, const FDateTime& CutoffUtc);
	/** Removes the files directly in Folder used longest ago until it holds no more than Bytes; what was used since KeepSince stays. Any thread. */
	OSDS_API int32 TrimTo(const FString& Folder, int64 Bytes, const FDateTime& KeepSinceUtc);
	/** The folders that hold saved places: the downloads, then the sharpened pictures. */
	OSDS_API TArray<FString> Folders();
}

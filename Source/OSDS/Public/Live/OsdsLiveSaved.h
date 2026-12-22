// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * Saved live answers (issue #285): a review drive shows the live weather, traffic and sea that a player sees,
 * without asking the public services again on every drive.
 *
 *   -OsdsLiveRecord=<folder>   an answer already saved for the place is used; a missing one is read once and saved
 *   -OsdsLiveReplay=<folder>   only saved answers: no live request leaves the game
 *
 * Both turn the live world on in an unattended run, and neither starts what -OsdsLive starts as well (Overpass,
 * Wikidata). -OsdsNoLive wins over both. One file for each answer, named by its feed, place and time:
 * weather_25.78000_-80.13000_1797856523.json. A new set of answers is a new folder.
 */
namespace OsdsLiveSaved
{
	enum class EMode : uint8 { Off, Record, Replay };

	struct OSDS_API FOptions
	{
		EMode Mode = EMode::Off;
		FString Folder;
	};
	OSDS_API FOptions FromCommandLine(const TCHAR* CommandLine);

	struct OSDS_API FAnswer
	{
		FString File;
		FString Feed;
		double Lat = 0.0;
		double Lon = 0.0;
		FDateTime Utc;
	};

	OSDS_API FString FileName(const FString& Feed, double Lat, double Lon, const FDateTime& Utc);
	/** False for a file that is not a saved answer. */
	OSDS_API bool ParseName(const FString& File, FAnswer& Out);

	/** How far from its own place an answer of this feed still holds (km). */
	OSDS_API double ReachKm(const FString& Feed);
	/** The answer of a feed nearest to a place, within its reach; the newer of two at the same place. Null when there is none. */
	OSDS_API const FAnswer* Nearest(const TArray<FAnswer>& Answers, const FString& Feed, double Lat, double Lon);

	/** Every saved answer in a folder. */
	OSDS_API TArray<FAnswer> List(const FString& Folder);
	/** Writes one answer whole or not at all (any thread). */
	OSDS_API bool Save(const FString& Folder, const FString& File, const FString& Body);
	/**
	 * Is an answer worth keeping? One that was read, or one that says "nothing here" (no sea inland, no US state,
	 * no tide gauge data). An error page is not kept: the next drive would replay it for ever.
	 */
	OSDS_API bool IsWorthKeeping(const FString& Feed, const FString& Body, bool bParsed);
}

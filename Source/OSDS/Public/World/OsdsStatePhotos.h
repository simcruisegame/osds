// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

namespace OsdsGroundSkin { struct FJob; }
struct FOsdsAtlasConfig;

/**
 * Ground photographs sharper than NAIP (4.3): states, counties, cities and NOAA give away their own at 4 to 30 cm a
 * pixel. data/imagery/sources.json lists them, one row each; a new state is a new row.
 *
 * - NAIP is drawn first, exactly as before (OsdsGroundSkin). When a tile is built, the sharpest source whose area
 *   holds the whole tile is asked, then the next one; the picture fades in over NAIP. No tile and no loading screen waits for it.
 * - Few questions at once: three tiles in the drive and one while a place loads, two requests to a host (the row's atOnce),
 *   pictures no larger than the server gives, and none to a host that said "slow down" (OsdsHostPause) or keeps failing.
 * - A picture is judged against the one the tile draws: empty, partly empty, cloudy or winter-brown ones are thrown
 *   away and remembered. A good one is pulled to the drawn one's colours cell by cell, so neighbours from two sources match.
 * - The side of a picture is a power of two that holds the source's own pixels: 4096 for 15 cm. A 7.5 cm source would need
 *   8192, 43 MB of video memory a tile and 2 GB for 49 tiles, too much for an 8 GB card: it is asked for at 4096 too,
 *   about 11 cm a pixel. At 4096 the AI sharpening (OsdsGroundUpscale) is skipped; a 2048 one still gets it.
 *
 * What a tile takes (calculated; the download at 2 bits a pixel, an estimate):
 *   4096 px: 10.7 MB of video memory with its mips (as the AI-sharpened NAIP takes), about 4 MB to download and on disk.
 *   2048 px: 2.7 MB of video memory, about 1 MB to download and on disk.
 */
namespace OsdsStatePhotos
{
	inline constexpr int32 MaxSize = 4096;

	enum class EAccess : uint8 { Export, Tiles, Cog, Zip };

	/** A row of data/imagery/sources.json. */
	struct FSource
	{
		FString Id, Place, Endpoint, Years, Credit, Licence, LicenceUrl, Notice;
		FString Off;                              // why it is not used (empty: it is)
		EAccess Access = EAccess::Export;
		double West = 0.0, South = 0.0, East = 0.0, North = 0.0;
		double Cm = 0.0;                          // a pixel, as it can be got
		int32 Year = 0, Order = 10;
		int32 MaxWidth = 4096, MaxHeight = 4096;  // the largest picture the server gives
		int32 Piece = 0;                          // ask for squares of this many pixels (0: as large as the server gives)
		int32 MaxZoom = 19, AtOnce = 2;
		float Timeout = 40.f;
	};

	OSDS_API bool Parse(const FString& Json, TArray<FSource>& Out, FString& OutError);
	/** The game's list, read once. Any thread. */
	OSDS_API const TArray<FSource>& All();
	OSDS_API bool IsOn();

	// ---- the parts, pure

	/** The sources to ask for a tile, best first: lower order, sharper, newer. Only those whose area holds the whole tile. */
	OSDS_API TArray<int32> Choose(const TArray<FSource>& Sources, const FIntPoint& Tile);
	/** The side of the picture to ask for: 2048 or 4096. */
	OSDS_API int32 PictureSize(const FSource& Source, const FIntPoint& Tile);
	/** One request: a square of the picture. */
	struct FPart { FString Url; FIntPoint At = FIntPoint::ZeroValue; int32 Size = 0; };
	/** The requests for a tile's picture; none for the kinds the map helper reads. */
	OSDS_API TArray<FPart> Plan(const FSource& Source, const FIntPoint& Tile, int32 Size);
	/** The kept picture's name, by source and year: another year's or another source's is never taken for it. */
	OSDS_API FString CacheName(const FSource& Source, const FIntPoint& Tile, int32 Size);
	/** The text kept beside the pictures: who made them, the licence, what we change, and the notice some states want with every copy. */
	OSDS_API FString Note(const FSource& Source);

	enum class EVerdict : uint8 { Good, Empty, PartlyEmpty, Cloudy, Brown };
	OSDS_API const TCHAR* LexToString(EVerdict Verdict);
	/** Photo against Drawn, the picture the tile shows now. BrownLimit: the share of green ground that may be brown before the colours are matched. */
	OSDS_API EVerdict Judge(const TArray<FColor>& Photo, int32 Size, const TArray<FColor>& Drawn, int32 DrawnSize, float BrownLimit);
	/** What is written down for a picture that is not used, with the limit a brown one was judged by. */
	OSDS_API FString RefusalText(EVerdict Verdict, float BrownLimit);
	/** Is that still the answer? A brown one is judged again under a higher limit. */
	OSDS_API bool StaysRefused(const FString& Text, float BrownLimit);
	/** A 2048 px picture over a tile that draws an AI-sharpened 4096 px one (rank 3) waits until it is sharpened too: no step back in between. */
	OSDS_API bool KeepsDrawn(int32 Size, int32 DrawnRank, bool bCanSharpen);

	/** What came of a question. Missing: this source has no picture here; Refused and Failed say nothing about the tile. */
	enum class EGot : uint8 { Good, Missing, Refused, Failed, Stopped };
	/** An answer's meaning (bMoved: it came from another address, which a tile service does for "nothing here"). */
	OSDS_API EGot Classify(const FSource& Source, int32 Code, const TArray<uint8>& Body, bool bRefused, bool bMoved);
	/** May the source be asked now? False while its host is paused, or rests after failing three times in a row. */
	OSDS_API bool MayAsk(const FSource& Source);
	/** Seconds until it may be; 0 or less when it may be now. */
	OSDS_API double SecondsLeft(const FSource& Source);
	/** Counts an answer for that rest. */
	OSDS_API void Heard(const FSource& Source, EGot Got);
	/** Asks the sources in turn until one is good: its index in Sources, else INDEX_NONE. bAgain: one could not answer now, so a later try makes sense. bFailed: one was asked and failed. */
	OSDS_API int32 FirstGood(const TArray<FSource>& Sources, const TArray<int32>& Order, TFunctionRef<EGot(const FSource&)> Ask, bool& bAgain, bool& bFailed);
	/** After a run that found none: over for good, or again In seconds. Three failed tries end it; a run that only met resting hosts is no try and waits for the first of them. */
	struct FRetry { bool bOver = false; int32 Tries = 0; double In = 0.0; };
	OSDS_API FRetry AfterNone(const TArray<FSource>& Sources, const TArray<int32>& Order, bool bAgain, bool bFailed, int32 Tries);

	/** The credit cards of the credits page: every source in use, in texts that fit the card. */
	OSDS_API TArray<FString> Credits(const TArray<FSource>& Sources);

	// ---- in the game

	/** A built tile that may get a sharper photograph. */
	struct FOffer
	{
		FIntPoint Tile = FIntPoint::ZeroValue;
		FString Key;                                               // its texture's
		FString BaseFile;                                          // its basemap photograph
		TSharedPtr<OsdsGroundSkin::FJob, ESPMode::ThreadSafe> Skin;
		TArray<uint8> Lot;                                         // as OsdsGroundUpscale::FSource
		TArray<TArray<FVector2d>> Bays;
		double SideM = 0.0;
	};
	/** True: the sources are asked, and a good picture fades in. False: no source here, or off; nothing is kept. Any thread. */
	OSDS_API bool Offer(FOffer&& Tile, const FOsdsAtlasConfig& Helper);
	/** A source has a picture for the tile: it is drawn, or on its way. */
	OSDS_API bool Holds(const FIntPoint& Tile);
	/** Every frame on the game thread: where the car is (tile coordinates). */
	OSDS_API void SetFocus(const FVector2d& Focus);
	/** The tile is gone. */
	OSDS_API void Drop(const FIntPoint& Tile);
}

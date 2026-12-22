// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

namespace OsdsGroundSkin { struct FJob; }
struct FOsdsAtlasConfig;

/**
 * Ground photographs sharper than NAIP (4.3): states, counties, cities and NOAA give away their own at 4 to 30 cm a
 * pixel. data/imagery/sources.json lists them, one row each; a new state is a new row.
 *
 * - NAIP is drawn first, exactly as before (OsdsGroundSkin). The sharpest source whose area holds the whole tile is asked,
 *   then the next one; the picture fades in over NAIP. No tile and no loading screen waits for it.
 * - A server takes 10 to 18 s to draw a 4096 px picture (Indiana, 2026-12-21), so it is asked for before the tile is built
 *   (Want: the way ahead of the car, or a race track's lap, from the moment the place is known), in the order the car gets
 *   there (Next). The picture waits on the disk as ".new" until its tile is built and it has been judged.
 * - One that cannot be here before the car: a 2048 px one first, where the server gives that much sooner (measured), then the
 *   whole one when nothing on the way ahead is waiting.
 * - A picture on the disk never waits behind a download.
 * - Few questions at once: two tiles, each chosen only when its server has a free place, two requests to a host (the row's atOnce), pictures no larger than the server gives,
 *   and none to a host that said "slow down" (OsdsHostPause) or keeps failing, nor ever to a row that is off.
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
	/** The body is a picture of Size x Size pixels, down to its end mark (header and end only: quick). */
	OSDS_API bool IsWhole(const TArray<uint8>& Body, int32 Size);
	/** May the source be asked now? Never when its row is off; false while its host is paused, or rests after failing three times in a row. */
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

	// ---- in time for the car, pure

	/** The car on a tile: from In to Out, seconds from now. */
	struct FVisit { FIntPoint Tile = FIntPoint::ZeroValue; double In = 0.0, Out = 0.0; };
	/** The tiles a way crosses (tile coordinates), at TilesPerSecond, setting off in StartsIn seconds. */
	OSDS_API TArray<FVisit> Visits(const TArray<FVector2d>& Way, double TilesPerSecond, double StartsIn);
	/** Two laps of a closed course from the car on, the way it faces (Heading zero: the way the course is listed). Empty when the car is over half a tile from it. */
	OSDS_API TArray<FVector2d> LapAhead(const TArray<FVector2d>& Course, const FVector2d& Focus, const FVector2d& Heading);
	/** A tile without its picture. */
	struct FWaiting
	{
		FIntPoint Tile = FIntPoint::ZeroValue;
		double Whole = 15.0, Small = 5.0; // seconds its source takes for each picture
		bool bMaySmall = false;           // the source gives a smaller one, and the tile does not draw it yet
		bool bHasSmall = false;           // it draws the smaller one
	};
	struct FTurn { int32 Index = INDEX_NONE; bool bSmall = false; };
	/**
	 * Which to ask for next. First the way ahead, by when the car gets there and can still see the picture (a tile it will have
	 * left by then counts for its next visit); then the other tiles within Reach of the car, nearest first; last the whole
	 * pictures of tiles that draw a small one. INDEX_NONE: none near enough.
	 */
	OSDS_API FTurn Next(const TArray<FWaiting>& Waiting, const TArray<FVisit>& Ahead, const FVector2d& Focus, double Reach);
	/** Seconds the source takes for a whole or a small picture: the running mean of its answers, 15 and 5 before the first one. */
	OSDS_API double Expect(const FSource& Source, bool bSmall);
	OSDS_API void Took(const FSource& Source, bool bSmall, double Seconds);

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
	/** Ask for the pictures of the way ahead now, built or not. The latest call counts: a tile no longer in it that is not built either is forgotten. */
	OSDS_API void Want(TArray<FVisit>&& Ahead, const FOsdsAtlasConfig& Helper);
	/** Every frame on the game thread: where the car is (tile coordinates). */
	OSDS_API void SetFocus(const FVector2d& Focus);
	/** The tile is gone. */
	OSDS_API void Drop(const FIntPoint& Tile);
	/** The car goes to another place: every tile is gone, and the questions still out give way to the new place's. One already sent may finish; its answer is kept. */
	OSDS_API void Leave();
}

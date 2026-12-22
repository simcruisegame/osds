// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The ground photographs at four times their size (4.3): each near tile's source photograph (OsdsGroundSkin, about
 * 0.45 m a pixel) goes through the AI detail engine's network (Live/OsdsNeuralDetail) and is kept at 4096 px, about
 * 0.11 m a pixel, in BC1 (11 MB of video memory with its mips).
 *
 * - The graphics card works without a rest while the place loads; decoding, colour, checks, mips and block packing
 *   run on other threads beside it. The nearest tiles first. A clock ends it: no tile is started that would end
 *   later than osds.Ground.UpscaleSeconds after the roads are ready. The rest is done slowly on the CPU in the drive.
 * - The network may only add between the photograph's own pixels: averaged back to the photograph's size the result is
 *   the photograph again (colour, tone and every mark in it). Where the 2048 px photograph is here too it is held to that one.
 * - A picture the network got wrong (too far from its source before that correction) is thrown away.
 * - Finished pictures are kept under Saved/NeuralDetail (ADR 0005: by tile, version and source), so a place pays once.
 */
namespace OsdsGroundUpscale
{
	inline constexpr int32 Source = 1024, Scale = 4, Size = Source * Scale;
	/** Goes up when the pictures come out differently: older ones are then made again. */
	inline constexpr int32 Version = 1;

	/** One run of the network: a square window of 3 x W x W floats (0 to 1) in, 3 x 4W x 4W out. */
	using FNetwork = TFunction<bool(const TArray<float>& In, TArray<float>& Out)>;

	/** What a tile's picture is made from. */
	struct FSource
	{
		FIntPoint Tile = FIntPoint::ZeroValue;
		FString Key;                            // the texture's
		FString Small, Sharp;                   // the 1024 px photograph's file and the 2048 px one's (that one may not be here yet)
		TArray<FColor> Base;                    // the basemap photograph whose colours it is pulled to
		int32 BaseSize = 0;
		float Pull = 0.33f;                     // how far (1: all the way, a state's photograph)
		TArray<uint8> Lot;                      // paved lots (OsdsGroundLots), or empty
		TArray<TArray<FVector2d>> Bays;         // mapped parking
		double SideM = 0.0;
		TFunction<void()> OnDrawn;              // game thread: the tile draws it now
		TFunction<bool()> Wanted;               // any thread: false once the tile draws something better or is gone (unset: always wanted)
	};

	OSDS_API bool IsOn();
	OSDS_API double LimitSeconds();

	/** A built tile's photograph: made sharper when its turn comes, then faded in. Any thread. */
	OSDS_API void Offer(FSource&& Job);
	/** The saved picture of a tile, as packed mips; false when there is none. Size 2048 when video memory is short. Any thread. */
	OSDS_API bool LoadSaved(const FSource& Job, TArray<TArray<FColor>>& Mips, int32& OutSize);
	/** Where the car is and will be (tile coordinates): the order of the work. */
	OSDS_API void SetFocus(const FVector2d& Focus, const FVector2d& Ahead);
	/** The roads are ready: the clock runs from now. */
	OSDS_API void StartClock();
	/** Tiles the loading screen still waits for: 0 when nothing more fits in the time, or there is no card to do it on. */
	OSDS_API int32 NumWaiting();
	OSDS_API int32 NumDone();
	OSDS_API double SecondsEach();

	// ---- the parts, pure

	/** The nearest first, those ahead before those behind: the index into Tiles, or INDEX_NONE. */
	OSDS_API int32 PickNext(const TArray<FIntPoint>& Tiles, const FVector2d& Focus, const FVector2d& Ahead);
	/** May a tile that takes Each seconds start Elapsed seconds into a limit? */
	OSDS_API bool Fits(double Elapsed, double Each, double Limit);
	OSDS_API FString CacheName(const FIntPoint& Tile, int32 InVersion, bool bLots, int64 SourceBytes, int64 SourceTicks);
	/** Windows of W input pixels over In (Source square) that overlap by Pad pixels on each side. */
	OSDS_API bool RunWindows(const TArray<FColor>& In, int32 W, int32 Pad, const FNetwork& Network, TArray<TArray<float>>& OutWindows);
	/** The windows faded into each other: one picture, Size square. */
	OSDS_API void JoinWindows(const TArray<TArray<float>>& Windows, int32 W, int32 Pad, TArray<FColor>& Out);
	/** The mean and the worst cell's difference (0 to 255) between Out and In at In's own size; bOk says whether it may be kept. */
	struct FCheck { double Mean = 0.0, Worst = 0.0; bool bOk = false; };
	OSDS_API FCheck Check(const TArray<FColor>& Out, const TArray<FColor>& In);
	/** Out (Size square) goes little further than the photograph's own pixels around, and averages back to Truth (TruthSize square, 1024 or 2048). */
	OSDS_API void HoldTo(TArray<FColor>& Out, const TArray<FColor>& Truth, int32 TruthSize);
	/** BC1 mips. */
	OSDS_API void MakeMips(TArray<FColor>&& Pixels, int32 InSize, TArray<TArray<FColor>>& Mips);

	/** Everything for one tile on this thread, for the offline run (OsdsGroundUpscale commandlet): the photograph as drawn today, and the result. */
	OSDS_API bool MakeNow(const FSource& Job, const FNetwork& Network, int32 W, int32 Pad, TArray<FColor>& OutBefore, TArray<FColor>& OutAfter, FCheck& OutCheck);
}

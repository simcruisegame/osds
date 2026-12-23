// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UWorld;

/**
 * Who uses the video memory: one MEMORY line in the log when loading ends, 30 s into the drive, and at its end.
 *
 * Two lists, because the same byte is in both: by kind (Unreal's own counters; what is left of our program's use is
 * "unknown") and by owner (our own sum over the parts in the world, so "about"). It measures and logs, nothing else.
 *
 * osds.Memory.Line 0: no line. 1: the lines; ray tracing is told apart only in the last one, because asking the renderer
 * for its whole list can hold up a frame. 2: at every line (development builds only).
 */
namespace OsdsMemory
{
	/** What Windows says about our program on this card. The card's whole use is another meter (nvidia-smi). */
	struct FCard
	{
		bool bKnown = false;
		int64 Used = 0;
		int64 Budget = 0;
	};
	/** Game thread. The first call opens the adapter, the rest are cheap; still not for every frame. */
	FCard ReadCard();
	/** The most ReadCard has seen in this run of the game. */
	int64 PeakUsed();

	/** By kind, in bytes. Textures + Buffers + RayTracing + Rest - TooMuch = Used. */
	struct FKinds
	{
		int64 Textures = 0;
		/** Ray tracing is in here when RayTracing is below 0 (not told apart). */
		int64 Buffers = 0;
		int64 RayTracing = -1;
		/** Of our program's use, what no kind names. Never below 0. */
		int64 Rest = 0;
		/** What the kinds count over our program's use: some of it lies in the PC's own memory. */
		int64 TooMuch = 0;
	};
	FKinds Kinds(const FCard& Card, int64 Textures, int64 AllBuffers, int64 RayTracing);

	struct FOwners
	{
		int64 Tiles = 0, Cars = 0, Props = 0, Trees = 0, Other = 0;
	};

	/** The line. RamBytes: our program's use of the PC's memory. */
	FString Line(const TCHAR* When, const FCard& Card, int64 Peak, int64 RamBytes, const FKinds& ByKind, const FOwners& ByOwner);

	/** The loading screen went: a line now, and one 30 s later. */
	void Loaded(UWorld* World);
	/** Once a frame: adds up the owners a little at a time, so the line makes no freeze of its own. */
	void Tick(UWorld* World);
	/** The drive ends, before its world goes. */
	void Ended(UWorld* World);
}

// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * What a start waits for, and when each part was ready: a long loading screen can then say which part held it, and how
 * long it held it alone. Pure: the clock comes from the caller (real seconds).
 */
struct FOsdsStartWait
{
	enum class EGate : uint8 { Tiles, Track, CarModel, TrafficModels, Pictures, Trees, Sharpening, Search, Count };
	static constexpr int32 GateCount = static_cast<int32>(EGate::Count);

	static const TCHAR* Name(EGate Gate)
	{
		static const TCHAR* const Names[] = { TEXT("start tiles"), TEXT("track tiles"), TEXT("the car's model"), TEXT("traffic models"),
			TEXT("car pictures"), TEXT("tree models"), TEXT("sharpening"), TEXT("start search") };
		static_assert(UE_ARRAY_COUNT(Names) == GateCount);
		return Names[static_cast<int32>(Gate)];
	}

	void Begin(double NowS)
	{
		BeganS = NowS;
		for (double& At : AtS) At = -1.0;
	}

	/** Once a frame for each part; one that is not ready any more (the start moved) counts again. */
	void Step(EGate Gate, bool bReady, double NowS)
	{
		double& At = AtS[static_cast<int32>(Gate)];
		if (!bReady) At = -1.0;
		else if (At < 0.0) At = NowS - BeganS;
	}

	/** Seconds after Begin, or -1 when it was not ready (or not part of this start). */
	double ReadyS(EGate Gate) const { return AtS[static_cast<int32>(Gate)]; }

	/** The part that was ready last, and how long nothing but it was missing. Count: none was ready. */
	EGate Last(double& OutAloneS) const
	{
		int32 Best = INDEX_NONE;
		double Before = 0.0;
		for (int32 I = 0; I < GateCount; ++I)
		{
			if (AtS[I] < 0.0) continue;
			if (Best == INDEX_NONE || AtS[I] > AtS[Best])
			{
				if (Best != INDEX_NONE) Before = AtS[Best];
				Best = I;
			}
			else Before = FMath::Max(Before, AtS[I]);
		}
		OutAloneS = Best == INDEX_NONE ? 0.0 : AtS[Best] - Before;
		return Best == INDEX_NONE ? EGate::Count : static_cast<EGate>(Best);
	}

	FString Text() const
	{
		FString Out;
		for (int32 I = 0; I < GateCount; ++I)
		{
			if (AtS[I] >= 0.0) Out += FString::Printf(TEXT("%s%s %.1f s"), Out.IsEmpty() ? TEXT("") : TEXT(", "), Name(static_cast<EGate>(I)), AtS[I]);
		}
		double AloneS = 0.0;
		const EGate Slowest = Last(AloneS);
		if (Slowest != EGate::Count) Out += FString::Printf(TEXT("; LAST: %s, %.1f s alone"), Name(Slowest), AloneS);
		return Out;
	}

	FString Json() const
	{
		FString Out;
		for (int32 I = 0; I < GateCount; ++I)
		{
			if (AtS[I] >= 0.0) Out += FString::Printf(TEXT("%s\"%s\": %.2f"), Out.IsEmpty() ? TEXT("") : TEXT(", "), Name(static_cast<EGate>(I)), AtS[I]);
		}
		return TEXT("{") + Out + TEXT("}");
	}

private:
	double BeganS = 0.0;
	double AtS[GateCount] = { -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0, -1.0 };
};

/** The parts of a start that can be counted, for the loading bar: only what the car really waits for. */
struct FOsdsStartParts
{
	int32 Tiles = 0, TilesTotal = 0;
	int32 Models = 0, ModelsTotal = 0;

	/** A car model's part of the bar beside a tile's (estimate: a tile takes 2 to 7 s on a worker, a light traffic model under 1 s). */
	static constexpr double ModelWeight = 0.3;

	/** 0 to 1; 1 only when every part is there. */
	float Fraction() const
	{
		const double All = TilesTotal + ModelWeight * ModelsTotal;
		if (All <= 0.0) return 0.f;
		return static_cast<float>(FMath::Clamp((Tiles + ModelWeight * Models) / All, 0.0, 1.0));
	}
};

/** The wait for sharper ground photographs, after the roads are there; Enter or A ends it. */
namespace OsdsPhotoWait
{
	/** The start's gate: does the drive still wait for the photographs? SharpenedS: since the clock began, which runs on from place to place. */
	inline bool Holds(bool bRoadsReady, int32 PhotosWaiting, double SharpenedS, double CapS, bool bDriveNow)
	{
		return bRoadsReady && PhotosWaiting > 0 && !bDriveNow && SharpenedS < CapS;
	}
	/** Does the screen say that the drive can begin? Exactly while the gate holds; bHonest false (osds.Start.HonestBar 0): ever since the first sharpening. */
	inline bool OffersDrive(bool bHonest, bool bGateHolds, bool bEverSharpened) { return bHonest ? bGateHolds : bEverSharpened; }
}

namespace OsdsStartCover
{
	/** The loading picture lies over a film shot too, except over one that shows the world being built. */
	inline bool InFilm(bool bSwitch, bool bBuildView) { return bSwitch && !bBuildView; }

	/** What the loading screen is doing, in words. OldTiles: the count for a bar without totals (osds.Start.HonestBar 0). */
	inline FString Doing(const FOsdsStartParts& Parts, int32 OldTiles)
	{
		if (Parts.TilesTotal <= 0) return FString::Printf(TEXT("Building the real roads \u00B7 %d of 9 tiles"), OldTiles);
		if (Parts.Tiles < Parts.TilesTotal) return FString::Printf(TEXT("Building the real roads \u00B7 %d of %d tiles"), Parts.Tiles, Parts.TilesTotal);
		if (Parts.Models < Parts.ModelsTotal) return FString::Printf(TEXT("Preparing the cars \u00B7 %d of %d"), Parts.Models, Parts.ModelsTotal);
		return TEXT("Finding your place on the road");
	}
}

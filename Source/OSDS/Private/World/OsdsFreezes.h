// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/CriticalSection.h"
#include "World/OsdsHitch.h"

/**
 * The last freezes (frames over OsdsHitch::FreezeMs) and the file they go to: Saved/OSDS/freezes.json.
 *
 * The file stays on the PC and is never sent, but a player may attach it to a public report. So it says nothing about
 * where the player drives (no place, no tile number) and nothing about who they are (no path outside the game's folder).
 *
 * All of this is plain data, so tests can feed it made-up times. OsdsHitch.cpp fills it once a frame.
 */
namespace OsdsFreezes
{
	inline constexpr int32 Keep = 32;
	inline constexpr int32 Version = 1;
	inline constexpr int32 MaxBytes = 64 * 1024;

	/** The parts of a frame that say when it was, not what: they are no name of their own. */
	inline constexpr const TCHAR* AfterTickPart = TEXT("after the world's tick (drawing, waiting for the graphics)");
	inline constexpr const TCHAR* OwnShotPart = TEXT("our own screenshot (drawing it, reading it back, saving it)");
	inline constexpr const TCHAR* BeforeTickPart = TEXT("before the world's tick (window, input, frame limit)");
	inline constexpr const TCHAR* InTickPart = TEXT("in the world's tick, no name yet");
	inline constexpr const TCHAR* NotNamedPart = TEXT("not named");

	/** What the game thread was busy with, or whom it waited for. */
	enum class EHolder : uint8 { GameThread, RenderThread, RhiThread, GraphicsCard, Unknown };
	const TCHAR* Name(EHolder Holder);

	struct FFreeze
	{
		/** Which run of the game (its start, UTC) and which drive in it. */
		FString Run;
		int32 Drive = 0;
		FString AtUtc;
		OsdsHitch::EPhase Phase = OsdsHitch::EPhase::Off;
		/** Since this drive's loading began. */
		double SinceStartS = 0.0;
		double FrameMs = 0.0;
		double SpeedKmh = 0.0;
		int32 TilesInWork = 0;

		/** The largest parts of the frame, as in the log. */
		FString Cause;
		/** The largest part is a scope with a name of its own, not "no name yet". */
		bool bNamed = false;
		/** The largest part is the time after the world's tick: drawing, and waiting for the other threads. Its length. */
		bool bAfterTick = false;
		double AfterTickMs = 0.0;

		/** Packages loaded on the game thread, and the last of them (SafeName). */
		int32 Loads = 0;
		FString LastLoad;
		/** Something made the game thread wait for all late loads. When, not how long. */
		bool bFlush = false;
		bool bGarbage = false;
		bool bScreenshot = false;
		/** Our own screenshot is the largest part: left out of the verdict. */
		bool bOwnShot = false;
		uint32 ShadersLeft = 0;

		/** The largest of the frame's end and a few frames after it: these clocks come late. So "at most". */
		double GameMs = 0.0, RenderMs = 0.0, RhiMs = 0.0, GpuMs = 0.0;
		/** How memory moved over the freeze; not set: not known. */
		TOptional<double> VideoStepMb, RamStepMb;

		/** While it is open: frames to go, and the memory before it (bytes, below 0: not known). */
		int32 FramesToGo = 0;
		int64 VideoWas = -1, RamWas = -1;

		/** From the name of the frame's largest part: bNamed and bAfterTick. */
		void SetLargest(const TCHAR* Part);
		void SeeThreads(double Game, double Render, double Rhi, double Gpu);
		EHolder Holder() const;
		/** False: nothing says what it was. The goal is none of these. */
		bool HasCause() const;
		/** One line for the log. */
		FString Text() const;
	};

	/** The newest Keep freezes. Game thread. */
	class FRing
	{
	public:
		FFreeze& Add(FFreeze&& Freeze);
		int32 Num() const { return FMath::Min(Added, Keep); }
		/** 0 is the oldest one kept. */
		FFreeze& At(int32 Index) { return Slots[(Added - Num() + Index) % Keep]; }
		const FFreeze& At(int32 Index) const { return Slots[(Added - Num() + Index) % Keep]; }
		TArray<FFreeze> Copy() const;
	private:
		FFreeze Slots[Keep];
		int32 Added = 0;
	};

	/** A loaded thing's name with nothing of the player in it: a package name, or the part inside the game's folder. */
	FString SafeName(const FString& Raw);

	struct FAbout
	{
		FString Build, Preset, Card;
	};
	/** The freezes as a JSON array. */
	FString JsonArray(TConstArrayView<FFreeze> Freezes);
	/** The whole file: at most MaxBytes, the oldest go first. */
	FString Json(const FAbout& About, TConstArrayView<FFreeze> Freezes);
	/** Reads a file's text. False, and nothing in Out: broken, another version or another build. */
	bool FromJson(const FString& Text, const FString& Build, TArray<FFreeze>& Out);

	FString DefaultFile();

	/** One lock and one running number, so a slow worker never puts older text over newer. Any thread. */
	class FWriter
	{
	public:
		/** Ours after what earlier runs of the same build left in the file. False: not written, and no try after that. */
		bool Save(const FString& File, const FAbout& About, const TArray<FFreeze>& Ours, const FString& Run, int32 Number);
		/** The newest number that needs no more work. */
		int32 Done();
	private:
		FCriticalSection Lock;
		int32 Newest = 0;
		bool bGaveUp = false;
	};
}

// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

/**
 * Hitch attribution: what ran on the game thread in a frame, by name, so that a frame longer than
 * OsdsHitch::LimitMs (50 ms) gets one log line that says where the time went:
 *
 *   HITCH frame 312.4 ms: tile install: collision cook 241.0 ms; tiles evicted x2 38.2 ms; not named 33.2 ms
 *
 * Time with no name of its own says at least when it was: before the world's tick, in it, or after it. Packages loaded on
 * the game thread are counted, with the first one's name: they are what a first use most often waits for.
 *
 * The ledger keeps each phase of a start apart (loading, car placed behind the loading screen, driving): how many
 * freezes, and the longest with its cause (AOsdsGameMode prints it, osds.Start.Report).
 *
 * A frame over FreezeMs (100 ms) also goes into a ring of the last 32 (World/OsdsFreezes.h): how fast the car was, who held
 * the frame up (this thread, the render thread, the RHI thread or the graphics card), how memory moved, one FREEZE line in
 * the log, and Saved/OSDS/freezes.json (osds.Start.FreezeFile). Neither says where the player is.
 *
 * osds.Start.FreezeLog 0: the HITCH line of 4.3 alone, without the packages, the time round the world's tick, the causes and the ring.
 *
 * It only measures and logs. Work off the game thread is not counted (it does not stall the frame).
 * A scope inside another counts once: the outer one keeps only its own time.
 */
namespace OsdsHitch
{
	/** A frame longer than this is a Hitch (ms): three missed frames at 60 fps (estimate of what a driver notices as a stall). */
	inline constexpr double LimitMs = 50.0;

	/** Add time to a name for this frame (game thread only; ignored elsewhere). Count: how many things, for "x3". */
	OSDS_API void Note(const TCHAR* What, double Ms, int32 Count = 1);
	/** The line for a frame of this length from this frame's notes, or empty when the frame is not a Hitch. */
	OSDS_API FString Line(double FrameMs);
	/** What a frame of this length spent its time on, from this frame's notes: its largest parts, and what it loaded. Empty when it is not a Hitch, or with osds.Start.FreezeLog 0. */
	OSDS_API FString Cause(double FrameMs);
	/** The cause of the last frame that ended; empty when it was not a Hitch. */
	OSDS_API const FString& LastCause();
	/** A package was loaded on the game thread in this frame. */
	OSDS_API void NoteLoad(const FString& Package);
	/** Text that is safe inside a JSON string. */
	OSDS_API FString JsonText(const FString& Text);

	/** A frame longer than this is a freeze (ms): the pre-flight's limit (OsdsPreflightRules::HitchMs). */
	inline constexpr double FreezeMs = 100.0;

	enum class EPhase : uint8 { Off, Loading, Covered, Driving, Count };

	/** Every frame since Reset by phase. Pure: the caller gives the lengths. */
	struct OSDS_API FLedger
	{
		struct FPhase
		{
			int32 Frames = 0;
			int32 Over50 = 0;
			int32 Freezes = 0;
			/** Frames held up by our own screenshot: they count as frames, not as freezes. */
			int32 OwnShots = 0;
			double TotalMs = 0.0;
			double LongestMs = 0.0;
			FString LongestCause;
		};
		FPhase Phases[static_cast<int32>(EPhase::Count)];

		void Reset() { *this = FLedger(); }
		void Record(EPhase Phase, double FrameMs, const FString& FrameCause, bool bOwnShot = false);
		/** One line a phase that had frames. */
		TArray<FString> Lines() const;
		/** The same as a JSON array. */
		FString Json() const;
	};
	/** The ledger of this start and drive, and the phase its next frames count in (game thread). */
	OSDS_API FLedger& Ledger();
	OSDS_API void SetPhase(EPhase Phase);
	OSDS_API EPhase GetPhase();

	/** What the freeze log says of the drive (once a frame, game thread). No place: only a speed and a number of tiles. */
	OSDS_API void SetDrive(double SpeedKmh, int32 TilesInWork);
	/** The freezes of this drive that the ring still holds: how many, how many without a cause, and what the log itself costs. Empty with osds.Start.FreezeLog 0. */
	OSDS_API FString FreezesText();
	/** The same freezes as a JSON array, and how many of them have no cause. */
	OSDS_API FString FreezesJson(int32& OutNoCause);
	/** The game or the drive's world goes: write the freeze file here and now, if there is something new. */
	OSDS_API void SaveFreezes();

	/** Forget this frame's notes (the frame's end does it). */
	OSDS_API void Reset();
	/** Hitch lines logged since the start (the watchdog test reads it). */
	OSDS_API int32 Count();

	/** Times a block under a name; What must be a string literal (it is kept by pointer). */
	struct OSDS_API FScope
	{
		explicit FScope(const TCHAR* InWhat, int32 InCount = 1);
		~FScope();
		FScope(const FScope&) = delete;
		FScope& operator=(const FScope&) = delete;
	private:
		const TCHAR* What;
		int32 Num;
		double Start;
		double ChildMs = 0.0;
		FScope* Parent = nullptr;
		bool bActive = false;
	};
}

/** Name the rest of this block for the Hitch line and for Unreal Insights (a string literal). */
#define OSDS_HITCH_SCOPE(Name) \
	TRACE_CPUPROFILER_EVENT_SCOPE_STR(Name); \
	const OsdsHitch::FScope PREPROCESSOR_JOIN(OsdsHitchScope, __LINE__)(TEXT(Name))

// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsHitch.h"

#include "Async/Async.h"
#include "Engine/World.h"
#include "Environment/OsdsGraphics.h"
#include "Gameplay/OsdsVersionCheck.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "Misc/CoreDelegates.h"
#include "RenderTimer.h"
#include "RHI.h"
#include "RHIGlobals.h"
#include "ShaderPipelineCache.h"
#include "UObject/UObjectGlobals.h"
#include "UnrealClient.h"
#include "World/OsdsFreezes.h"
#include "World/OsdsMemoryLine.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsHitch, Display, All);

static TAutoConsoleVariable<int32> CVarFreezeLog(TEXT("osds.Start.FreezeLog"), 1,
	TEXT("1: a long frame says its cause: when in the frame it was, and what was loaded on the game thread, in the log, preflight.json and the start report; 0: the HITCH line of 4.3 alone."));
static TAutoConsoleVariable<int32> CVarFreezeFile(TEXT("osds.Start.FreezeFile"), 1,
	TEXT("1: the last 32 freezes (frames over 100 ms) go to Saved/OSDS/freezes.json: what held them up and how memory moved, never where the car was. The file stays on this PC. 0: no file."));

namespace
{
	/** Game thread only. */
	bool IsFreezeLogOn() { return CVarFreezeLog.GetValueOnGameThread() != 0; }

	struct FOsdsHitchNote
	{
		const TCHAR* What = nullptr;
		double Ms = 0.0;
		int32 Count = 0;
	};
	TArray<FOsdsHitchNote> GNotes;
	OsdsHitch::FScope* GTop = nullptr;
	int32 GHitches = 0;
	double GFrameStart = 0.0;
	double GGcStart = 0.0;
	/** When this frame's game world finished its tick (0: not yet), and the time named by then. */
	double GWorldEnd = 0.0;
	double GNamedAtWorldEnd = 0.0;
	/** When this frame's game world began its tick (0: not yet), and the time named by then. */
	double GWorldStart = 0.0;
	double GNamedAtWorldStart = 0.0;
	/** Packages loaded on the game thread in this frame, and the first of them. */
	int32 GLoads = 0;
	FString GFirstLoad;
	FString GLastLoad;
	/** In this frame: late loads were waited for, garbage was collected, a screenshot was made. */
	bool bFlushed = false;
	bool bCollected = false;
	bool bShot = false;
	FString GLastCause;
	OsdsHitch::FLedger GLedger;
	OsdsHitch::EPhase GPhase = OsdsHitch::EPhase::Off;

	FString LoadsText()
	{
		return GLoads == 0 ? FString() : FString::Printf(TEXT(" loaded on the game thread: %d packages, the first %s;"), GLoads, *GFirstLoad);
	}

	bool Same(const TCHAR* A, const TCHAR* B) { return A == B || FCString::Strcmp(A, B) == 0; }

	double NamedMs()
	{
		double Sum = 0.0;
		for (const FOsdsHitchNote& N : GNotes) Sum += N.Ms;
		return Sum;
	}

	/** This frame's notes and what is left of it, the largest first. */
	TArray<FOsdsHitchNote> Parts(double FrameMs)
	{
		TArray<FOsdsHitchNote> Sorted = GNotes;
		Sorted.Add({ OsdsFreezes::NotNamedPart, FMath::Max(FrameMs - NamedMs(), 0.0), 1 });
		Sorted.StableSort([](const FOsdsHitchNote& A, const FOsdsHitchNote& B) { return A.Ms > B.Ms; });
		return Sorted;
	}

	/** The largest part, and up to two more that are at least a tenth of the frame. */
	FString PartsText(const TArray<FOsdsHitchNote>& Sorted, double FrameMs)
	{
		FString Out;
		for (int32 I = 0; I < FMath::Min(Sorted.Num(), 3); ++I)
		{
			if (I > 0 && Sorted[I].Ms < 0.1 * FrameMs) break;
			Out += FString::Printf(TEXT("%s%s %.0f ms"), I ? TEXT("; ") : TEXT(""), Sorted[I].What, Sorted[I].Ms);
		}
		return Out;
	}

	// The last freezes. All of it belongs to the game thread; a worker gets a copy.
	OsdsFreezes::FRing GRing;
	OsdsFreezes::FWriter GWriter;
	/** A freeze stays open this many frames: the render thread's and the graphics card's times of a long frame come late (estimate). */
	constexpr int32 OpenFrames = 4;
	constexpr double CalmBeforeFileS = 5.0;
	int32 GOpen = 0;
	int32 GFileNumber = 0;
	bool bFileDue = false;
	double GLastFreezeAt = 0.0;
	/** This run of the game and its drives. */
	FString GRun;
	int32 GDrive = 0;
	double GDriveStart = 0.0;
	double GSpeedKmh = 0.0;
	int32 GTilesInWork = 0;
	/** Our program's memory, read once a second and after a freeze (bytes; below 0: not known). */
	int64 GVideo = -1;
	int64 GRam = -1;
	double GMemoryAt = 0.0;
	/** What the ring itself costs. */
	double GOwnS = 0.0;
	int32 GOwnFrames = 0;

	void ReadMemory(double Now)
	{
		GMemoryAt = Now;
		const OsdsMemory::FCard Card = OsdsMemory::ReadCard();
		GVideo = Card.bKnown ? Card.Used : -1;
		const uint64 Ram = FPlatformMemory::GetStats().UsedPhysical;
		GRam = Ram > 0 ? static_cast<int64>(Ram) : -1;
	}

	void Close(OsdsFreezes::FFreeze& Freeze)
	{
		Freeze.FramesToGo = 0;
		--GOpen;
		if (Freeze.VideoWas >= 0 && GVideo >= 0) Freeze.VideoStepMb = (GVideo - Freeze.VideoWas) / 1048576.0;
		if (Freeze.RamWas >= 0 && GRam >= 0) Freeze.RamStepMb = (GRam - Freeze.RamWas) / 1048576.0;
		bFileDue = true;
		UE_LOG(LogOsdsHitch, Display, TEXT("%s"), *Freeze.Text());
	}

	OsdsFreezes::FAbout About()
	{
		return { UOsdsVersionSubsystem::CurrentVersion(), FOsdsGraphics::Name(FOsdsGraphics::Current()), GRHIAdapterName };
	}

	bool IsFreezeFileOn() { return CVarFreezeFile.GetValueOnGameThread() != 0 && !GIsAutomationTesting; }

	/** The end of a frame of a drive: a new freeze into the ring, the open ones followed, the file when it is calm. */
	void FollowFreezes(double Now, double FrameMs, double AfterTickMs, bool bOwnShot, const TArray<FOsdsHitchNote>& Sorted)
	{
		if (FrameMs > OsdsHitch::FreezeMs)
		{
			if (GRun.IsEmpty()) GRun = FDateTime::UtcNow().ToIso8601();
			OsdsFreezes::FFreeze New;
			New.Run = GRun;
			New.Drive = GDrive;
			New.AtUtc = FDateTime::UtcNow().ToIso8601();
			New.Phase = GPhase;
			New.SinceStartS = Now - GDriveStart;
			New.FrameMs = FrameMs;
			New.SpeedKmh = GSpeedKmh;
			New.TilesInWork = GTilesInWork;
			New.Cause = PartsText(Sorted, FrameMs);
			New.SetLargest(Sorted[0].What); // never empty: Parts adds the rest of the frame
			New.AfterTickMs = AfterTickMs;
			New.Loads = GLoads;
			New.LastLoad = OsdsFreezes::SafeName(GLastLoad);
			New.bFlush = bFlushed;
			New.bGarbage = bCollected;
			New.bScreenshot = bShot;
			New.bOwnShot = bOwnShot;
			New.ShadersLeft = FShaderPipelineCache::NumPrecompilesRemaining();
			New.FramesToGo = OpenFrames;
			New.VideoWas = GVideo;
			New.RamWas = GRam;
			GRing.Add(MoveTemp(New));
			++GOpen;
			GLastFreezeAt = Now;
		}
		if (GOpen > 0)
		{
			const double Game = FPlatformTime::ToMilliseconds(GGameThreadTime), Render = FPlatformTime::ToMilliseconds(GRenderThreadTime);
			const double Rhi = FPlatformTime::ToMilliseconds(GRHIThreadTime), Gpu = GDynamicRHI ? FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles()) : 0.0;
			bool bRead = false;
			// The open ones are the newest: a slot is used again only 32 freezes later.
			for (int32 I = FMath::Max(GRing.Num() - OpenFrames - 1, 0); I < GRing.Num(); ++I)
			{
				OsdsFreezes::FFreeze& Freeze = GRing.At(I);
				if (Freeze.FramesToGo == 0) continue;
				Freeze.SeeThreads(Game, Render, Rhi, Gpu);
				if (--Freeze.FramesToGo > 0) continue;
				if (!bRead) ReadMemory(Now);
				bRead = true;
				Close(Freeze);
			}
		}
		else if (Now - GMemoryAt >= 1.0) ReadMemory(Now);

		if (bFileDue && GOpen == 0 && Now - GLastFreezeAt > CalmBeforeFileS)
		{
			bFileDue = false;
			if (IsFreezeFileOn())
			{
				Async(EAsyncExecution::ThreadPool, [File = OsdsFreezes::DefaultFile(), What = About(), Ours = GRing.Copy(), Run = GRun, Number = ++GFileNumber]()
				{
					GWriter.Save(File, What, Ours, Run, Number);
				});
			}
		}
	}

	// The frame's end: one line for a Hitch, then a clean slate. Registered once the engine is up.
	FDelayedAutoRegisterHelper GOsdsHitchRegister(EDelayedRegisterRunPhase::EndOfEngineInit, []()
	{
		GFrameStart = FPlatformTime::Seconds();
		FCoreDelegates::OnEndFrame.AddLambda([]()
		{
			const double Now = FPlatformTime::Seconds();
			// After the world's tick the game thread draws the view and waits for the render thread and the graphics card:
			// what is left of a long frame is then either that, or something in the tick with no name yet.
			double AfterTickMs = 0.0;
			const bool bShotFrame = bShot && IsFreezeLogOn();
			if (GWorldEnd > 0.0)
			{
				AfterTickMs = FMath::Max((Now - GWorldEnd) * 1000.0 - (NamedMs() - GNamedAtWorldEnd), 0.0);
				OsdsHitch::Note(bShotFrame ? OsdsFreezes::OwnShotPart : OsdsFreezes::AfterTickPart, AfterTickMs);
			}
			GWorldStart = GWorldEnd = 0.0;
			const double FrameMs = (Now - GFrameStart) * 1000.0;
			const FString Text = OsdsHitch::Line(FrameMs);
			GLastCause = OsdsHitch::Cause(FrameMs);
			// Only a long frame is worth sorting.
			const bool bLong = FrameMs > OsdsHitch::LimitMs && IsFreezeLogOn();
			const TArray<FOsdsHitchNote> Sorted = bLong ? Parts(FrameMs) : TArray<FOsdsHitchNote>();
			const bool bOwnShot = bLong && bShotFrame && Same(Sorted[0].What, OsdsFreezes::OwnShotPart);
			GLedger.Record(GPhase, FrameMs, GLastCause, bOwnShot);
			if (!Text.IsEmpty())
			{
				++GHitches;
				UE_LOG(LogOsdsHitch, Display, TEXT("%s"), *Text);
			}
			if (GPhase != OsdsHitch::EPhase::Off && IsFreezeLogOn())
			{
				const double Begin = FPlatformTime::Seconds();
				FollowFreezes(Now, FrameMs, AfterTickMs, bOwnShot, Sorted);
				GOwnS += FPlatformTime::Seconds() - Begin;
				++GOwnFrames;
			}
			OsdsHitch::Reset();
			GFrameStart = Now;
		});
		FScreenshotRequest::OnScreenshotRequestProcessed().AddLambda([]() { bShot = true; });
		FCoreDelegates::OnAsyncLoadingFlush.AddLambda([]() { if (IsInGameThread()) bFlushed = true; });
		FWorldDelegates::OnWorldTickStart.AddLambda([](UWorld* World, ELevelTick, float)
		{
			if (!World || !World->IsGameWorld() || GWorldStart > 0.0 || !IsFreezeLogOn()) return;
			GWorldStart = FPlatformTime::Seconds();
			OsdsHitch::Note(OsdsFreezes::BeforeTickPart, FMath::Max((GWorldStart - GFrameStart) * 1000.0 - NamedMs(), 0.0));
			GNamedAtWorldStart = NamedMs();
		});
		FCoreDelegates::OnSyncLoadPackage.AddLambda([](const FString& Package) { OsdsHitch::NoteLoad(Package); });
		FWorldDelegates::OnWorldTickEnd.AddLambda([](UWorld* World, ELevelTick, float)
		{
			if (!World || !World->IsGameWorld()) return;
			GWorldEnd = FPlatformTime::Seconds();
			if (GWorldStart > 0.0)
			{
				OsdsHitch::Note(OsdsFreezes::InTickPart, FMath::Max((GWorldEnd - GWorldStart) * 1000.0 - (NamedMs() - GNamedAtWorldStart), 0.0));
				GWorldStart = GWorldEnd; // a second game world's tick adds only its own time
				GNamedAtWorldStart = NamedMs();
			}
			GNamedAtWorldEnd = NamedMs();
		});
		FCoreUObjectDelegates::GetPreGarbageCollectDelegate().AddLambda([]() { GGcStart = FPlatformTime::Seconds(); });
		FCoreUObjectDelegates::GetPostGarbageCollect().AddLambda([]()
		{
			if (GGcStart > 0.0) OsdsHitch::Note(TEXT("garbage collection"), (FPlatformTime::Seconds() - GGcStart) * 1000.0);
			GGcStart = 0.0;
			bCollected = true;
		});
	});
}

void OsdsHitch::Note(const TCHAR* What, double Ms, int32 Count)
{
	if (!What || !IsInGameThread()) return;
	for (FOsdsHitchNote& N : GNotes)
	{
		if (Same(N.What, What)) { N.Ms += Ms; N.Count += Count; return; }
	}
	GNotes.Add({ What, Ms, Count });
}

FString OsdsHitch::Line(double FrameMs)
{
	if (FrameMs <= LimitMs) return FString();
	TArray<FOsdsHitchNote> Sorted = GNotes;
	Sorted.StableSort([](const FOsdsHitchNote& A, const FOsdsHitchNote& B) { return A.Ms > B.Ms; });
	FString Out = FString::Printf(TEXT("HITCH frame %.1f ms:"), FrameMs);
	double Named = 0.0;
	for (const FOsdsHitchNote& N : Sorted)
	{
		Named += N.Ms;
		// Under 1 ms is not what stalled a 50 ms frame.
		if (N.Ms < 1.0) continue;
		Out += N.Count > 1 ? FString::Printf(TEXT(" %s x%d %.1f ms;"), N.What, N.Count, N.Ms) : FString::Printf(TEXT(" %s %.1f ms;"), N.What, N.Ms);
	}
	Out += LoadsText();
	Out += FString::Printf(TEXT(" not named %.1f ms"), FMath::Max(FrameMs - Named, 0.0));
	return Out;
}

FString OsdsHitch::Cause(double FrameMs)
{
	if (FrameMs <= LimitMs || !IsFreezeLogOn()) return FString();
	FString Out = PartsText(Parts(FrameMs), FrameMs);
	if (GLoads > 0) Out += FString::Printf(TEXT("; loaded on the game thread: %d packages, the first %s"), GLoads, *GFirstLoad);
	return Out;
}

const FString& OsdsHitch::LastCause()
{
	return GLastCause;
}

void OsdsHitch::NoteLoad(const FString& Package)
{
	if (!IsInGameThread() || !IsFreezeLogOn()) return;
	if (GLoads++ == 0) GFirstLoad = OsdsFreezes::SafeName(Package); // it goes to the log, which a player may share
	GLastLoad = Package;
}

FString OsdsHitch::JsonText(const FString& Text)
{
	return Text.Replace(TEXT("\\"), TEXT("/")).Replace(TEXT("\""), TEXT("'")).Replace(TEXT("\r"), TEXT(" ")).Replace(TEXT("\n"), TEXT(" ")).Replace(TEXT("\t"), TEXT(" "));
}

namespace
{
	const TCHAR* PhaseName(int32 Phase)
	{
		static const TCHAR* const Names[] = { TEXT("off"), TEXT("loading"), TEXT("covered"), TEXT("driving") };
		static_assert(UE_ARRAY_COUNT(Names) == static_cast<int32>(OsdsHitch::EPhase::Count));
		return Names[Phase];
	}
}

void OsdsHitch::FLedger::Record(EPhase Phase, double FrameMs, const FString& FrameCause, bool bOwnShot)
{
	if (Phase == EPhase::Off || Phase >= EPhase::Count) return;
	FPhase& P = Phases[static_cast<int32>(Phase)];
	++P.Frames;
	P.TotalMs += FrameMs;
	if (bOwnShot)
	{
		++P.OwnShots;
		return;
	}
	P.Over50 += FrameMs > LimitMs ? 1 : 0;
	P.Freezes += FrameMs > FreezeMs ? 1 : 0;
	if (FrameMs > P.LongestMs)
	{
		P.LongestMs = FrameMs;
		P.LongestCause = FrameCause;
	}
}

TArray<FString> OsdsHitch::FLedger::Lines() const
{
	TArray<FString> Out;
	for (int32 I = 1; I < static_cast<int32>(EPhase::Count); ++I)
	{
		const FPhase& P = Phases[I];
		if (P.Frames == 0) continue;
		Out.Add(FString::Printf(TEXT("%s: %d frames in %.1f s, %d over 50 ms, %d over 100 ms%s; LONGEST %.0f ms%s"), PhaseName(I), P.Frames, P.TotalMs / 1000.0,
			P.Over50, P.Freezes, P.OwnShots > 0 ? *FString::Printf(TEXT(" (%d of our own screenshots left out)"), P.OwnShots) : TEXT(""), P.LongestMs, P.LongestCause.IsEmpty() ? TEXT("") : *(TEXT(", cause: ") + P.LongestCause)));
	}
	return Out;
}

FString OsdsHitch::FLedger::Json() const
{
	FString Out;
	for (int32 I = 1; I < static_cast<int32>(EPhase::Count); ++I)
	{
		const FPhase& P = Phases[I];
		if (P.Frames == 0) continue;
		Out += FString::Printf(TEXT("%s{\"phase\": \"%s\", \"frames\": %d, \"seconds\": %.1f, \"over_50ms\": %d, \"over_100ms\": %d, \"own_screenshots\": %d, \"longest_ms\": %.0f, \"longest_cause\": \"%s\"}"),
			Out.IsEmpty() ? TEXT("") : TEXT(", "), PhaseName(I), P.Frames, P.TotalMs / 1000.0, P.Over50, P.Freezes, P.OwnShots, P.LongestMs, *JsonText(P.LongestCause));
	}
	return TEXT("[") + Out + TEXT("]");
}

OsdsHitch::FLedger& OsdsHitch::Ledger()
{
	return GLedger;
}

void OsdsHitch::SetPhase(EPhase Phase)
{
	if (Phase == EPhase::Loading && GPhase != EPhase::Loading)
	{
		++GDrive;
		GDriveStart = FPlatformTime::Seconds();
		GOwnS = 0.0;
		GOwnFrames = 0;
	}
	GPhase = Phase;
}

OsdsHitch::EPhase OsdsHitch::GetPhase()
{
	return GPhase;
}

void OsdsHitch::SetDrive(double SpeedKmh, int32 TilesInWork)
{
	GSpeedKmh = SpeedKmh;
	GTilesInWork = TilesInWork;
}

FString OsdsHitch::FreezesText()
{
	if (!IsFreezeLogOn()) return FString();
	int32 Num = 0, NoCause = 0, Shots = 0;
	for (int32 I = 0; I < GRing.Num(); ++I)
	{
		const OsdsFreezes::FFreeze& Freeze = GRing.At(I);
		if (Freeze.Drive != GDrive) continue;
		if (Freeze.bOwnShot) { ++Shots; continue; }
		++Num;
		NoCause += Freeze.HasCause() ? 0 : 1;
	}
	return FString::Printf(TEXT("freezes over 100 ms in the log (the last %d at most): %d, without a cause: %d, our own screenshots left out: %d; the freeze log took %.4f ms a frame"),
		OsdsFreezes::Keep, Num, NoCause, Shots, GOwnFrames > 0 ? GOwnS * 1000.0 / GOwnFrames : 0.0);
}

FString OsdsHitch::FreezesJson(int32& OutNoCause)
{
	OutNoCause = 0;
	TArray<OsdsFreezes::FFreeze> Mine = GRing.Copy();
	Mine.RemoveAll([](const OsdsFreezes::FFreeze& Freeze) { return Freeze.Drive != GDrive; });
	for (const OsdsFreezes::FFreeze& Freeze : Mine) OutNoCause += Freeze.HasCause() ? 0 : 1;
	return OsdsFreezes::JsonArray(Mine);
}

void OsdsHitch::SaveFreezes()
{
	if (GOpen > 0)
	{
		ReadMemory(FPlatformTime::Seconds());
		for (int32 I = 0; I < GRing.Num(); ++I) if (GRing.At(I).FramesToGo > 0) Close(GRing.At(I));
	}
	if (!IsFreezeFileOn() || GRing.Num() == 0) return;
	// A worker may have been asked and not have begun: its number is then older than this one, and it writes nothing.
	if (!bFileDue && GWriter.Done() >= GFileNumber) return;
	bFileDue = false;
	GWriter.Save(OsdsFreezes::DefaultFile(), About(), GRing.Copy(), GRun, ++GFileNumber);
}

void OsdsHitch::Reset()
{
	GNotes.Reset();
	GLoads = 0;
	GFirstLoad.Reset();
	GLastLoad.Reset();
	bFlushed = bCollected = bShot = false;
}

int32 OsdsHitch::Count()
{
	return GHitches;
}

OsdsHitch::FScope::FScope(const TCHAR* InWhat, int32 InCount)
	: What(InWhat), Num(InCount), Start(FPlatformTime::Seconds())
{
	if (!IsInGameThread()) return;
	bActive = true;
	Parent = GTop;
	GTop = this;
}

OsdsHitch::FScope::~FScope()
{
	if (!bActive) return;
	const double Ms = (FPlatformTime::Seconds() - Start) * 1000.0;
	GTop = Parent;
	if (Parent) Parent->ChildMs += Ms;
	Note(What, FMath::Max(Ms - ChildMs, 0.0), Num);
}

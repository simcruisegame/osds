// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsHitch.h"

#include "Engine/World.h"
#include "Misc/CoreDelegates.h"
#include "UObject/UObjectGlobals.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsHitch, Display, All);

namespace
{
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

	double NamedMs()
	{
		double Sum = 0.0;
		for (const FOsdsHitchNote& N : GNotes) Sum += N.Ms;
		return Sum;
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
			if (GWorldEnd > 0.0)
			{
				OsdsHitch::Note(TEXT("after the world's tick (drawing, waiting for the graphics)"), FMath::Max((Now - GWorldEnd) * 1000.0 - (NamedMs() - GNamedAtWorldEnd), 0.0));
			}
			GWorldEnd = 0.0;
			const FString Text = OsdsHitch::Line((Now - GFrameStart) * 1000.0);
			if (!Text.IsEmpty())
			{
				++GHitches;
				UE_LOG(LogOsdsHitch, Display, TEXT("%s"), *Text);
			}
			OsdsHitch::Reset();
			GFrameStart = Now;
		});
		FWorldDelegates::OnWorldTickEnd.AddLambda([](UWorld* World, ELevelTick, float)
		{
			if (!World || !World->IsGameWorld()) return;
			GWorldEnd = FPlatformTime::Seconds();
			GNamedAtWorldEnd = NamedMs();
		});
		FCoreUObjectDelegates::GetPreGarbageCollectDelegate().AddLambda([]() { GGcStart = FPlatformTime::Seconds(); });
		FCoreUObjectDelegates::GetPostGarbageCollect().AddLambda([]()
		{
			if (GGcStart > 0.0) OsdsHitch::Note(TEXT("garbage collection"), (FPlatformTime::Seconds() - GGcStart) * 1000.0);
			GGcStart = 0.0;
		});
	});
}

void OsdsHitch::Note(const TCHAR* What, double Ms, int32 Count)
{
	if (!What || !IsInGameThread()) return;
	for (FOsdsHitchNote& N : GNotes)
	{
		if (N.What == What || FCString::Strcmp(N.What, What) == 0) { N.Ms += Ms; N.Count += Count; return; }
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
	Out += FString::Printf(TEXT(" not named %.1f ms"), FMath::Max(FrameMs - Named, 0.0));
	return Out;
}

void OsdsHitch::Reset()
{
	GNotes.Reset();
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

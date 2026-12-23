// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsFreezes.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace OsdsFreezes
{
	namespace
	{
		const TCHAR* const Phases[] = { TEXT("off"), TEXT("loading"), TEXT("covered"), TEXT("driving") };
		static_assert(UE_ARRAY_COUNT(Phases) == static_cast<int32>(OsdsHitch::EPhase::Count));

		constexpr int32 MaxCause = 300;
		constexpr int32 MaxName = 160;

		const TCHAR* YesNo(bool bYes) { return bYes ? TEXT("true") : TEXT("false"); }
		FString StepJson(const TOptional<double>& Mb) { return Mb.IsSet() ? FString::Printf(TEXT("%.0f"), Mb.GetValue()) : FString(TEXT("\"unknown\"")); }
		FString StepText(const TOptional<double>& Mb) { return Mb.IsSet() ? FString::Printf(TEXT("%+.0f MB"), Mb.GetValue()) : FString(TEXT("unknown")); }

		FString One(const FFreeze& F)
		{
			return FString::Printf(TEXT("{\"run\": \"%s\", \"drive\": %d, \"at_utc\": \"%s\", \"phase\": \"%s\", \"since_start_s\": %.1f, \"frame_ms\": %.0f, \"speed_kmh\": %.0f, \"tiles_in_work\": %d,\n")
				TEXT("   \"cause\": \"%s\", \"named\": %s, \"after_tick\": %s, \"after_tick_ms\": %.0f, \"held_by\": \"%s\", \"has_cause\": %s,\n")
				TEXT("   \"at_most_ms\": {\"game\": %.0f, \"render\": %.0f, \"rhi\": %.0f, \"gpu\": %.0f}, \"video_step_mb\": %s, \"ram_step_mb\": %s,\n")
				TEXT("   \"loads\": %d, \"last_load\": \"%s\", \"load_flush\": %s, \"garbage\": %s, \"screenshot\": %s, \"own_screenshot\": %s, \"shaders_left\": %u}"),
				*OsdsHitch::JsonText(F.Run), F.Drive, *OsdsHitch::JsonText(F.AtUtc), Phases[static_cast<int32>(F.Phase)], F.SinceStartS, F.FrameMs, F.SpeedKmh, F.TilesInWork,
				*OsdsHitch::JsonText(F.Cause.Left(MaxCause)), YesNo(F.bNamed), YesNo(F.bAfterTick), F.AfterTickMs, Name(F.Holder()), YesNo(F.HasCause()),
				F.GameMs, F.RenderMs, F.RhiMs, F.GpuMs, *StepJson(F.VideoStepMb), *StepJson(F.RamStepMb),
				F.Loads, *OsdsHitch::JsonText(F.LastLoad.Left(MaxName)), YesNo(F.bFlush), YesNo(F.bGarbage), YesNo(F.bScreenshot), YesNo(F.bOwnShot), F.ShadersLeft);
		}
	}

	const TCHAR* Name(EHolder Holder)
	{
		switch (Holder)
		{
		case EHolder::GameThread: return TEXT("game thread");
		case EHolder::RenderThread: return TEXT("render thread");
		case EHolder::RhiThread: return TEXT("RHI thread");
		case EHolder::GraphicsCard: return TEXT("graphics card");
		default: return TEXT("not known");
		}
	}

	void FFreeze::SetLargest(const TCHAR* Part)
	{
		auto Is = [Part](const TCHAR* Other) { return FCString::Strcmp(Part, Other) == 0; };
		bAfterTick = Is(AfterTickPart) || Is(OwnShotPart);
		bNamed = !bAfterTick && !Is(BeforeTickPart) && !Is(InTickPart) && !Is(NotNamedPart);
	}

	void FFreeze::SeeThreads(double Game, double Render, double Rhi, double Gpu)
	{
		GameMs = FMath::Max(GameMs, Game);
		RenderMs = FMath::Max(RenderMs, Render);
		RhiMs = FMath::Max(RhiMs, Rhi);
		GpuMs = FMath::Max(GpuMs, Gpu);
	}

	EHolder FFreeze::Holder() const
	{
		if (!bAfterTick) return EHolder::GameThread;
		// Whoever worked for at least half of the wait. The graphics card first: the threads before it may only wait for it.
		const double Enough = 0.5 * AfterTickMs;
		const double Most = FMath::Max3(GpuMs, RhiMs, RenderMs);
		if (Most >= Enough && Most > 0.0)
		{
			return GpuMs >= Most ? EHolder::GraphicsCard : RhiMs >= Most ? EHolder::RhiThread : EHolder::RenderThread;
		}
		// The game thread itself was at work after the tick.
		return GameMs - (FrameMs - AfterTickMs) >= Enough ? EHolder::GameThread : EHolder::Unknown;
	}

	bool FFreeze::HasCause() const
	{
		if (bOwnShot || bNamed) return true;
		const EHolder Who = Holder();
		return Who == EHolder::RenderThread || Who == EHolder::RhiThread || Who == EHolder::GraphicsCard;
	}

	FString FFreeze::Text() const
	{
		FString Out = FString::Printf(TEXT("FREEZE %.0f ms, %s, %.1f s after the start, %.0f km/h, %d tiles in work: %s; held by: %s; at most game %.0f, render %.0f, RHI %.0f, graphics card %.0f ms; video memory %s, RAM %s"),
			FrameMs, Phases[static_cast<int32>(Phase)], SinceStartS, SpeedKmh, TilesInWork, *Cause, Name(Holder()), GameMs, RenderMs, RhiMs, GpuMs, *StepText(VideoStepMb), *StepText(RamStepMb));
		if (Loads > 0) Out += FString::Printf(TEXT("; %d packages loaded on the game thread, the last %s"), Loads, *LastLoad);
		if (bFlush) Out += TEXT("; waited for late loads");
		if (bGarbage) Out += TEXT("; garbage collection");
		if (bScreenshot) Out += bOwnShot ? TEXT("; our own screenshot, not counted") : TEXT("; a screenshot too");
		if (ShadersLeft > 0) Out += FString::Printf(TEXT("; %u shaders still to make"), ShadersLeft);
		if (!HasCause()) Out += TEXT("; NO CAUSE");
		return Out;
	}

	FFreeze& FRing::Add(FFreeze&& Freeze)
	{
		FFreeze& Slot = Slots[Added % Keep];
		Slot = MoveTemp(Freeze);
		++Added;
		return Slot;
	}

	TArray<FFreeze> FRing::Copy() const
	{
		TArray<FFreeze> Out;
		Out.Reserve(Num());
		for (int32 I = 0; I < Num(); ++I) Out.Add(At(I));
		return Out;
	}

	FString SafeName(const FString& Raw)
	{
		const FString Text = Raw.Replace(TEXT("\\"), TEXT("/"));
		if (Text.IsEmpty()) return Text;
		const bool bHome = Text.StartsWith(TEXT("/home/")) || Text.StartsWith(TEXT("/Users/")) || Text.StartsWith(TEXT("//"));
		if (Text.StartsWith(TEXT("/")) && !bHome && !Text.Contains(TEXT(":")) && !Text.Contains(TEXT(".."))) return Text; // a package: /Game/...
		if (Text.Contains(TEXT("/")))
		{
			const FString Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
			FString Full = FPaths::ConvertRelativePathToFull(Text);
			if (Full.StartsWith(Root))
			{
				Full.RightChopInline(Root.Len());
				// What the game saved can carry a place in its name.
				return Full.StartsWith(TEXT("Saved/")) ? FString(TEXT("a saved file")) : Full;
			}
		}
		return TEXT("a file outside the game");
	}

	FString JsonArray(TConstArrayView<FFreeze> Freezes)
	{
		FString Out;
		for (const FFreeze& F : Freezes) Out += (Out.IsEmpty() ? TEXT("\n  ") : TEXT(",\n  ")) + One(F);
		return TEXT("[") + Out + TEXT("]");
	}

	FString Json(const FAbout& About, TConstArrayView<FFreeze> Freezes)
	{
		int32 First = FMath::Max(Freezes.Num() - Keep, 0);
		for (;; ++First)
		{
			const FString Text = FString::Printf(TEXT("{\n \"version\": %d,\n \"build\": \"%s\", \"preset\": \"%s\", \"card\": \"%s\",\n \"freezes\": %s\n}\n"), Version,
				*OsdsHitch::JsonText(About.Build), *OsdsHitch::JsonText(About.Preset), *OsdsHitch::JsonText(About.Card), *JsonArray(Freezes.RightChop(First)));
			if (First >= Freezes.Num() || FTCHARToUTF8(*Text).Length() <= MaxBytes) return Text;
		}
	}

	bool FromJson(const FString& Text, const FString& Build, TArray<FFreeze>& Out)
	{
		Out.Reset();
		TSharedPtr<FJsonObject> Doc;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Doc) || !Doc.IsValid()) return false;
		int32 ItsVersion = 0;
		FString ItsBuild;
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if (!Doc->TryGetNumberField(TEXT("version"), ItsVersion) || ItsVersion != Version || !Doc->TryGetStringField(TEXT("build"), ItsBuild) || ItsBuild != Build
			|| !Doc->TryGetArrayField(TEXT("freezes"), List)) return false;
		for (const TSharedPtr<FJsonValue>& Value : *List)
		{
			const TSharedPtr<FJsonObject>* Found = nullptr;
			if (!Value.IsValid() || !Value->TryGetObject(Found) || !Found->IsValid()) continue;
			const FJsonObject& O = **Found;
			FFreeze F;
			FString Phase;
			O.TryGetStringField(TEXT("run"), F.Run);
			O.TryGetNumberField(TEXT("drive"), F.Drive);
			O.TryGetStringField(TEXT("at_utc"), F.AtUtc);
			O.TryGetStringField(TEXT("phase"), Phase);
			for (int32 I = 0; I < UE_ARRAY_COUNT(Phases); ++I) if (Phase == Phases[I]) F.Phase = static_cast<OsdsHitch::EPhase>(I);
			O.TryGetNumberField(TEXT("since_start_s"), F.SinceStartS);
			O.TryGetNumberField(TEXT("frame_ms"), F.FrameMs);
			O.TryGetNumberField(TEXT("speed_kmh"), F.SpeedKmh);
			O.TryGetNumberField(TEXT("tiles_in_work"), F.TilesInWork);
			O.TryGetStringField(TEXT("cause"), F.Cause);
			O.TryGetBoolField(TEXT("named"), F.bNamed);
			O.TryGetBoolField(TEXT("after_tick"), F.bAfterTick);
			O.TryGetNumberField(TEXT("after_tick_ms"), F.AfterTickMs);
			const TSharedPtr<FJsonObject>* AtMost = nullptr;
			if (O.TryGetObjectField(TEXT("at_most_ms"), AtMost) && AtMost->IsValid())
			{
				(*AtMost)->TryGetNumberField(TEXT("game"), F.GameMs);
				(*AtMost)->TryGetNumberField(TEXT("render"), F.RenderMs);
				(*AtMost)->TryGetNumberField(TEXT("rhi"), F.RhiMs);
				(*AtMost)->TryGetNumberField(TEXT("gpu"), F.GpuMs);
			}
			double Mb = 0.0;
			if (O.TryGetNumberField(TEXT("video_step_mb"), Mb)) F.VideoStepMb = Mb;
			if (O.TryGetNumberField(TEXT("ram_step_mb"), Mb)) F.RamStepMb = Mb;
			O.TryGetNumberField(TEXT("loads"), F.Loads);
			O.TryGetStringField(TEXT("last_load"), F.LastLoad);
			O.TryGetBoolField(TEXT("load_flush"), F.bFlush);
			O.TryGetBoolField(TEXT("garbage"), F.bGarbage);
			O.TryGetBoolField(TEXT("screenshot"), F.bScreenshot);
			O.TryGetBoolField(TEXT("own_screenshot"), F.bOwnShot);
			O.TryGetNumberField(TEXT("shaders_left"), F.ShadersLeft);
			Out.Add(MoveTemp(F));
		}
		return true;
	}

	FString DefaultFile()
	{
		return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("OSDS"), TEXT("freezes.json"));
	}

	bool FWriter::Save(const FString& File, const FAbout& About, const TArray<FFreeze>& Ours, const FString& Run, int32 Number)
	{
		FScopeLock Hold(&Lock);
		if (bGaveUp) return false;
		if (Number <= Newest) return true;
		Newest = Number;
		// What earlier runs left stays, or a player who starts the game again would lose the freeze they want to report.
		TArray<FFreeze> All;
		IFileManager& Files = IFileManager::Get();
		FString Old;
		const int64 OldSize = Files.FileSize(*File);
		if (OldSize > 0 && OldSize <= 4 * MaxBytes && FFileHelper::LoadFileToString(Old, *File, FFileHelper::EHashOptions::None, FILEREAD_Silent)) FromJson(Old, About.Build, All);
		All.RemoveAll([&Run](const FFreeze& F) { return F.Run == Run; });
		All.Append(Ours);
		const FString Temp = FString::Printf(TEXT("%s.%u-%d.tmp"), *File, FPlatformProcess::GetCurrentProcessId(), Number);
		if (FFileHelper::SaveStringToFile(Json(About, All), *Temp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &Files, FILEWRITE_Silent)
			&& Files.Move(*File, *Temp, /*bReplace=*/ true, /*bEvenIfReadOnly=*/ false, /*bAttributes=*/ false, /*bDoNotRetryOrError=*/ true)) return true;
		// A full disk or a locked file: say nothing and leave it alone for the rest of this run.
		Files.Delete(*Temp, false, false, /*bQuiet=*/ true);
		bGaveUp = true;
		return false;
	}

	int32 FWriter::Done()
	{
		FScopeLock Hold(&Lock);
		return bGaveUp ? MAX_int32 : Newest;
	}
}

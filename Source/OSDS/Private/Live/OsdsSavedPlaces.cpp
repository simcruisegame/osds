// Copyright OSDS contributors. All Rights Reserved.

#include "Live/OsdsSavedPlaces.h"

#include "Atlas/OsdsAtlasClient.h"
#include "Gameplay/OsdsPreferences.h"
#include "World/OsdsSavedTiles.h"

#include "Async/Async.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#include <atomic>

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include "Windows/WindowsHWrapper.h"
#include "Windows/HideWindowsPlatformTypes.h"
#endif

namespace OsdsSavedPlaces
{
	namespace
	{
		const TCHAR* const KeepKey = TEXT("keep_places");
		const TCHAR* const SpaceKey = TEXT("places_space");
		std::atomic<int64> SizeBytes{ -1 };
		const FDateTime SessionStartUtc = FDateTime::UtcNow();

		/** The files directly in a folder with the last time each was read or written (UTC). */
		void ForEachFile(const FString& Folder, TFunctionRef<void(const FString&, const FFileStatData&)> Do)
		{
			IFileManager::Get().IterateDirectoryStat(*Folder, [&Do](const TCHAR* File, const FFileStatData& Stat)
			{
				if (!Stat.bIsDirectory) Do(FString(File), Stat);
				return true;
			});
		}

		void SetHelperSpace()
		{
			// The map helper (helper/cache-eviction.mjs) inherits it.
			FPlatformMisc::SetEnvironmentVar(TEXT("OSDS_MAP_CACHE_GB"), *FString::FromInt(SpaceGB(GetSpaceChoice())));
		}

		/** The folders this program fills itself, not the map helper. */
		TArray<FString> MadeHere() { return { FPaths::ProjectSavedDir() / TEXT("NeuralDetail"), OsdsSavedTiles::Folder() }; }

		void RemoveInBackground(const FDateTime& CutoffUtc)
		{
			const TArray<FString> Where = Folders();
			// The map helper keeps the downloads within the space; the sharpened pictures and the finished tiles are ours to keep within it.
			const TArray<FString> Ours = MadeHere();
			const int64 Space = static_cast<int64>(SpaceGB(GetSpaceChoice())) << 30;
			Async(EAsyncExecution::Thread, [Where, Ours, Space, CutoffUtc]()
			{
				int32 Removed = OsdsSavedTiles::RemoveOld(OsdsSavedTiles::Folder());
				if (Removed > 0) UE_LOG(LogTemp, Display, TEXT("Saved places: %d finished tiles of another version removed"), Removed);
				Removed = 0;
				for (const FString& Folder : Where) Removed += RemoveUnused(Folder, CutoffUtc);
				Removed += TrimTo(Ours, Space, SessionStartUtc);
				if (Removed > 0) UE_LOG(LogTemp, Display, TEXT("Saved places: %d files not used since %s removed"), Removed, *CutoffUtc.ToString());
				RefreshSize();
			});
		}
	}

	int32 KeepDays(int32 Choice)
	{
		static const int32 Days[NumKeepChoices] = { 7, 30, 90, 0 };
		return Days[FMath::Clamp(Choice, 0, NumKeepChoices - 1)];
	}

	const TCHAR* KeepName(int32 Choice)
	{
		static const TCHAR* const Names[NumKeepChoices] = { TEXT("7 days"), TEXT("30 days"), TEXT("90 days"), TEXT("Forever") };
		return Names[FMath::Clamp(Choice, 0, NumKeepChoices - 1)];
	}

	int32 GetKeepChoice() { return OsdsPreferences::GetInt(KeepKey, 1, 0, NumKeepChoices - 1); }
	void SetKeepChoice(int32 Choice) { OsdsPreferences::SetInt(KeepKey, FMath::Clamp(Choice, 0, NumKeepChoices - 1)); }

	int32 SpaceGB(int32 Choice)
	{
		static const int32 Sizes[NumSpaceChoices] = { 2, 5, 10, 20 };
		return Sizes[FMath::Clamp(Choice, 0, NumSpaceChoices - 1)];
	}

	int32 GetSpaceChoice() { return OsdsPreferences::GetInt(SpaceKey, 1, 0, NumSpaceChoices - 1); }
	void SetSpaceChoice(int32 Choice)
	{
		OsdsPreferences::SetInt(SpaceKey, FMath::Clamp(Choice, 0, NumSpaceChoices - 1));
		SetHelperSpace();
	}

	TArray<FString> Folders()
	{
		TArray<FString> Out = { FOsdsAtlasConfig::ResolveDefault().CacheDir };
		Out.Append(MadeHere());
		return Out;
	}

	void Start()
	{
		// Checks and captures keep every file: they must not differ from one day to the next.
		static bool bStarted = false;
		if (bStarted || !OsdsPreferences::IsEnabled()) return;
		bStarted = true;
		SetHelperSpace();
		const int32 Days = KeepDays(GetKeepChoice());
		RemoveInBackground(Days > 0 ? FDateTime::UtcNow() - FTimespan::FromDays(Days) : FDateTime::MinValue());
	}

	void ClearAll() { RemoveInBackground(SessionStartUtc); }

	void RefreshSize()
	{
		const TArray<FString> Where = Folders();
		Async(EAsyncExecution::Thread, [Where]()
		{
			int64 Sum = 0;
			for (const FString& Folder : Where) ForEachFile(Folder, [&Sum](const FString&, const FFileStatData& Stat) { Sum += FMath::Max<int64>(Stat.FileSize, 0); });
			SizeBytes = Sum;
		});
	}

	FString SizeText()
	{
		const int64 Bytes = SizeBytes;
		if (Bytes < 0) return FString();
		const double MB = Bytes / 1048576.0;
		return MB >= 1024.0 ? FString::Printf(TEXT("%.1f GB"), MB / 1024.0) : FString::Printf(TEXT("%.0f MB"), MB);
	}

	void Touch(const FString& File)
	{
		// The time of use, not the time of change: a photograph's date is part of its sharpened picture's name, and
		// Windows itself notes a read up to an hour late or not at all.
#if PLATFORM_WINDOWS
		const FString Full = FPaths::ConvertRelativePathToFull(File);
		HANDLE Handle = ::CreateFileW(*Full, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (Handle == INVALID_HANDLE_VALUE) return;
		::FILETIME Now;
		::GetSystemTimeAsFileTime(&Now);
		::SetFileTime(Handle, nullptr, &Now, nullptr);
		::CloseHandle(Handle);
#endif
	}

	void KeepTilesWithinSpace()
	{
		if (!OsdsPreferences::IsEnabled()) return;
		const int64 Space = static_cast<int64>(SpaceGB(GetSpaceChoice())) << 30;
		Async(EAsyncExecution::Thread, [Ours = MadeHere(), Space]() { TrimTo(Ours, Space, SessionStartUtc); });
	}

	int32 TrimTo(const FString& Folder, int64 Bytes, const FDateTime& KeepSinceUtc) { return TrimTo(TArray<FString>{ Folder }, Bytes, KeepSinceUtc); }

	int32 TrimTo(const TArray<FString>& Where, int64 Bytes, const FDateTime& KeepSinceUtc)
	{
		struct FOld { FString File; int64 Size; FDateTime Used; };
		TArray<FOld> Files;
		int64 Sum = 0;
		for (const FString& Folder : Where) ForEachFile(Folder, [&](const FString& File, const FFileStatData& Stat)
		{
			const int64 Size = FMath::Max<int64>(Stat.FileSize, 0);
			Files.Add({ File, Size, FMath::Max(Stat.ModificationTime, Stat.AccessTime) });
			Sum += Size;
		});
		Files.Sort([](const FOld& A, const FOld& B) { return A.Used < B.Used; });
		int32 Removed = 0;
		for (const FOld& F : Files)
		{
			if (Sum <= Bytes || F.Used >= KeepSinceUtc) break;
			if (!IFileManager::Get().Delete(*F.File, false, false, true)) continue;
			Sum -= F.Size;
			++Removed;
		}
		return Removed;
	}

	int32 RemoveUnused(const FString& Folder, const FDateTime& CutoffUtc)
	{
		if (Folder.IsEmpty()) return 0;
		TArray<FString> Old;
		ForEachFile(Folder, [&](const FString& File, const FFileStatData& Stat)
		{
			if (FMath::Max(Stat.ModificationTime, Stat.AccessTime) < CutoffUtc) Old.Add(File);
		});
		int32 Removed = 0;
		for (const FString& File : Old) Removed += IFileManager::Get().Delete(*File, false, false, true) ? 1 : 0;
		return Removed;
	}
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsSavedPlacesTest, "OSDS.Live.SavedPlaces.KeepTime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsSavedPlacesTest::RunTest(const FString& Parameters)
{
	using namespace OsdsSavedPlaces;
	const FString Dir = FPaths::ProjectSavedDir() / TEXT("Automation") / TEXT("SavedPlaces");
	IFileManager::Get().DeleteDirectory(*Dir, false, true);
	const FString A = Dir / TEXT("v-1-2"), B = Dir / TEXT("v-3-4"), Inner = Dir / TEXT("sub") / TEXT("keep");
	for (const FString& F : { A, B, Inner }) FFileHelper::SaveStringToFile(TEXT("x"), *F);
	const FDateTime Now = FDateTime::UtcNow();
	TestEqual(TEXT("nothing used within the time goes"), RemoveUnused(Dir, Now - FTimespan::FromDays(30.0)), 0);
	{
		const FDateTime Changed = Now - FTimespan::FromDays(3.0);
		IFileManager::Get().SetTimeStamp(*B, Changed);
		Touch(B);
		const FFileStatData Stat = IFileManager::Get().GetStatData(*B);
		TestTrue(TEXT("a use is noted"), Stat.AccessTime > Now - FTimespan::FromMinutes(1.0));
		TestTrue(TEXT("and the file's own date stays"), FMath::Abs((Stat.ModificationTime - Changed).GetTotalSeconds()) < 5.0);
		TestEqual(TEXT("within the space nothing goes"), TrimTo(Dir, 1000, Now + FTimespan::FromMinutes(5.0)), 0);
		TestEqual(TEXT("what is in use now stays, full or not"), TrimTo(Dir, 0, Now - FTimespan::FromMinutes(5.0)), 0);
	}
	TestEqual(TEXT("what was last used before the cutoff goes"), RemoveUnused(Dir, Now + FTimespan::FromMinutes(5.0)), 2);
	TestTrue(TEXT("folders inside are left alone"), FPaths::FileExists(Inner));
	TestFalse(TEXT("gone"), FPaths::FileExists(A));
	TestEqual(TEXT("30 days unless the player says otherwise"), KeepDays(1), 30);
	TestEqual(TEXT("for ever is no time"), KeepDays(3), 0);
	// Only places: never the folder of the settings, lap times and ghosts.
	const FString Choices = FPaths::ConvertRelativePathToFull(FPaths::GetPath(OsdsPreferences::Path()));
	for (const FString& Folder : Folders()) TestFalse(TEXT("not the player's own folder"), FPaths::ConvertRelativePathToFull(Folder) == Choices);
	IFileManager::Get().DeleteDirectory(*Dir, false, true);
	return true;
}
#endif

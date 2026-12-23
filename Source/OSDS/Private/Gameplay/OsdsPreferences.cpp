// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsPreferences.h"

#include "Dom/JsonObject.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "HAL/CriticalSection.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "Misc/CommandLine.h"
#include "Misc/Crc.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include "Windows/WindowsHWrapper.h"
#include "Windows/HideWindowsPlatformTypes.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsPreferences, Log, All);

/*
 * The player's settings are never lost:
 * - a file that cannot be understood is kept as preferences.json.old before a new one starts;
 * - a file that cannot be opened is never written over: the new choices wait in memory for the next save;
 * - the new file takes the old one's place in one move, after its bytes are on the disk;
 * - two copies of the game take turns (a lock between programs), so neither drops the other's choice.
 * The log lines name the file only, never its folder: that folder can hold the player's user name.
 */
namespace
{
	/** Tries for a file that another program holds, and the pause between two of them. */
	constexpr int32 ReadTries = 3;
	constexpr int32 MoveTries = 5;
	/** For a read that finds the file locked, until the first give-up. The controls and the wheel setup are read once and saved whole: a short scan at the start must not turn them into the defaults. */
	constexpr int32 FirstReadTries = 5;
	/** After a try that failed: a file that stays locked must cost little time, a short scan of it must not win. */
	constexpr int32 BusyTries = 2;
	constexpr float PauseS = 0.02f;
	/** The longest wait for the other copy of the game. */
	constexpr double LockWaitMs = 200.0;
	/** Far more than any real settings file. */
	constexpr int64 MostBytes = 16 * 1024 * 1024;

	enum class EFile : uint8
	{
		Missing,
		Good,
		Damaged, // opened, but it holds no JSON object
		Locked,  // it is there, but it cannot be opened or read
	};

	/** What this run knows about one settings file (a check's own folder must not mix with the game's). */
	struct FSession
	{
		/** Choices not in the file yet; empty after each good save. */
		TSharedPtr<FJsonObject> Pending;
		/** The last try failed: BusyTries until a save works again. */
		bool bBusy = false;
		bool bSaidLocked = false;
		bool bSaidFailed = false;
		bool bSaidRescued = false;
		bool bMigrationTried = false;
		bool bTidied = false;
	};

	/** Guards Sessions and lets one thread at a time work on the file. Taken before the lock between programs. */
	FCriticalSection Guard;
	TMap<FString, FSession> Sessions;

	FString QaDir()
	{
		return FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_QA_PREFS_DIR"));
	}

	/** One name per file. OsdsPreferencesTests.cpp makes the same name. */
	FString LockName(const FString& File)
	{
		return FString::Printf(TEXT("OsdsPreferences-%08X"), FCrc::StrCrc32(*FPaths::ConvertRelativePathToFull(File).ToLower()));
	}

	EFile ReadOnce(const FString& File, TSharedPtr<FJsonObject>& OutDoc)
	{
		OutDoc.Reset();
		IPlatformFile& Disk = FPlatformFileManager::Get().GetPlatformFile();
		TArray<uint8> Bytes;
		{
			// Not the OpenRead with flags: a packaged game's file layer refuses AllowDelete.
			const TUniquePtr<IFileHandle> In(Disk.OpenRead(*File));
			if (!In) return Disk.FileExists(*File) ? EFile::Locked : EFile::Missing;
			const int64 Size = In->Size();
			if (Size < 0) return EFile::Locked;
			if (Size > MostBytes) return EFile::Damaged;
			Bytes.SetNumUninitialized(static_cast<int32>(Size));
			if (Size > 0 && !In->Read(Bytes.GetData(), Size)) return EFile::Locked;
		}
		if (Bytes.IsEmpty()) return EFile::Damaged;
		FString Text;
		FFileHelper::BufferToString(Text, Bytes.GetData(), Bytes.Num());
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
		if (FJsonSerializer::Deserialize(Reader, OutDoc) && OutDoc.IsValid()) return EFile::Good;
		OutDoc.Reset();
		return EFile::Damaged;
	}

#if PLATFORM_WINDOWS
	FString WindowsPath(const FString& File)
	{
		FString Full = IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*File);
		Full.ReplaceCharInline(TEXT('/'), TEXT('\\'), ESearchCase::CaseSensitive);
		if (Full.Len() < 240 || Full.StartsWith(TEXT("\\\\"))) return Full;
		return TEXT("\\\\?\\") + Full;
	}
#endif

	/**
	 * Puts From in To's place in one move: at every moment To is the old file or the new one. (Unreal's
	 * own replace deletes To first.) False when To is still held after the tries; nothing changed then.
	 */
	bool ReplaceWhole(const FString& To, const FString& From, int32 Tries)
	{
#if PLATFORM_WINDOWS
		const FString WinFrom = WindowsPath(From);
		const FString WinTo = WindowsPath(To);
		for (int32 Try = 1;; ++Try)
		{
			if (::MoveFileExW(*WinFrom, *WinTo, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
			const uint32 Error = ::GetLastError();
			const bool bHeld = Error == ERROR_ACCESS_DENIED || Error == ERROR_SHARING_VIOLATION || Error == ERROR_LOCK_VIOLATION;
			if (!bHeld || Try >= Tries) return false;
			FPlatformProcess::Sleep(PauseS);
		}
#else
		return IFileManager::Get().Move(*To, *From, /*bReplace=*/ true, false, false, /*bDoNotRetryOrError=*/ true);
#endif
	}

	void SayLocked(FSession& S)
	{
		if (!S.bSaidLocked)
		{
			UE_LOG(LogOsdsPreferences, Display, TEXT("preferences.json cannot be opened or replaced now: it stays as it is, and new choices wait in memory for the next save"));
		}
		S.bSaidLocked = true;
		S.bBusy = true;
	}

	/**
	 * With the lock between programs held: looks at a damaged file again (another copy may just have
	 * written a good one) and moves it to .old if it is still damaged. The first .old is kept as .old2.
	 * Never gives Damaged: Missing after the move, Locked when the file could not be moved.
	 */
	EFile SetAside(const FString& File, TSharedPtr<FJsonObject>& OutDoc, int32 Tries)
	{
		const EFile Now = ReadOnce(File, OutDoc);
		if (Now != EFile::Damaged) return Now;
		const FString Old = File + TEXT(".old");
		const FString Older = File + TEXT(".old2");
		if (FPaths::FileExists(Old) && !FPaths::FileExists(Older) && !ReplaceWhole(Older, Old, Tries)) return EFile::Locked;
		if (!ReplaceWhole(Old, File, Tries)) return EFile::Locked;
		UE_LOG(LogOsdsPreferences, Display, TEXT("preferences.json could not be understood: new settings start, the old file is preferences.json.old"));
		return EFile::Missing;
	}

	TArray<FString> Leftovers(const FString& File)
	{
		TArray<FString> Names;
		IFileManager::Get().FindFiles(Names, *(File + TEXT(".*.tmp")), /*Files=*/ true, /*Directories=*/ false);
		for (FString& Name : Names) Name = FPaths::Combine(FPaths::GetPath(File), Name);
		return Names;
	}

	/** No settings file: a crash of an older version between its delete and its move left the new one under a temporary name. */
	void Rescue(FSession& S, const FString& File, TSharedPtr<FJsonObject>& OutDoc)
	{
		FDateTime Newest = FDateTime::MinValue();
		for (const FString& Leftover : Leftovers(File))
		{
			const FDateTime Time = IFileManager::Get().GetTimeStamp(*Leftover);
			TSharedPtr<FJsonObject> Doc;
			if (Time <= Newest || ReadOnce(Leftover, Doc) != EFile::Good) continue;
			Newest = Time;
			OutDoc = Doc;
		}
		if (OutDoc.IsValid() && !S.bSaidRescued)
		{
			S.bSaidRescued = true;
			UE_LOG(LogOsdsPreferences, Display, TEXT("preferences.json was missing: the settings come from its last temporary copy"));
		}
	}

	void AddPending(const FSession& S, FJsonObject& Doc)
	{
		if (!S.Pending.IsValid()) return;
		for (const auto& Pair : S.Pending->Values) Doc.SetField(FString(*Pair.Key), Pair.Value);
	}

	/** Writes the temporary file and makes sure that it is on the disk: else a power cut can leave the new name with no contents. */
	bool WriteTemp(const FString& Temp, const TSharedRef<FJsonObject>& Doc)
	{
		FString Text;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Text);
		if (!FJsonSerializer::Serialize(Doc, Writer)) return false;
		// The same bytes as FFileHelper::SaveStringToFile, which cannot flush: plain text, or UTF-16 when a letter needs it.
		TArray<uint8> Bytes;
		if (FCString::IsPureAnsi(*Text))
		{
			Bytes.Reserve(Text.Len());
			for (const TCHAR C : Text) Bytes.Add(static_cast<uint8>(C));
		}
		else
		{
			const FTCHARToUTF16 Utf16(*Text, Text.Len());
			const uint8 Mark[] = { 0xFF, 0xFE };
			Bytes.Append(Mark, UE_ARRAY_COUNT(Mark));
			Bytes.Append(reinterpret_cast<const uint8*>(Utf16.Get()), Utf16.Length() * static_cast<int32>(sizeof(UTF16CHAR)));
		}
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Temp), true);
		const TUniquePtr<IFileHandle> Out(FPlatformFileManager::Get().GetPlatformFile().OpenWrite(*Temp));
		return Out && Out->Write(Bytes.GetData(), Bytes.Num()) && Out->Flush(/*bFullFlush=*/ true);
	}

	/** Reads the file, adds the waiting choices and writes it, all in one turn. Guard is held. */
	void Save(FSession& S, const FString& File)
	{
		// No turn in time: go on without it, except that a damaged file is then left alone.
		const FSystemWideCriticalSection Turn(LockName(File), FTimespan::FromMilliseconds(LockWaitMs));
		TSharedPtr<FJsonObject> Doc;
		EFile State = ReadOnce(File, Doc);
		for (int32 Try = 1; State == EFile::Locked && Try < (S.bBusy ? BusyTries : ReadTries); ++Try)
		{
			FPlatformProcess::Sleep(PauseS);
			State = ReadOnce(File, Doc);
		}
		if (State == EFile::Damaged) State = Turn.IsValid() ? SetAside(File, Doc, S.bBusy ? BusyTries : MoveTries) : EFile::Locked;
		if (State == EFile::Locked)
		{
			SayLocked(S);
			return;
		}
		if (State == EFile::Missing) Rescue(S, File, Doc);
		if (!Doc.IsValid()) Doc = MakeShared<FJsonObject>();
		OsdsPreferences::MigrateRenamedCarIds(*Doc);
		AddPending(S, *Doc);

		const FString Temp = File + FString::Printf(TEXT(".%u.tmp"), FPlatformProcess::GetCurrentProcessId());
		if (!WriteTemp(Temp, Doc.ToSharedRef()))
		{
			IFileManager::Get().Delete(*Temp, false, false, /*Quiet=*/ true);
			if (!S.bSaidFailed)
			{
				UE_LOG(LogOsdsPreferences, Display, TEXT("The settings could not be written (full disk or read-only folder?): the old file stays, and new choices wait in memory for the next save"));
			}
			S.bSaidFailed = true;
			S.bBusy = true;
			return;
		}
		if (!ReplaceWhole(File, Temp, S.bBusy ? BusyTries : MoveTries))
		{
			IFileManager::Get().Delete(*Temp, false, false, /*Quiet=*/ true);
			SayLocked(S);
			return;
		}
		S.Pending.Reset();
		S.bBusy = S.bSaidLocked = S.bSaidFailed = S.bSaidRescued = false;
		if (S.bTidied) return;
		S.bTidied = true;
		const FDateTime DayAgo = FDateTime::UtcNow() - FTimespan::FromDays(1.0);
		for (const FString& Leftover : Leftovers(File))
		{
			if (IFileManager::Get().GetTimeStamp(*Leftover) < DayAgo) IFileManager::Get().Delete(*Leftover, false, false, /*Quiet=*/ true);
		}
	}

	TSharedRef<FJsonObject> Read()
	{
		const FScopeLock Lock(&Guard);
		const FString File = OsdsPreferences::Path();
		FSession& S = Sessions.FindOrAdd(File);
		TSharedPtr<FJsonObject> Doc;
		EFile State = ReadOnce(File, Doc);
		for (int32 Try = 1; State == EFile::Locked && !S.bBusy && Try < FirstReadTries; ++Try)
		{
			FPlatformProcess::Sleep(PauseS);
			State = ReadOnce(File, Doc);
		}
		if (State == EFile::Damaged)
		{
			const FSystemWideCriticalSection Turn(LockName(File), FTimespan::FromMilliseconds(S.bBusy ? 0.0 : LockWaitMs));
			// One try once it is known to be held: many settings are read in a row, and each would pay the pause.
			State = Turn.IsValid() ? SetAside(File, Doc, S.bBusy ? 1 : MoveTries) : EFile::Locked;
		}
		if (State == EFile::Locked) SayLocked(S);
		if (State == EFile::Missing) Rescue(S, File, Doc);
		if (!Doc.IsValid()) Doc = MakeShared<FJsonObject>();
		if (OsdsPreferences::MigrateRenamedCarIds(*Doc) && !S.bMigrationTried)
		{
			S.bMigrationTried = true;
			Save(S, File);
		}
		AddPending(S, *Doc);
		return Doc.ToSharedRef();
	}

	void Remember(TFunctionRef<void(FJsonObject&)> Choice)
	{
		if (!OsdsPreferences::IsEnabled()) return;
		const FScopeLock Lock(&Guard);
		const FString File = OsdsPreferences::Path();
		FSession& S = Sessions.FindOrAdd(File);
		if (!S.Pending.IsValid()) S.Pending = MakeShared<FJsonObject>();
		Choice(*S.Pending);
		Save(S, File);
	}
}

namespace OsdsPreferences
{
	bool IsEnabled()
	{
		if (!QaDir().IsEmpty()) return true;
		if (GIsAutomationTesting) return false;
		const TCHAR* Cmd = FCommandLine::Get();
		static const TCHAR* QaFlags[] = {
			TEXT("OsdsDriveCapture"), TEXT("OsdsDriveTest"), TEXT("OsdsShellSelfTest"), TEXT("OsdsShellCapture"),
			TEXT("OsdsLab"), TEXT("OsdsLatencyProbe"), TEXT("unattended"),
		};
		for (const TCHAR* Flag : QaFlags)
		{
			if (FParse::Param(Cmd, Flag)) return false;
		}
		FString Ignored;
		return !FParse::Value(Cmd, TEXT("OsdsDrivePerf="), Ignored) && !FParse::Value(Cmd, TEXT("OsdsPreview="), Ignored) &&
			!FParse::Value(Cmd, TEXT("OsdsSoak="), Ignored);
	}

	FString Path()
	{
		const FString Dir = QaDir();
		return FPaths::Combine(Dir.IsEmpty() ? FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("OSDS")) : Dir, TEXT("preferences.json"));
	}

	FString GetString(const FString& Key, const FString& Default)
	{
		FString Value;
		return IsEnabled() && Read()->TryGetStringField(Key, Value) ? Value : Default;
	}

	int32 GetInt(const FString& Key, int32 Default, int32 Min, int32 Max)
	{
		double Value = 0.0;
		return IsEnabled() && Read()->TryGetNumberField(Key, Value) ? FMath::Clamp(FMath::RoundToInt(Value), Min, Max) : Default;
	}

	bool GetBool(const FString& Key, bool Default)
	{
		bool Value = false;
		return IsEnabled() && Read()->TryGetBoolField(Key, Value) ? Value : Default;
	}

	void SetString(const FString& Key, const FString& Value)
	{
		Remember([&](FJsonObject& Doc) { Doc.SetStringField(Key, Value); });
	}

	void SetInt(const FString& Key, int32 Value)
	{
		Remember([&](FJsonObject& Doc) { Doc.SetNumberField(Key, Value); });
	}

	void SetBool(const FString& Key, bool Value)
	{
		Remember([&](FJsonObject& Doc) { Doc.SetBoolField(Key, Value); });
	}

	uint32 CarIdCrc(const FString& CarId)
	{
		const FTCHARToUTF8 Utf8(*CarId);
		return FCrc::MemCrc32(Utf8.Get(), Utf8.Length());
	}

	const TMap<uint32, FString>& RenamedCarIds()
	{
		// The CRC-32 of each retired car id and the id that replaced it.
		static const TMap<uint32, FString> Renamed = {
			{ 0xBEEACA7Cu, TEXT("nb2001_lowered") }, // 2026-11-14: the lowered 2001 Miata got a neutral id
		};
		return Renamed;
	}

	bool MigrateRenamedCarIds(FJsonObject& Doc)
	{
		return MigrateCarIds(Doc, RenamedCarIds());
	}

	bool MigrateCarIds(FJsonObject& Doc, const TMap<uint32, FString>& OldIdCrcToNewId)
	{
		auto NewIdFor = [&OldIdCrcToNewId](const FString& OldId) -> const FString*
		{
			const FString* NewId = OldIdCrcToNewId.Find(CarIdCrc(OldId));
			return NewId && *NewId != OldId ? NewId : nullptr;
		};
		bool bChanged = false;
		FString Car;
		if (Doc.TryGetStringField(TEXT("car"), Car))
		{
			if (const FString* NewId = NewIdFor(Car))
			{
				Doc.SetStringField(TEXT("car"), *NewId);
				bChanged = true;
			}
		}
		// The keys as plain strings (the JSON object's own key type changes between engine versions).
		TArray<FString> Keys;
		for (const auto& Pair : Doc.Values) Keys.Add(FString(*Pair.Key));
		for (const FString& Key : Keys)
		{
			if (!Key.StartsWith(TEXT("seat_"))) continue;
			const FString* NewId = NewIdFor(Key.Mid(5));
			if (!NewId) continue;
			const FString NewKey = TEXT("seat_") + *NewId;
			if (!Doc.HasField(NewKey)) Doc.SetField(NewKey, Doc.TryGetField(Key));
			Doc.RemoveField(Key);
			bChanged = true;
		}
		return bChanged;
	}
}

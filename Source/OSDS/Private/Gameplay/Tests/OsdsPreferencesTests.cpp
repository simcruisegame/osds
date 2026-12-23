// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Async/Async.h"
#include "Dom/JsonObject.h"
#include "Gameplay/OsdsPreferences.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "HAL/CriticalSection.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/Crc.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/OutputDevice.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#include <atomic>

/*
 * The player's settings are never lost (package P2): a damaged file is kept as .old, a file that
 * another program holds is never written over, and two writers lose no key. Each test works in a
 * folder of its own (OSDS_QA_PREFS_DIR); the player's file is never touched.
 */
namespace OsdsPreferencesFileTest
{
	constexpr EAutomationTestFlags Flags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter;

	struct FScopedFolder
	{
		FString Before;
		FString Dir;
		FString File;
		FScopedFolder()
		{
			Before = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_QA_PREFS_DIR"));
			Dir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Automation"),
				TEXT("Preferences-") + FGuid::NewGuid().ToString(EGuidFormats::Digits)));
			IFileManager::Get().MakeDirectory(*Dir, true);
			FPlatformMisc::SetEnvironmentVar(TEXT("OSDS_QA_PREFS_DIR"), *Dir);
			File = OsdsPreferences::Path();
		}
		~FScopedFolder()
		{
			FPlatformMisc::SetEnvironmentVar(TEXT("OSDS_QA_PREFS_DIR"), *Before);
			IFileManager::Get().DeleteDirectory(*Dir, false, true);
		}
	};

	/** Counts the settings' own log lines, and looks for the folder's name in them (it can hold a user name). */
	struct FLogLines final : public FOutputDevice
	{
		const FString Folder;
		std::atomic<int32> Lines{ 0 };
		std::atomic<int32> WithFolder{ 0 };
		explicit FLogLines(const FString& Dir) : Folder(FPaths::GetCleanFilename(Dir)) { GLog->AddOutputDevice(this); }
		virtual ~FLogLines() override { GLog->RemoveOutputDevice(this); }
		virtual bool CanBeUsedOnAnyThread() const override { return true; }
		virtual bool CanBeUsedOnMultipleThreads() const override { return true; }
		virtual void Serialize(const TCHAR* V, ELogVerbosity::Type, const FName& Category) override
		{
			if (Category != FName(TEXT("LogOsdsPreferences"))) return;
			++Lines;
			if (FString(V).Contains(Folder)) ++WithFolder;
		}
	};

	FString Load(const FString& File)
	{
		FString Text;
		FFileHelper::LoadFileToString(Text, *File, FFileHelper::EHashOptions::None, FILEREAD_Silent);
		return Text;
	}

	bool SaveText(const FString& File, const FString& Text)
	{
		return FFileHelper::SaveStringToFile(Text, *File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}

	/** The value in the file itself, not what the game remembers; -1 when it is not there. */
	int32 InFile(const FString& File, const FString& Key)
	{
		TSharedPtr<FJsonObject> Doc;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Load(File));
		double Value = -1.0;
		if (!FJsonSerializer::Deserialize(Reader, Doc) || !Doc.IsValid() || !Doc->TryGetNumberField(Key, Value)) return -1;
		return FMath::RoundToInt(Value);
	}

	int32 TempFiles(const FString& Dir)
	{
		TArray<FString> Names;
		IFileManager::Get().FindFiles(Names, *FPaths::Combine(Dir, TEXT("*.tmp")), true, false);
		return Names.Num();
	}

	int32 Get(const TCHAR* Key) { return OsdsPreferences::GetInt(Key, -1, -1, 100000); }

	/** The same name as LockName in OsdsPreferences.cpp. */
	FString LockName(const FString& File)
	{
		return FString::Printf(TEXT("OsdsPreferences-%08X"), FCrc::StrCrc32(*FPaths::ConvertRelativePathToFull(File).ToLower()));
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreferencesDamagedTest, "OSDS.Gameplay.Preferences.File.DamagedIsKept", OsdsPreferencesFileTest::Flags)
bool FOsdsPreferencesDamagedTest::RunTest(const FString& Parameters)
{
	using namespace OsdsPreferencesFileTest;
	const FScopedFolder Folder;
	const FLogLines Log(Folder.Dir);
	const FString Old = Folder.File + TEXT(".old");
	const FString Older = Folder.File + TEXT(".old2");

	const FString Cut = TEXT("{\n\t\"car\": \"mustang65\",\n\t\"race_level\": 4,\n\t\"sou");
	TestTrue(TEXT("a cut file is there"), SaveText(Folder.File, Cut));
	TestEqual(TEXT("a cut file gives the default"), OsdsPreferences::GetString(TEXT("car"), TEXT("start")), FString(TEXT("start")));
	TestEqual(TEXT("the cut file is kept as .old"), Load(Old), Cut);
	TestFalse(TEXT("and is out of the way"), FPaths::FileExists(Folder.File));
	for (int32 i = 0; i < 20; ++i) Get(TEXT("race_level"));
	TestEqual(TEXT("one log line for it, not one per read"), Log.Lines.load(), 1);
	TestFalse(TEXT("the path ran once"), FPaths::FileExists(Older));

	OsdsPreferences::SetInt(TEXT("race_level"), 2);
	TestEqual(TEXT("the next save works"), InFile(Folder.File, TEXT("race_level")), 2);
	TestEqual(TEXT("and leaves .old alone"), Load(Old), Cut);

	// Damage found by a save, not by a read; an array is JSON but no settings.
	TestTrue(TEXT("an array is there"), SaveText(Folder.File, TEXT("[1,2]")));
	OsdsPreferences::SetInt(TEXT("race_level"), 5);
	TestEqual(TEXT("a save over an array works"), InFile(Folder.File, TEXT("race_level")), 5);
	TestEqual(TEXT("the array is kept as .old"), Load(Old), FString(TEXT("[1,2]")));
	TestEqual(TEXT("the first damaged file is kept as .old2"), Load(Older), Cut);

	TestTrue(TEXT("an empty file is there"), SaveText(Folder.File, FString()));
	TestEqual(TEXT("an empty file gives the default"), Get(TEXT("race_level")), -1);
	OsdsPreferences::SetInt(TEXT("race_level"), 1);
	TestEqual(TEXT("a save after an empty file works"), InFile(Folder.File, TEXT("race_level")), 1);
	TestEqual(TEXT(".old2 is still the first damaged file"), Load(Older), Cut);

	// Letters outside plain text make the round trip, and an older version reads the same format.
	const FString Letters = TEXT("caf\u00E9 \u6771");
	OsdsPreferences::SetString(TEXT("letters"), Letters);
	TestEqual(TEXT("letters come back"), OsdsPreferences::GetString(TEXT("letters"), FString()), Letters);
	TestEqual(TEXT("no temporary file is left"), TempFiles(Folder.Dir), 0);
	TestEqual(TEXT("no log line names the folder"), Log.WithFolder.load(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreferencesRescueTest, "OSDS.Gameplay.Preferences.File.LeftoverIsUsed", OsdsPreferencesFileTest::Flags)
bool FOsdsPreferencesRescueTest::RunTest(const FString& Parameters)
{
	using namespace OsdsPreferencesFileTest;
	const FScopedFolder Folder;
	const FString Aged = Folder.File + TEXT(".111.tmp");
	const FString Good = Folder.File + TEXT(".222.tmp");
	const FString Cut = Folder.File + TEXT(".333.tmp");
	TestTrue(TEXT("the leftovers are there"), SaveText(Aged, TEXT("{\"race_level\": 1}")) && SaveText(Good, TEXT("{\"race_level\": 2, \"race_cars\": 7}"))
		&& SaveText(Cut, TEXT("{\"race_level\": 3, ")));
	const FDateTime Now = FDateTime::UtcNow();
	IFileManager::Get().SetTimeStamp(*Aged, Now - FTimespan::FromDays(2.0));
	IFileManager::Get().SetTimeStamp(*Good, Now - FTimespan::FromMinutes(10.0));
	IFileManager::Get().SetTimeStamp(*Cut, Now - FTimespan::FromMinutes(5.0));

	TestEqual(TEXT("no settings file: the newest whole leftover counts"), Get(TEXT("race_level")), 2);
	OsdsPreferences::SetInt(TEXT("race_laps"), 12);
	TestEqual(TEXT("the save has the new choice"), InFile(Folder.File, TEXT("race_laps")), 12);
	TestEqual(TEXT("and the rescued ones"), InFile(Folder.File, TEXT("race_cars")), 7);
	TestFalse(TEXT("a leftover older than a day is gone"), FPaths::FileExists(Aged));
	TestTrue(TEXT("a young one stays: another copy may be writing it"), FPaths::FileExists(Good));
	OsdsPreferences::SetInt(TEXT("race_level"), 4);
	TestEqual(TEXT("a leftover never wins over the settings file"), Get(TEXT("race_level")), 4);
	return true;
}

#if PLATFORM_WINDOWS // other systems do not lock a file that is open

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreferencesLockedTest, "OSDS.Gameplay.Preferences.File.LockedIsNotWrittenOver", OsdsPreferencesFileTest::Flags)
bool FOsdsPreferencesLockedTest::RunTest(const FString& Parameters)
{
	using namespace OsdsPreferencesFileTest;
	const FScopedFolder Folder;
	const FLogLines Log(Folder.Dir);
	IPlatformFile& Disk = FPlatformFileManager::Get().GetPlatformFile();
	OsdsPreferences::SetInt(TEXT("a"), 1);
	FString Before = Load(Folder.File);

	// 1. Nobody else may open it.
	TUniquePtr<IFileHandle> Held(Disk.OpenWrite(*Folder.File, /*bAppend=*/ true, /*bAllowRead=*/ false));
	if (!TestTrue(TEXT("the test holds the file"), Held.IsValid())) return false;
	TestEqual(TEXT("a locked file gives the default"), Get(TEXT("a")), -1);
	OsdsPreferences::SetInt(TEXT("b"), 2);
	OsdsPreferences::SetInt(TEXT("b"), 3);
	TestEqual(TEXT("the choice counts for this run"), Get(TEXT("b")), 3);
	TestEqual(TEXT("one log line"), Log.Lines.load(), 1);
	Held.Reset();
	TestEqual(TEXT("the locked file was not written over"), Load(Folder.File), Before);
	TestEqual(TEXT("a default was not remembered"), Get(TEXT("a")), 1);
	OsdsPreferences::SetInt(TEXT("c"), 4);
	TestEqual(TEXT("the old key is still there"), InFile(Folder.File, TEXT("a")), 1);
	TestEqual(TEXT("the waiting choice landed"), InFile(Folder.File, TEXT("b")), 3);
	TestEqual(TEXT("and the new one"), InFile(Folder.File, TEXT("c")), 4);

	// 2. A reader has it open: it can be read, not replaced.
	Before = Load(Folder.File);
	Held.Reset(Disk.OpenRead(*Folder.File));
	if (!TestTrue(TEXT("the test reads the file"), Held.IsValid())) return false;
	OsdsPreferences::SetInt(TEXT("d"), 5);
	TestEqual(TEXT("the file did not change"), Load(Folder.File), Before);
	TestEqual(TEXT("the choice counts for this run too"), Get(TEXT("d")), 5);
	TestEqual(TEXT("no temporary file is left"), TempFiles(Folder.Dir), 0);
	Held.Reset();
	OsdsPreferences::SetInt(TEXT("e"), 6);
	TestEqual(TEXT("the waiting choice landed too"), InFile(Folder.File, TEXT("d")), 5);
	TestEqual(TEXT("with the new one"), InFile(Folder.File, TEXT("e")), 6);

	// 3. Damaged and open elsewhere: it cannot be moved to .old, so nothing may be written over it.
	const FString Cut = TEXT("{\"a\": 1, ");
	TestTrue(TEXT("a cut file is there"), SaveText(Folder.File, Cut));
	Held.Reset(Disk.OpenRead(*Folder.File));
	if (!TestTrue(TEXT("the test reads the cut file"), Held.IsValid())) return false;
	OsdsPreferences::SetInt(TEXT("f"), 7);
	TestEqual(TEXT("the cut file did not change"), Load(Folder.File), Cut);
	Held.Reset();
	OsdsPreferences::SetInt(TEXT("g"), 8);
	TestEqual(TEXT("then it is kept as .old"), Load(Folder.File + TEXT(".old")), Cut);
	TestEqual(TEXT("and the waiting choice lands"), InFile(Folder.File, TEXT("f")), 7);
	TestEqual(TEXT("no log line names the folder"), Log.WithFolder.load(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreferencesShortLockTest, "OSDS.Gameplay.Preferences.File.ShortLockIsWaitedOut", OsdsPreferencesFileTest::Flags)
bool FOsdsPreferencesShortLockTest::RunTest(const FString& Parameters)
{
	using namespace OsdsPreferencesFileTest;
	// A scan holds the file for a moment while the game reads it. The game waits 80 ms or more; three goes, for a busy PC.
	int32 Seen = -1;
	for (int32 Go = 0; Go < 3 && Seen != 7; ++Go)
	{
		const FScopedFolder Folder;
		if (!TestTrue(TEXT("a settings file is there"), SaveText(Folder.File, TEXT("{\"a\": 7}")))) return false;
		std::atomic<bool> bHolds{ false };
		std::atomic<bool> bHeld{ false };
		const FString File = Folder.File;
		TFuture<void> Scan = Async(EAsyncExecution::Thread, [&bHolds, &bHeld, File]()
		{
			const TUniquePtr<IFileHandle> Held(FPlatformFileManager::Get().GetPlatformFile().OpenWrite(*File, /*bAppend=*/ true, /*bAllowRead=*/ false));
			bHeld = Held.IsValid();
			bHolds = true;
			FPlatformProcess::Sleep(0.02f);
		});
		while (!bHolds) FPlatformProcess::Sleep(0.0f);
		Seen = Get(TEXT("a"));
		Scan.Wait();
		if (!TestTrue(TEXT("the scan held the file"), bHeld.load())) return false;
	}
	TestEqual(TEXT("a file that is locked for a moment still gives its value"), Seen, 7);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreferencesTurnTest, "OSDS.Gameplay.Preferences.File.WaitsForItsTurn", OsdsPreferencesFileTest::Flags)
bool FOsdsPreferencesTurnTest::RunTest(const FString& Parameters)
{
	using namespace OsdsPreferencesFileTest;
	const FScopedFolder Folder;
	OsdsPreferences::SetInt(TEXT("first"), 1);
	// Another writer, in the middle of its own read, change and write.
	std::atomic<bool> bHolds{ false };
	std::atomic<bool> bGotTurn{ false };
	const FString File = Folder.File;
	TFuture<void> Other = Async(EAsyncExecution::Thread, [&bHolds, &bGotTurn, File]()
	{
		const FSystemWideCriticalSection Turn(LockName(File), FTimespan::FromMilliseconds(1000.0));
		bGotTurn = Turn.IsValid();
		bHolds = true;
		FPlatformProcess::Sleep(0.05f);
		SaveText(File, TEXT("{\"first\": 1, \"other\": 2}"));
	});
	const double StartS = FPlatformTime::Seconds();
	while (!bHolds && FPlatformTime::Seconds() - StartS < 5.0) FPlatformProcess::Sleep(0.001f);
	OsdsPreferences::SetInt(TEXT("mine"), 3);
	Other.Wait();
	TestTrue(TEXT("the other writer had the turn"), bGotTurn.load());
	TestEqual(TEXT("the other writer's key is there"), InFile(File, TEXT("other")), 2);
	TestEqual(TEXT("and mine"), InFile(File, TEXT("mine")), 3);
	return true;
}

/** A second program (PowerShell) and the game write 60 keys each to one file at the same time, with the same lock. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreferencesTwoProgramsTest, "OSDS.Gameplay.Preferences.File.TwoPrograms", OsdsPreferencesFileTest::Flags)
bool FOsdsPreferencesTwoProgramsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsPreferencesFileTest;
	const FScopedFolder Folder;
	const TCHAR* const Script = TEXT(R"PS(param([string]$File, [string]$Lock, [int]$Count)
$ErrorActionPreference = 'Stop'
$Win = Add-Type -PassThru -Name Move -Namespace OsdsTest -MemberDefinition '[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] public static extern bool MoveFileExW(string from, string to, uint flags);'
$Turn = New-Object System.Threading.Mutex($false, $Lock)
[IO.File]::WriteAllText("$File.other", 'warm') # once without the lock: the first call of each is slow, and the game waits only 200 ms for its turn
[void]$Win::MoveFileExW("$File.other", "$File.warm", 9)
[void][IO.File]::ReadAllText("$File.warm")
[IO.File]::WriteAllText("$File.ready", 'ready')
for ($i = 0; $i -lt $Count; $i++) {
  try { [void]$Turn.WaitOne() } catch [System.Threading.AbandonedMutexException] { }
  try {
    $Text = [IO.File]::ReadAllText($File)
    $Text = $Text.Substring(0, $Text.LastIndexOf('}')).TrimEnd() + ", `"other_$i`": $i}"
    [IO.File]::WriteAllText("$File.other", $Text)
    $Try = 0
    while (-not $Win::MoveFileExW("$File.other", $File, 9)) { if (++$Try -gt 100) { exit 3 }; Start-Sleep -Milliseconds 5 }
  } finally { $Turn.ReleaseMutex() }
}
exit 0
)PS");
	const FString ScriptFile = FPaths::Combine(Folder.Dir, TEXT("other.ps1"));
	TestTrue(TEXT("the second program is written"), SaveText(ScriptFile, Script));
	OsdsPreferences::SetInt(TEXT("first"), 1);

	constexpr int32 Count = 60;
	const FString Exe = FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("SystemRoot")), TEXT("System32/WindowsPowerShell/v1.0/powershell.exe"));
	const FString Args = FString::Printf(TEXT("-NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"%s\" -File \"%s\" -Lock \"%s\" -Count %d"),
		*ScriptFile, *Folder.File, *LockName(Folder.File), Count);
	FProcHandle Other = FPlatformProcess::CreateProc(*Exe, *Args, false, true, true, nullptr, 0, *Folder.Dir, nullptr);
	if (!TestTrue(TEXT("the second program starts"), Other.IsValid())) return false;
	const FString Ready = Folder.File + TEXT(".ready");
	const double StartS = FPlatformTime::Seconds();
	while (!FPaths::FileExists(Ready) && FPlatformProcess::IsProcRunning(Other) && FPlatformTime::Seconds() - StartS < 30.0) FPlatformProcess::Sleep(0.002f);
	TestTrue(TEXT("the second program is ready"), FPaths::FileExists(Ready));

	int32 WhileRunning = 0;
	for (int32 i = 0; i < Count; ++i)
	{
		OsdsPreferences::SetInt(FString::Printf(TEXT("game_%d"), i), i);
		if (FPlatformProcess::IsProcRunning(Other)) ++WhileRunning;
	}
	while (FPlatformProcess::IsProcRunning(Other) && FPlatformTime::Seconds() - StartS < 60.0) FPlatformProcess::Sleep(0.01f);
	int32 Code = -1;
	if (FPlatformProcess::IsProcRunning(Other)) FPlatformProcess::TerminateProc(Other);
	else FPlatformProcess::GetProcReturnCode(Other, &Code);
	FPlatformProcess::CloseProc(Other);
	TestEqual(TEXT("the second program wrote all its keys"), Code, 0);
	OsdsPreferences::SetInt(TEXT("last"), 1); // lands any choice that still waits

	int32 Lost = 0;
	for (int32 i = 0; i < Count; ++i)
	{
		Lost += InFile(Folder.File, FString::Printf(TEXT("game_%d"), i)) == i ? 0 : 1;
		Lost += InFile(Folder.File, FString::Printf(TEXT("other_%d"), i)) == i ? 0 : 1;
	}
	TestEqual(TEXT("two programs lose no key"), Lost, 0);
	TestTrue(TEXT("they wrote at the same time"), WhileRunning > 0);
	AddInfo(FString::Printf(TEXT("PREFS two programs: %d keys lost of %d, %d of the game's %d saves while the other one ran"), Lost, 2 * Count, WhileRunning, Count));
	return true;
}

#endif // PLATFORM_WINDOWS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsPreferencesTwoThreadsTest, "OSDS.Gameplay.Preferences.File.TwoThreads", OsdsPreferencesFileTest::Flags)
bool FOsdsPreferencesTwoThreadsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsPreferencesFileTest;
	const FScopedFolder Folder;
	const double StartS = FPlatformTime::Seconds();
	auto Write = [](int32 First)
	{
		for (int32 i = First; i < 200; i += 2) OsdsPreferences::SetInt(FString::Printf(TEXT("key_%d"), i), i);
	};
	TFuture<void> Even = Async(EAsyncExecution::Thread, [Write]() { Write(0); });
	TFuture<void> Odd = Async(EAsyncExecution::Thread, [Write]() { Write(1); });
	Even.Wait();
	Odd.Wait();
	OsdsPreferences::SetInt(TEXT("last"), 1); // lands any choice that still waits
	const double Ms = (FPlatformTime::Seconds() - StartS) * 1000.0;
	int32 Lost = 0;
	for (int32 i = 0; i < 200; ++i) Lost += InFile(Folder.File, FString::Printf(TEXT("key_%d"), i)) == i ? 0 : 1;
	TestEqual(TEXT("two threads lose no key"), Lost, 0);
	TestEqual(TEXT("no temporary file is left"), TempFiles(Folder.Dir), 0);
	AddInfo(FString::Printf(TEXT("PREFS two threads: 200 saves in %.0f ms, %.1f ms each"), Ms, Ms / 200.0));
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS

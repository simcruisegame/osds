// Copyright OSDS contributors. All Rights Reserved.

#include "Atlas/OsdsAtlasClient.h"
#include "Atlas/OsdsHelperTimes.h"
#include "HAL/PlatformMisc.h"
#include "Misc/AutomationTest.h"
#include "Misc/DateTime.h"
#include "Misc/OutputDevice.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Misc/ScopeLock.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHelperTimesTest, "OSDS.Atlas.HelperTimes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsHelperTimesTest::RunTest(const FString& Parameters)
{
	double Up = 0.0;
	FString Text = TEXT("HELPER-UP 1766500000123\r\nMap service returned 503\n");
	TestTrue(TEXT("the line is found"), OsdsHelperLog::TakeUp(Text, Up));
	TestEqual(TEXT("its time is read"), Up, 1766500000123.0);
	TestEqual(TEXT("the helper's own message is left"), Text, FString(TEXT("Map service returned 503\n")));

	Text = TEXT("a warning\nHELPER-UP 42");
	TestTrue(TEXT("a last line without its end is found"), OsdsHelperLog::TakeUp(Text, Up));
	TestEqual(TEXT("the text before it is left"), Text, FString(TEXT("a warning\n")));

	for (const TCHAR* Other : { TEXT(""), TEXT("Map service returned 503\n"), TEXT("no HELPER-UP 42 here\n"), TEXT("HELPER-UP soon\n") })
	{
		Text = Other;
		TestFalse(FString::Printf(TEXT("no time in '%s'"), Other), OsdsHelperLog::TakeUp(Text, Up));
		TestEqual(TEXT("and the text is as it was"), Text, FString(Other));
	}

	FOsdsHelperTimes Times;
	Times.First = 900.0;
	Times.Last = 903.5;
	Times.End = 915.0;
	Times.Bytes = 180000;
	Times.Reads = 2;
	TestEqual(TEXT("up after the start"), OsdsHelperLog::UpAfterStart(5300.0, 5000.0, Times), 300.0);
	TestEqual(TEXT("clock grain is not a fault"), OsdsHelperLog::UpAfterStart(4995.0, 5000.0, Times), 0.0);
	TestEqual(TEXT("a clock set back is not known"), OsdsHelperLog::UpAfterStart(1000.0, 5000.0, Times), -1.0);
	TestEqual(TEXT("a clock set on is not known"), OsdsHelperLog::UpAfterStart(9000.0, 5000.0, Times), -1.0);

	Times.Up = 300.0;
	TestEqual(TEXT("the parts add up to the whole"), OsdsHelperLog::Line(TEXT("tile"), Times, TEXT("none")),
		FString(TEXT("HELPER cmd=tile start_ms=300 answer_ms=600 read_ms=3.5 exit_ms=11.5 total_ms=915 bytes=180000 reads=2 pool=0 end=none")));
	Times.Up = -1.0;
	TestTrue(TEXT("an older helper: its start is counted in the answer"),
		OsdsHelperLog::Line(TEXT("tile"), Times, TEXT("none")).Contains(TEXT("start_ms=-1 answer_ms=900 ")));
	FOsdsHelperTimes Silent;
	Silent.End = 1000.0;
	TestTrue(TEXT("no answer: nothing is made up"),
		OsdsHelperLog::Line(TEXT("tile"), Silent, TEXT("timeout")).Contains(TEXT("answer_ms=-1 read_ms=-1.0 exit_ms=-1.0 total_ms=1000 bytes=0 reads=0")));
	return true;
}

#if PLATFORM_WINDOWS

namespace
{
	/** Keeps the HELPER lines that are logged while it lives. */
	class FHelperLines : public FOutputDevice
	{
	public:
		FHelperLines()
		{
			GLog->AddOutputDevice(this);
			GLog->FlushThreadedLogs();
			FScopeLock Guard(&Lock);
			Lines.Reset(); // adding a device can replay earlier lines
		}
		virtual ~FHelperLines() override { GLog->RemoveOutputDevice(this); }
		virtual bool CanBeUsedOnAnyThread() const override { return true; }
		virtual bool CanBeUsedOnMultipleThreads() const override { return true; }
		virtual void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) override
		{
			if (!FCString::Strstr(V, TEXT("HELPER cmd="))) return;
			FScopeLock Guard(&Lock);
			Lines.Add(V);
		}
		TArray<FString> Take()
		{
			GLog->FlushThreadedLogs();
			FScopeLock Guard(&Lock);
			return MoveTemp(Lines);
		}

	private:
		FCriticalSection Lock;
		TArray<FString> Lines;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsHelperLineTest, "OSDS.Atlas.HelperLine",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsHelperLineTest::RunTest(const FString& Parameters)
{
	// A stand-in helper: cmd.exe /c <command> (no network, no Bun).
	FOsdsAtlasConfig Config;
	Config.Executable = FPlatformMisc::GetEnvironmentVariable(TEXT("ComSpec"));
	if (Config.Executable.IsEmpty()) Config.Executable = TEXT("C:\\Windows\\System32\\cmd.exe");
	Config.PrefixArgs = { TEXT("/c") };

	FOsdsAtlasRequest Request;
	Request.TimeoutSeconds = 20.0;
	Request.Command = TEXT("echo");
	Request.Args = { TEXT("HELPER-UP"), TEXT("42"), TEXT(">&2"), TEXT("&"), TEXT("echo"), TEXT("own-message"), TEXT(">&2"), TEXT("&"), TEXT("echo"), TEXT("[1,2]") };
	const FOsdsAtlasResult Ok = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
	TestTrue(TEXT("the answer is as before"), Ok.IsOk() && Ok.Json->Type == EJson::Array && Ok.Json->AsArray().Num() == 2);
	TestEqual(TEXT("only the helper's own message is left"), Ok.Stderr.TrimStartAndEnd(), FString(TEXT("own-message")));

	// cmd.exe knows no "tile": it fails, and that is logged too, without the question's arguments.
	FHelperLines Log;
	Request.Command = TEXT("tile");
	Request.Args = { TEXT("16504"), TEXT("secret-place") };
	const FOsdsAtlasResult Failed = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
	TestTrue(TEXT("a failing helper is still a typed error"), Failed.Error == EOsdsAtlasError::ExitCode);
	TArray<FString> Mine = Log.Take().FilterByPredicate([](const FString& Line) { return Line.Contains(TEXT("cmd=tile")) && Line.Contains(TEXT("end=exit-code")); });
	if (TestTrue(TEXT("a tile question is logged"), Mine.Num() > 0))
	{
		TestFalse(TEXT("no place in the line"), Mine[0].Contains(TEXT("16504")) || Mine[0].Contains(TEXT("secret")));
	}

	// A tile question that is answered. The stand-in names a time a little ahead of now, as cmd.exe has no clock in
	// milliseconds: start_ms is known only if the helper's clock and the game's are read in the same unit and zone.
	const int64 UpMs = static_cast<int64>(FDateTime::UtcNow().ToUnixTimestampDecimal() * 1000.0) + 19;
	Config.PrefixArgs = { TEXT("/c"), TEXT("echo"), TEXT("HELPER-UP"), FString::Printf(TEXT("%lld"), UpMs), TEXT(">&2"), TEXT("&"), TEXT("echo"), TEXT("[1,2]"), TEXT("&"), TEXT("rem") };
	const FOsdsAtlasResult Answered = FOsdsAtlasClient::RunBlocking(Config, Request, nullptr);
	TestTrue(TEXT("the tile is answered"), Answered.IsOk());
	Mine = Log.Take().FilterByPredicate([](const FString& Line) { return Line.Contains(TEXT("cmd=tile")) && Line.Contains(TEXT("end=none")); });
	if (TestTrue(TEXT("an answered tile is logged"), Mine.Num() > 0))
	{
		TestFalse(FString::Printf(TEXT("its start is known: %s"), *Mine[0]), Mine[0].Contains(TEXT("start_ms=-1 ")));
		TestFalse(TEXT("its answer is timed"), Mine[0].Contains(TEXT("answer_ms=-1 ")));
	}
	return true;
}

#endif // PLATFORM_WINDOWS

#endif // WITH_DEV_AUTOMATION_TESTS

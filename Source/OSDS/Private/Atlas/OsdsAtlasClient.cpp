// Copyright OSDS contributors. All Rights Reserved.

#include "Atlas/OsdsAtlasClient.h"

#include "Atlas/OsdsHelperTimes.h"
#include "Atlas/OsdsUserAgent.h"
#include "Gameplay/OsdsVersionCheck.h"

#include "Async/Async.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/DateTime.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsAtlas, Log, All);

namespace OsdsUserAgent
{
	FString For(const FString& Version)
	{
		return FString::Printf(TEXT("OSDS/%s (open-source driving simulator; +https://github.com/simcruisegame/osds)"), *Version);
	}

	const TCHAR* Get()
	{
		static const FString Text = For(UOsdsVersionSubsystem::CurrentVersion());
		return *Text;
	}
}

const TCHAR* LexToString(EOsdsAtlasError Error)
{
	switch (Error)
	{
	case EOsdsAtlasError::None: return TEXT("none");
	case EOsdsAtlasError::NotConfigured: return TEXT("not-configured");
	case EOsdsAtlasError::LaunchFailed: return TEXT("launch-failed");
	case EOsdsAtlasError::Timeout: return TEXT("timeout");
	case EOsdsAtlasError::Cancelled: return TEXT("cancelled");
	case EOsdsAtlasError::ExitCode: return TEXT("exit-code");
	case EOsdsAtlasError::EmptyOutput: return TEXT("empty-output");
	case EOsdsAtlasError::MalformedOutput: return TEXT("malformed-output");
	}
	return TEXT("unknown");
}

FString FOsdsAtlasResult::Describe() const
{
	FString Message = FString::Printf(TEXT("%s (exit %d, %.2f s)"), LexToString(Error), ExitCode, Seconds);
	const FString Err = Stderr.TrimStartAndEnd();
	if (!Err.IsEmpty())
	{
		Message += TEXT(": ") + Err.Left(300);
	}
	return Message;
}

namespace
{
	FString Quote(const FString& Arg)
	{
		if (!Arg.IsEmpty() && !Arg.Contains(TEXT(" ")) && !Arg.Contains(TEXT("\"")) && !Arg.Contains(TEXT("\t")))
		{
			return Arg;
		}
		FString Escaped = Arg.Replace(TEXT("\""), TEXT("\\\""));
		if (Escaped.EndsWith(TEXT("\\")))
		{
			Escaped += TEXT("\\"); // a trailing backslash must not escape the closing quote
		}
		return FString::Printf(TEXT("\"%s\""), *Escaped);
	}

	void DrainPipe(void* Pipe, TArray<uint8>& Into)
	{
		TArray<uint8> Chunk;
		while (FPlatformProcess::ReadPipeToArray(Pipe, Chunk) && Chunk.Num() > 0)
		{
			Into.Append(Chunk);
			Chunk.Reset();
		}
	}

	/** DrainPipe for the answer: also notes when it came, after Started (seconds), and in how many pieces. */
	void DrainAnswer(void* Pipe, TArray<uint8>& Into, double Started, FOsdsHelperTimes& Times)
	{
		TArray<uint8> Chunk;
		while (true)
		{
			const double Before = FPlatformTime::Seconds();
			if (!FPlatformProcess::ReadPipeToArray(Pipe, Chunk) || Chunk.Num() == 0) return;
			if (Times.Reads++ == 0) Times.First = (Before - Started) * 1000.0;
			Into.Append(Chunk);
			Chunk.Reset();
			Times.Last = (FPlatformTime::Seconds() - Started) * 1000.0;
		}
	}

	FString Utf8(const TArray<uint8>& Bytes)
	{
		if (Bytes.Num() == 0)
		{
			return FString();
		}
		const FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Bytes.GetData()), Bytes.Num());
		return FString(Converted.Length(), Converted.Get());
	}

	FString FirstExisting(std::initializer_list<FString> Paths)
	{
		for (const FString& Path : Paths)
		{
			if (!Path.IsEmpty() && IFileManager::Get().FileExists(*Path))
			{
				return Path;
			}
		}
		return FString();
	}
}

bool OsdsHelperLog::TakeUp(FString& Stderr, double& OutUnixMs)
{
	static const FString Mark = TEXT("HELPER-UP ");
	int32 At = Stderr.Find(Mark, ESearchCase::CaseSensitive);
	while (At > 0 && Stderr[At - 1] != TEXT('\n'))
	{
		At = Stderr.Find(Mark, ESearchCase::CaseSensitive, ESearchDir::FromStart, At + 1);
	}
	if (At == INDEX_NONE) return false;
	int32 LineEnd = At;
	while (LineEnd < Stderr.Len() && Stderr[LineEnd] != TEXT('\n')) ++LineEnd;
	const FString Number = Stderr.Mid(At + Mark.Len(), LineEnd - At - Mark.Len()).TrimStartAndEnd();
	if (!Number.IsNumeric()) return false;
	OutUnixMs = FCString::Atod(*Number);
	Stderr.RemoveAt(At, FMath::Min(LineEnd + 1, Stderr.Len()) - At);
	return true;
}

double OsdsHelperLog::UpAfterStart(double UpUnixMs, double StartUnixMs, const FOsdsHelperTimes& Times)
{
	// Both read the PC's clock, but not at the same grain: a few milliseconds outside the job are still the job.
	constexpr double SlackMs = 20.0;
	const double Limit = Times.First >= 0.0 ? Times.First : Times.End;
	const double Up = UpUnixMs - StartUnixMs;
	return Up < -SlackMs || Up > Limit + SlackMs ? -1.0 : FMath::Clamp(Up, 0.0, Limit);
}

FString OsdsHelperLog::Line(const FString& Command, const FOsdsHelperTimes& Times, const TCHAR* EndedAs)
{
	const bool bAnswered = Times.First >= 0.0;
	const double Answer = bAnswered ? Times.First - FMath::Max(Times.Up, 0.0) : -1.0;
	const double Read = bAnswered ? Times.Last - Times.First : -1.0;
	const double Exit = bAnswered ? Times.End - Times.Last : -1.0;
	return FString::Printf(TEXT("HELPER cmd=%s start_ms=%.0f answer_ms=%.0f read_ms=%.1f exit_ms=%.1f total_ms=%.0f bytes=%d reads=%d pool=0 end=%s"),
		Command.IsEmpty() ? TEXT("none") : *Command, Times.Up, Answer, Read, Exit, Times.End, Times.Bytes, Times.Reads, EndedAs);
}

FOsdsAtlasConfig FOsdsAtlasConfig::ResolveDefault()
{
	FOsdsAtlasConfig Config;
	// The helper names the same version to the map services as the game does (issue #86): a child process gets this
	// process's environment. Set here, before any helper starts, and once, since the version never changes.
	static const bool bVersionSet = []
	{
		FPlatformMisc::SetEnvironmentVar(TEXT("OSDS_VERSION"), *UOsdsVersionSubsystem::CurrentVersion());
		// Asks the helper to say when it is loaded (OsdsHelperTimes.h). Without it, by hand or in a script, it stays silent.
		FPlatformMisc::SetEnvironmentVar(TEXT("OSDS_HELPER_UP"), TEXT("1"));
		return true;
	}();
	(void)bVersionSet;
	const FString Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	const FString Exe = PLATFORM_WINDOWS ? TEXT("atlas.exe") : TEXT("atlas");
	const FString Override = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_MAP_HELPER"));
	Config.Executable = FirstExisting({ Override, FPaths::Combine(Root, TEXT("tools"), Exe), FPaths::Combine(FPlatformProcess::BaseDir(), Exe) });
	if (Config.Executable.IsEmpty())
	{
		const FString Home = FPlatformMisc::GetEnvironmentVariable(PLATFORM_WINDOWS ? TEXT("USERPROFILE") : TEXT("HOME"));
		const FString Bun = FirstExisting({ FPaths::Combine(Home, TEXT(".bun"), TEXT("bin"), PLATFORM_WINDOWS ? TEXT("bun.exe") : TEXT("bun")) });
		const FString Script = FPaths::Combine(Root, TEXT("helper"), TEXT("atlas.mjs"));
		if (!Bun.IsEmpty() && IFileManager::Get().FileExists(*Script))
		{
			Config.Executable = Bun;
			Config.PrefixArgs = { Script };
		}
	}
	Config.WorkingDirectory = Root;
	const FString CacheOverride = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_MAP_CACHE"));
	Config.CacheDir = !CacheOverride.IsEmpty() ? CacheOverride : FPaths::Combine(FPlatformProcess::UserSettingsDir(), TEXT("OSDS"), TEXT("map-cache"));
	return Config;
}

FOsdsAtlasClient::FOsdsAtlasClient(const FOsdsAtlasConfig& InConfig)
	: Config(InConfig)
{
	Config.MaxConcurrent = FMath::Clamp(Config.MaxConcurrent, 1, 8);
}

FOsdsAtlasClient::~FOsdsAtlasClient()
{
	// Worker lambdas hold a strong reference, so nothing is running by now.
	bShuttingDown = true;
}

TSharedRef<FOsdsAtlasJob, ESPMode::ThreadSafe> FOsdsAtlasClient::Run(const FOsdsAtlasRequest& Request)
{
	TSharedRef<FOsdsAtlasJob, ESPMode::ThreadSafe> Job = MakeShared<FOsdsAtlasJob, ESPMode::ThreadSafe>();
	Job->Request = Request;
	Job->Future = Job->Promise.GetFuture();
	FScopeLock Guard(&Lock);
	Job->JobSerial = NextSerial++;
	Queue.Add(Job);
	StartNextLocked();
	return Job;
}

TSharedRef<FOsdsAtlasJob, ESPMode::ThreadSafe> FOsdsAtlasClient::RequestTile(const FIntPoint& Tile, double TimeoutSeconds)
{
	FOsdsAtlasRequest Request;
	Request.Command = TEXT("tile");
	Request.Args = { FString::FromInt(Tile.X), FString::FromInt(Tile.Y) };
	Request.TimeoutSeconds = TimeoutSeconds;
	return Run(Request);
}

void FOsdsAtlasClient::CancelAll()
{
	FScopeLock Guard(&Lock);
	for (const TSharedRef<FOsdsAtlasJob, ESPMode::ThreadSafe>& Job : Running)
	{
		Job->Cancel();
	}
	TArray<TSharedRef<FOsdsAtlasJob, ESPMode::ThreadSafe>> Dropped = MoveTemp(Queue);
	Queue.Reset();
	for (const TSharedRef<FOsdsAtlasJob, ESPMode::ThreadSafe>& Job : Dropped)
	{
		Job->Cancel();
		FOsdsAtlasResult Result;
		Result.Error = EOsdsAtlasError::Cancelled;
		Job->bDone = true;
		Job->Promise.SetValue(MoveTemp(Result));
	}
}

int32 FOsdsAtlasClient::NumRunning() const
{
	FScopeLock Guard(&Lock);
	return Running.Num();
}

void FOsdsAtlasClient::SetMaxConcurrent(int32 MaxConcurrent)
{
	FScopeLock Guard(&Lock);
	Config.MaxConcurrent = FMath::Clamp(MaxConcurrent, 1, 8);
	StartNextLocked();
}

int32 FOsdsAtlasClient::NumQueued() const
{
	FScopeLock Guard(&Lock);
	return Queue.Num();
}

void FOsdsAtlasClient::StartNextLocked()
{
	while (Running.Num() < Config.MaxConcurrent && Queue.Num() > 0)
	{
		TSharedRef<FOsdsAtlasJob, ESPMode::ThreadSafe> Job = Queue[0];
		Queue.RemoveAt(0);
		if (Job->IsCancelled())
		{
			FOsdsAtlasResult Result;
			Result.Error = EOsdsAtlasError::Cancelled;
			Job->bDone = true;
			Job->Promise.SetValue(MoveTemp(Result));
			continue;
		}
		Running.Add(Job);
		TSharedRef<FOsdsAtlasClient, ESPMode::ThreadSafe> Self = AsShared();
		const FOsdsAtlasConfig JobConfig = Config;
		Async(EAsyncExecution::Thread, [Self, Job, JobConfig]()
		{
			FOsdsAtlasResult Result = RunBlocking(JobConfig, Job->Request, &Job->bCancelled);
			Self->Finish(Job, MoveTemp(Result));
		});
	}
}

void FOsdsAtlasClient::Finish(const TSharedRef<FOsdsAtlasJob, ESPMode::ThreadSafe>& Job, FOsdsAtlasResult&& Result)
{
	{
		FScopeLock Guard(&Lock);
		Running.Remove(Job);
		if (!bShuttingDown)
		{
			StartNextLocked();
		}
	}
	if (Result.Error != EOsdsAtlasError::None && Result.Error != EOsdsAtlasError::Cancelled)
	{
		UE_LOG(LogOsdsAtlas, Warning, TEXT("atlas %s failed: %s"), *Job->Request.Command, *Result.Describe());
	}
	Job->bDone = true;
	Job->Promise.SetValue(MoveTemp(Result));
}

FOsdsAtlasResult FOsdsAtlasClient::RunBlocking(const FOsdsAtlasConfig& Config, const FOsdsAtlasRequest& Request, const std::atomic<bool>* Cancel)
{
	FOsdsAtlasResult Result;
	const double Started = FPlatformTime::Seconds();
	if (!Config.IsConfigured())
	{
		Result.Error = EOsdsAtlasError::NotConfigured;
		return Result;
	}
	if (!Config.CacheDir.IsEmpty())
	{
		IFileManager::Get().MakeDirectory(*Config.CacheDir, true);
	}

	TArray<FString> Parts;
	for (const FString& Prefix : Config.PrefixArgs) Parts.Add(Quote(Prefix));
	if (!Request.Command.IsEmpty()) Parts.Add(Quote(Request.Command));
	if (!Config.CacheDir.IsEmpty()) Parts.Add(Quote(Config.CacheDir));
	for (const FString& Arg : Request.Args) Parts.Add(Quote(Arg));
	const FString Params = FString::Join(Parts, TEXT(" "));

	void* OutRead = nullptr; void* OutWrite = nullptr;
	void* ErrRead = nullptr; void* ErrWrite = nullptr;
	if (!FPlatformProcess::CreatePipe(OutRead, OutWrite) || !FPlatformProcess::CreatePipe(ErrRead, ErrWrite))
	{
		FPlatformProcess::ClosePipe(OutRead, OutWrite);
		Result.Error = EOsdsAtlasError::LaunchFailed;
		Result.Stderr = TEXT("could not create pipes");
		return Result;
	}
	FOsdsHelperTimes Times;
	const double StartUnixMs = FDateTime::UtcNow().ToUnixTimestampDecimal() * 1000.0 - (FPlatformTime::Seconds() - Started) * 1000.0;
	const TCHAR* WorkingDir = Config.WorkingDirectory.IsEmpty() ? nullptr : *Config.WorkingDirectory;
	FProcHandle Proc = FPlatformProcess::CreateProc(*Config.Executable, *Params, false, true, true, nullptr, 0, WorkingDir, OutWrite, nullptr, ErrWrite);
	if (!Proc.IsValid())
	{
		FPlatformProcess::ClosePipe(OutRead, OutWrite);
		FPlatformProcess::ClosePipe(ErrRead, ErrWrite);
		Result.Error = EOsdsAtlasError::LaunchFailed;
		Result.Stderr = FString::Printf(TEXT("could not start %s"), *Config.Executable);
		Result.Seconds = FPlatformTime::Seconds() - Started;
		return Result;
	}

	TArray<uint8> OutBytes, ErrBytes;
	bool bKilled = false;
	while (true)
	{
		DrainAnswer(OutRead, OutBytes, Started, Times);
		DrainPipe(ErrRead, ErrBytes);
		if (!FPlatformProcess::IsProcRunning(Proc))
		{
			break;
		}
		if (Cancel && Cancel->load())
		{
			Result.Error = EOsdsAtlasError::Cancelled;
			bKilled = true;
			break;
		}
		if (FPlatformTime::Seconds() - Started > Request.TimeoutSeconds)
		{
			Result.Error = EOsdsAtlasError::Timeout;
			bKilled = true;
			break;
		}
		FPlatformProcess::Sleep(0.005f);
	}
	if (bKilled)
	{
		FPlatformProcess::TerminateProc(Proc, true);
		FPlatformProcess::WaitForProc(Proc);
	}
	DrainAnswer(OutRead, OutBytes, Started, Times);
	DrainPipe(ErrRead, ErrBytes);
	Times.End = (FPlatformTime::Seconds() - Started) * 1000.0;
	Times.Bytes = OutBytes.Num();
	int32 Code = 0;
	FPlatformProcess::GetProcReturnCode(Proc, &Code);
	FPlatformProcess::CloseProc(Proc);
	FPlatformProcess::ClosePipe(OutRead, OutWrite);
	FPlatformProcess::ClosePipe(ErrRead, ErrWrite);

	Result.ExitCode = Code;
	Result.Stdout = Utf8(OutBytes);
	Result.Stderr = Utf8(ErrBytes);
	Result.Seconds = FPlatformTime::Seconds() - Started;
	if (!bKilled && Code != 0)
	{
		Result.Error = EOsdsAtlasError::ExitCode;
	}
	double UpUnixMs = 0.0;
	if (OsdsHelperLog::TakeUp(Result.Stderr, UpUnixMs))
	{
		Times.Up = OsdsHelperLog::UpAfterStart(UpUnixMs, StartUnixMs, Times);
	}
	// Every tile, since the start of a drive waits for them. The rest only on request: -LogCmds="LogOsdsAtlas Verbose".
	if (Request.Command == TEXT("tile"))
	{
		UE_LOG(LogOsdsAtlas, Log, TEXT("%s"), *OsdsHelperLog::Line(Request.Command, Times, LexToString(Result.Error)));
	}
	else
	{
		UE_LOG(LogOsdsAtlas, Verbose, TEXT("%s"), *OsdsHelperLog::Line(Request.Command, Times, LexToString(Result.Error)));
	}
	if (Result.Error != EOsdsAtlasError::None)
	{
		return Result;
	}

	// One JSON document; the helper prints it as its last line.
	TArray<FString> Lines;
	Result.Stdout.ParseIntoArrayLines(Lines, true);
	FString Document;
	for (int32 i = Lines.Num() - 1; i >= 0; --i)
	{
		const FString Line = Lines[i].TrimStartAndEnd();
		if (!Line.IsEmpty())
		{
			Document = Line;
			break;
		}
	}
	if (Document.IsEmpty())
	{
		Result.Error = EOsdsAtlasError::EmptyOutput;
		return Result;
	}
	TSharedPtr<FJsonValue> Value;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Document);
	if (!FJsonSerializer::Deserialize(Reader, Value) || !Value.IsValid() || (Value->Type != EJson::Object && Value->Type != EJson::Array))
	{
		Result.Error = EOsdsAtlasError::MalformedOutput;
		return Result;
	}
	Result.Json = Value;
	return Result;
}
